/**
 * @file scroll_test.c
 * @brief Scrollable cursors against a live server: a prepared query's
 * cursor opened scrollable and moved by each orientation
 * [PROTOCOL Execute 'E'] [PROTOCOL Fetch 'F'].
 */
#include "format.h"
#include "harness.h"
#include "live.h"
#include "server.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SKIPPED 77
#define PATH_BYTES 1024U
/* The query of the five rows "r1" to "r5". */
#define ROWS_QUERY "SELECT T FROM S ORDER BY K"

/* Runs `sql`, freeing its result; whether it succeeded. */
static bool run(trl_conn *conn, const char *sql) {
    trl_result *result = NULL;
    trl_status ran = trl_query(conn, sql, &result);
    if (ran != TRL_OK) {
        char line[PATH_BYTES];
        (void)trl_failure_text(trl_conn_failure(conn), line, sizeof line);
        (void)fprintf(stderr, "%s: %s\n", sql, line);
    }
    trl_result_free(result);
    return ran == TRL_OK;
}

/* Whether a batch holds the rows `first` to `last`, and says more if
   `more`; it is freed. */
static bool batch_is(trl_result *result, int first, int last, bool more) {
    bool same = result != NULL && trl_result_row_count(result) + (size_t)first == (size_t)last + 1U &&
                trl_result_more(result) == more;
    for (int r = first; same && r <= last; ++r) {
        char text[4];
        (void)snprintf(text, sizeof text, "r%d", r);
        const char *got = trl_result_text(result, (size_t)(r - first), 0U);
        same = got != NULL && strcmp(got, text) == 0;
    }
    if (!same && result != NULL) {
        (void)fprintf(stderr, "rows %zu, more %d, wanted r%d to r%d\n", trl_result_row_count(result),
                      (int)trl_result_more(result), first, last);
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
 * Verifies: [PROTOCOL Execute 'E'] with `scroll` granted, tag 23 opens the
 * cursor scrollable, its first rows sent as any cursor's;
 * [PROTOCOL Fetch 'F'] tag 24 moves it by PRIOR, FIRST, LAST, ABSOLUTE J
 * and RELATIVE J, J negative from the last or back, the row moved to sent
 * first, and a Fetch without it moves NEXT [CLIENT Prepared statements].
 */
static void each_orientation_moves_the_cursor(trl_test *test) {
    trl_conn *conn = live_trusted(NULL);
    TRL_CHECK(test, trl_conn_granted(conn, TRL_CAPABILITY_SCROLL));
    trl_statement *statement = NULL;
    TRL_CHECK(test, trl_prepare(conn, ROWS_QUERY, &statement) == TRL_OK);
    trl_cursor cursor = {statement, 0U};
    trl_result *result = NULL;
    TRL_CHECK(test, trl_cursor_open_scrollable(conn, cursor, NULL, 2U, &result) == TRL_OK);
    TRL_CHECK(test, batch_is(result, 1, 2, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_PRIOR, 0, 1U), 1, 1, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_LAST, 0, 1U), 5, 5, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_FIRST, 0, 1U), 1, 1, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_ABSOLUTE, -2, 2U), 4, 5, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_ABSOLUTE, 3, 1U), 3, 3, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_RELATIVE, -2, 1U), 1, 1, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_RELATIVE, 2, 1U), 3, 3, true));
    TRL_CHECK(test, trl_cursor_fetch(conn, cursor, 1U, &result) == TRL_OK && batch_is(result, 4, 4, true));
    TRL_CHECK(test, trl_cursor_close(conn, cursor) == TRL_OK);
    trl_statement_free(statement);
    trl_conn_free(conn);
}

/* Opens `cursor`, scrollable if `scroll`, its first row read. */
static bool opened(trl_conn *conn, trl_cursor cursor, bool scroll) {
    trl_result *result = NULL;
    trl_status status = scroll ? trl_cursor_open_scrollable(conn, cursor, NULL, 1U, &result)
                               : trl_cursor_open(conn, cursor, NULL, 1U, &result);
    return status == TRL_OK && batch_is(result, 1, 1, true);
}

/* Whether the last call failed with SQLSTATE 24000, the connection kept. */
static bool not_open(trl_conn *conn) {
    return strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "24000") == 0 && !trl_conn_is_lost(conn);
}

/**
 * Verifies: [PROTOCOL Execute 'E'] a transaction's end, COMMIT or
 * ROLLBACK, closes every cursor opened in it, scrollable or not: a Fetch
 * of it then fails (SQLSTATE 24000), as does its Close, and an Execute of
 * its statement opens it anew with no Close before it (Turborel's RULES.md
 * D3680).
 */
static void a_transactions_end_closes_its_cursors(trl_test *test) {
    trl_conn *conn = live_trusted(NULL);
    trl_statement *statement = NULL;
    TRL_CHECK(test, trl_prepare(conn, ROWS_QUERY, &statement) == TRL_OK);
    trl_cursor cursor = {statement, 0U};
    static const char *const ends[] = {"COMMIT", "ROLLBACK"};
    for (size_t i = 0U; i < 4U; ++i) {
        bool scroll = i % 2U == 0U;
        trl_result *result = NULL;
        TRL_CHECK(test, opened(conn, cursor, scroll) && run(conn, ends[i / 2U]));
        TRL_CHECK(test, trl_cursor_fetch(conn, cursor, 1U, &result) == TRL_FAILED && not_open(conn));
        TRL_CHECK(test, trl_cursor_close(conn, cursor) == TRL_FAILED && not_open(conn));
        TRL_CHECK(test, opened(conn, cursor, scroll) && trl_cursor_close(conn, cursor) == TRL_OK);
        TRL_CHECK(test, run(conn, "ROLLBACK"));
    }
    trl_statement_free(statement);
    trl_conn_free(conn);
}

/**
 * Verifies: [PROTOCOL Fetch 'F'] a move after the last row or before the
 * first finds none, Complete of no data (SQLSTATE 02000), the cursor left
 * there and open; opened under autocommit with `fetch-ends`, its
 * transaction ends at its Close alone [PROTOCOL Execute 'E'].
 */
static void a_move_off_either_end_finds_none(trl_test *test) {
    trl_conn *conn = live_trusted(NULL);
    trl_statement *statement = NULL;
    TRL_CHECK(test, trl_prepare(conn, ROWS_QUERY, &statement) == TRL_OK);
    trl_cursor cursor = {statement, 0U};
    trl_result *result = NULL;
    TRL_CHECK(test, trl_conn_set_autocommit(conn, true) == TRL_OK);
    TRL_CHECK(test, trl_cursor_open_scrollable(conn, cursor, NULL, 0U, &result) == TRL_OK);
    TRL_CHECK(test, batch_is(result, 1, 5, false) && trl_conn_in_transaction(conn));
    result = moved(conn, cursor, TRL_FETCH_ABSOLUTE, 9, 1U);
    TRL_CHECK(test, result != NULL && strcmp(trl_result_sqlstate(result), "02000") == 0);
    TRL_CHECK(test, batch_is(result, 1, 0, false));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_PRIOR, 0, 1U), 5, 5, true));
    TRL_CHECK(test, batch_is(moved(conn, cursor, TRL_FETCH_RELATIVE, -10, 1U), 1, 0, false));
    TRL_CHECK(test, trl_cursor_fetch(conn, cursor, 2U, &result) == TRL_OK && batch_is(result, 1, 2, true));
    TRL_CHECK(test, trl_conn_in_transaction(conn));
    TRL_CHECK(test, trl_cursor_close(conn, cursor) == TRL_OK && !trl_conn_in_transaction(conn));
    trl_statement_free(statement);
    trl_conn_free(conn);
}

/**
 * Verifies: [PROTOCOL Fetch 'F'] an orientation on a cursor not scrollable
 * fails (SQLSTATE 42000), the connection kept and the cursor left open
 * where it was, the next Fetch reading on from it.
 */
static void an_orientation_on_a_forward_cursor_fails(trl_test *test) {
    trl_conn *conn = live_trusted(NULL);
    TRL_CHECK(test, trl_conn_set_autocommit(conn, false) == TRL_OK);
    trl_statement *statement = NULL;
    TRL_CHECK(test, trl_prepare(conn, ROWS_QUERY, &statement) == TRL_OK);
    trl_cursor cursor = {statement, 0U};
    trl_result *result = NULL;
    TRL_CHECK(test, trl_cursor_open(conn, cursor, NULL, 2U, &result) == TRL_OK && batch_is(result, 1, 2, true));
    TRL_CHECK(test, moved(conn, cursor, TRL_FETCH_PRIOR, 0, 1U) == NULL);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "42000") == 0 && !trl_conn_is_lost(conn));
    TRL_CHECK(test, trl_cursor_fetch(conn, cursor, 1U, &result) == TRL_OK && batch_is(result, 3, 3, true));
    TRL_CHECK(test, trl_cursor_close(conn, cursor) == TRL_OK);
    TRL_CHECK(test, run(conn, "ROLLBACK"));
    trl_statement_free(statement);
    trl_conn_free(conn);
}

int main(int argc, char **argv) {
    char cwd[PATH_BYTES];
    char dir[PATH_BYTES + sizeof "/live-scroll"];
    if (getcwd(cwd, sizeof cwd) == NULL) {
        return EXIT_FAILURE;
    }
    trl_format(dir, sizeof dir, "%s/live-scroll", cwd);
    const char *why = NULL;
    if (!server_start(&live_server, dir, false, &why)) {
        (void)fprintf(stderr, "%s\n", why);
        return getenv("TRL_TEST_SERVER") == NULL ? SKIPPED : EXIT_FAILURE; // NOLINT(concurrency-mt-unsafe)
    }
    trl_conn *owner = live_trusted(NULL);
    bool ready = owner != NULL && run(owner, "CREATE SCHEMA AUTHORIZATION ANN") &&
                 run(owner, "CREATE TABLE S (K INTEGER, T VARCHAR(4))") &&
                 run(owner, "INSERT INTO S VALUES (1, 'r1'), (2, 'r2'), (3, 'r3'), (4, 'r4'), (5, 'r5')") &&
                 run(owner, "COMMIT");
    trl_conn_free(owner);
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(each_orientation_moves_the_cursor),
        TRL_TEST_CASE(a_move_off_either_end_finds_none),
        TRL_TEST_CASE(an_orientation_on_a_forward_cursor_fails),
        TRL_TEST_CASE(a_transactions_end_closes_its_cursors),
    };
    int result = ready ? trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases)) : EXIT_FAILURE;
    server_stop(&live_server);
    return result;
}
