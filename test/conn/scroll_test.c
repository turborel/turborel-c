/**
 * @file scroll_test.c
 * @brief Scrollable cursors over a scripted server that keeps one cursor of
 * five rows, "r1" to "r5", and moves it as [PROTOCOL Fetch 'F'] says.
 */
#include "codec/buffer.h"
#include "codec/kinds.h"
#include "codec/tags.h"
#include "harness.h"
#include "script.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The cursor's rows. */
#define ROWS 5
/* Execute's fixed fields: statement, an empty row's count, rows, ends. */
#define EXECUTE_FIXED 13U
/* Where Execute's rows are: after its statement and an empty row's count. */
#define EXECUTE_ROWS_AT 8U
/* Fetch's fixed fields: statement and rows. */
#define FETCH_FIXED 8U
/* The tags of Execute's scroll and Fetch's orientation. */
#define TAIL_SCROLL 23U
#define TAIL_ORIENTATION 24U
/* The bytes of a u32 and of an i64. */
#define U32_BYTES 4U
#define I64_BYTES 8U
/* The bits of an octet. */
#define OCTET_BITS 8U
/* The SQLCODE of a syntax error, and of no data. */
#define SYNTAX_SQLCODE (-104)
#define NO_DATA_SQLCODE 100

/* The server's cursor: where it is, from 0 before the first row to ROWS + 1
   after the last, and whether it is open and scrollable. */
typedef struct cursor_state {
    long long at;
    bool open;
    bool scrollable;
    bool grant_scroll;
    uint8_t last_orientation;
} cursor_state;

/* A little-endian unsigned integer of `bytes` octets at `at`. */
static uint64_t read_le(const uint8_t *at, size_t bytes) {
    uint64_t value = 0U;
    for (size_t i = bytes; i > 0U; --i) {
        value = (value << OCTET_BITS) | at[i - 1U];
    }
    return value;
}

/* Sends from where the cursor moved to, it first, at most `rows` (0 for
   all), then Suspended if the last move found a row, else Complete. */
static void send_from(script *s, cursor_state *c, uint32_t rows) {
    trl_buffer body;
    trl_buffer_init(&body);
    uint32_t sent = 0U;
    trl_buffer values;
    trl_buffer_init(&values);
    while (c->at >= 1 && c->at <= ROWS && (rows == 0U || sent < rows)) {
        char text[4];
        (void)snprintf(text, sizeof text, "r%lld", c->at);
        trl_put_u32(&values, 1U);
        trl_put_u8(&values, TRL_TAG_CHARACTER);
        script_put_string(&values, text);
        ++sent;
        if (rows == 0U || sent < rows) {
            ++c->at;
        }
    }
    trl_put_u32(&body, sent);
    trl_put_raw(&body, values.data, values.length);
    script_reply(s, TRL_KIND_ROWS, &body);
    trl_buffer_free(&values);
    trl_buffer_free(&body);
    if (c->at >= 1 && c->at <= ROWS) {
        script_bare(s, TRL_KIND_SUSPENDED);
        return;
    }
    c->at = c->at < 1 ? 0 : ROWS + 1;
    c->open = c->open && c->scrollable;
    script_complete(s, sent == 0U ? NO_DATA_SQLCODE : 0, sent == 0U ? "02000" : "00000", false, false);
}

/* Moves the cursor by a Fetch's orientation and J. */
static void move(cursor_state *c, uint8_t orientation, int64_t j) {
    switch (orientation) {
    case TRL_FETCH_PRIOR:
        --c->at;
        break;
    case TRL_FETCH_FIRST:
        c->at = 1;
        break;
    case TRL_FETCH_LAST:
        c->at = ROWS;
        break;
    case TRL_FETCH_ABSOLUTE:
        c->at = j < 0 ? ROWS + 1 + j : j;
        break;
    case TRL_FETCH_RELATIVE:
        c->at += j;
        break;
    default:
        ++c->at;
        break;
    }
}

/* Answers a Fetch: refused of an orientation on a cursor not scrollable,
   the cursor left as it was. */
static void fetched(script *s, cursor_state *c, trl_slice body) {
    uint32_t rows = (uint32_t)read_le(body.bytes + U32_BYTES, U32_BYTES);
    uint8_t orientation = 0U;
    int64_t j = 0;
    if (body.length > FETCH_FIXED && body.bytes[FETCH_FIXED] == TAIL_ORIENTATION) {
        orientation = body.bytes[FETCH_FIXED + 1U];
        if (orientation == TRL_FETCH_ABSOLUTE || orientation == TRL_FETCH_RELATIVE) {
            j = (int64_t)read_le(body.bytes + FETCH_FIXED + 2U, I64_BYTES);
        }
    }
    c->last_orientation = orientation;
    if (!c->open) {
        script_error(s, -501, "24000", "the cursor is not open", NULL);
    } else if (orientation != 0U && !c->scrollable) {
        script_error(s, SYNTAX_SQLCODE, "42000", "the cursor is not scrollable", NULL);
    } else {
        move(c, orientation, j);
        send_from(s, c, rows);
    }
}

/* A server granting cursors, and scroll if the state says. */
static void serve(script *s, uint8_t kind, trl_slice body) {
    cursor_state *c = s->data;
    static const char *const granted[] = {TRL_CAPABILITY_CURSORS, TRL_CAPABILITY_SCROLL};
    if (kind == TRL_KIND_HELLO) {
        script_ready(s, "ANN", granted, c->grant_scroll ? 2U : 1U);
    } else if (kind == TRL_KIND_PREPARE) {
        script_prepared(s, 0U, 0U, 1U);
    } else if (kind == TRL_KIND_EXECUTE) {
        c->open = true;
        c->scrollable = body.length > EXECUTE_FIXED && body.bytes[EXECUTE_FIXED] == TAIL_SCROLL;
        c->at = 1;
        send_from(s, c, (uint32_t)read_le(body.bytes + EXECUTE_ROWS_AT, U32_BYTES));
    } else if (kind == TRL_KIND_FETCH) {
        fetched(s, c, body);
    } else if (kind == TRL_KIND_CLOSE) {
        c->open = false;
        script_complete(s, 0, "00000", false, false);
    }
}

/* A connection over `s`, its cursor's statement prepared into `out`. */
static trl_conn *prepared(script *s, cursor_state *c, trl_statement **out) {
    script_init(s, serve, c);
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    trl_conn *conn = NULL;
    (void)script_connect(s, trust, NULL, &conn);
    trl_mechanism_free(trust);
    (void)trl_prepare(conn, "SELECT R FROM T", out);
    return conn;
}

/* Whether a batch holds the rows `first` to `last`, and says more if `more`. */
static bool batch_is(trl_result *result, int first, int last, bool more) {
    bool same = result != NULL && trl_result_row_count(result) + (size_t)first == (size_t)last + 1U &&
                trl_result_more(result) == more;
    for (int r = first; same && r <= last; ++r) {
        char text[4];
        (void)snprintf(text, sizeof text, "r%d", r);
        same = strcmp(trl_result_text(result, (size_t)(r - first), 0U), text) == 0;
    }
    trl_result_free(result);
    return same;
}

/* Moves the cursor and fetches at most `rows`; the batch, or null. */
static trl_result *moved(trl_conn *conn, trl_cursor cursor, trl_orientation orientation, int64_t j, uint32_t rows) {
    trl_move by = {orientation, j};
    trl_result *result = NULL;
    (void)trl_cursor_fetch_scrolled(conn, cursor, by, rows, &result);
    return result;
}

/**
 * Verifies: [PROTOCOL Execute 'E'] with `scroll` granted, Execute's tail
 * tag 23 opens the cursor scrollable, its first rows sent as any cursor's;
 * [PROTOCOL Fetch 'F'] tag 24 moves it first by each orientation, PRIOR,
 * FIRST, LAST, ABSOLUTE J and RELATIVE J, J negative counting from the
 * last or back, the row moved to sent first; a Fetch without it moves
 * NEXT; Suspended says the last move found a row [CLIENT Prepared statements].
 */
static void each_orientation_moves_the_cursor(trl_test *test) {
    cursor_state c = {0, false, false, true, 0U};
    script s;
    trl_statement *statement = NULL;
    trl_conn *conn = prepared(&s, &c, &statement);
    trl_cursor cursor = {statement, 0U};
    trl_result *result = NULL;
    TRL_CHECK(test, trl_cursor_open_scrollable(conn, cursor, NULL, 2U, &result) == TRL_OK && c.scrollable);
    TRL_CHECK(test, batch_is(result, 1, 2, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_PRIOR, 0, 1U), 1, 1, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_LAST, 0, 1U), 5, 5, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_FIRST, 0, 1U), 1, 1, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_ABSOLUTE, -2, 2U), 4, 5, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_ABSOLUTE, 3, 1U), 3, 3, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_RELATIVE, -2, 1U), 1, 1, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_RELATIVE, 2, 1U), 3, 3, true));
    TRL_CHECK(test, trl_cursor_fetch(conn, cursor, 1U, &result) == TRL_OK && batch_is(result, 4, 4, true));
    TRL_CHECK(test, c.last_orientation == 0U);
    TRL_CHECK(test, trl_cursor_close(conn, cursor) == TRL_OK && !c.open);
    trl_statement_free(statement);
    trl_conn_free(conn);
    script_free(&s);
}

/**
 * Verifies: [PROTOCOL Fetch 'F'] a move before the first row or after the
 * last finds none, answered by Complete of no data (SQLSTATE 02000), the
 * cursor left there and open, so a move back from it finds the rows again
 * [CLIENT Prepared statements].
 */
static void a_move_off_either_end_finds_none(trl_test *test) {
    cursor_state c = {0, false, false, true, 0U};
    script s;
    trl_statement *statement = NULL;
    trl_conn *conn = prepared(&s, &c, &statement);
    trl_cursor cursor = {statement, 0U};
    trl_result *result = NULL;
    TRL_CHECK(test, trl_cursor_open_scrollable(conn, cursor, NULL, 0U, &result) == TRL_OK);
    TRL_CHECK(test, batch_is(result, 1, 5, false) && c.open);
    result = moved(conn, cursor, TRL_FETCH_ABSOLUTE, 9, 1U);
    TRL_CHECK(test, result != NULL && strcmp(trl_result_sqlstate(result), "02000") == 0);
    TRL_CHECK(test, batch_is(result, 1, 0, false));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_PRIOR, 0, 1U), 5, 5, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_RELATIVE, -10, 1U), 1, 0, false));
    TRL_CHECK(test, trl_cursor_fetch(conn, cursor, 2U, &result) == TRL_OK && batch_is(result, 1, 2, true));
    TRL_CHECK(test, !trl_conn_is_lost(conn) && trl_cursor_close(conn, cursor) == TRL_OK);
    trl_statement_free(statement);
    trl_conn_free(conn);
    script_free(&s);
}

/**
 * Verifies: [PROTOCOL Fetch 'F'] an orientation on a cursor not scrollable
 * fails with the server's SQLSTATE 42000, the cursor left open as it was,
 * the next Fetch reading on from it; an orientation of no move is refused,
 * nothing sent.
 */
static void an_orientation_on_a_forward_cursor_is_refused(trl_test *test) {
    cursor_state c = {0, false, false, true, 0U};
    script s;
    trl_statement *statement = NULL;
    trl_conn *conn = prepared(&s, &c, &statement);
    trl_cursor cursor = {statement, 0U};
    trl_result *result = NULL;
    TRL_CHECK(test, trl_cursor_open(conn, cursor, NULL, 2U, &result) == TRL_OK && !c.scrollable);
    TRL_CHECK(test, batch_is(result, 1, 2, true));
    trl_move prior = {TRL_FETCH_PRIOR, 0};
    TRL_CHECK(test, trl_cursor_fetch_scrolled(conn, cursor, prior, 1U, &result) == TRL_FAILED && result == NULL);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "42000") == 0 && !trl_conn_is_lost(conn));
    TRL_CHECK(test, trl_cursor_fetch(conn, cursor, 1U, &result) == TRL_OK && batch_is(result, 3, 3, true));
    size_t written = s.from_client.length;
    trl_move none = {TRL_FETCH_NEXT, 0};
    /* An orientation past the protocol's, as a program's bad value would be. */
    const int past = TRL_FETCH_RELATIVE + 1;
    memcpy(&none.orientation, &past, sizeof none.orientation);
    TRL_CHECK(test, trl_cursor_fetch_scrolled(conn, cursor, none, 1U, &result) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, s.from_client.length == written);
    trl_statement_free(statement);
    trl_conn_free(conn);
    script_free(&s);
}

/**
 * Verifies: [PROTOCOL Capabilities] `scroll` not granted, a scrollable
 * cursor's open and a move other than NEXT fail sending nothing, the
 * connection kept, and a forward cursor still reads on.
 */
static void scroll_not_granted_sends_nothing(trl_test *test) {
    cursor_state c = {0, false, false, false, 0U};
    script s;
    trl_statement *statement = NULL;
    trl_conn *conn = prepared(&s, &c, &statement);
    TRL_CHECK(test, !trl_conn_granted(conn, TRL_CAPABILITY_SCROLL));
    trl_cursor cursor = {statement, 0U};
    trl_result *result = NULL;
    size_t written = s.from_client.length;
    TRL_CHECK(test, trl_cursor_open_scrollable(conn, cursor, NULL, 1U, &result) == TRL_FAILED);
    trl_move first = {TRL_FETCH_FIRST, 0};
    TRL_CHECK(test, trl_cursor_fetch_scrolled(conn, cursor, first, 1U, &result) == TRL_FAILED);
    TRL_CHECK(test, s.from_client.length == written && !trl_conn_is_lost(conn));
    TRL_CHECK(test, trl_cursor_open(conn, cursor, NULL, 1U, &result) == TRL_OK && batch_is(result, 1, 1, true));
    trl_move next = {TRL_FETCH_NEXT, 0};
    TRL_CHECK(test, trl_cursor_fetch_scrolled(conn, cursor, next, 1U, &result) == TRL_OK);
    TRL_CHECK(test, batch_is(result, 2, 2, true));
    trl_statement_free(statement);
    trl_conn_free(conn);
    script_free(&s);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(each_orientation_moves_the_cursor),
        TRL_TEST_CASE(a_move_off_either_end_finds_none),
        TRL_TEST_CASE(an_orientation_on_a_forward_cursor_is_refused),
        TRL_TEST_CASE(scroll_not_granted_sends_nothing),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
