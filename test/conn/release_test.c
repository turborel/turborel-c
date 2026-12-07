/**
 * @file release_test.c
 * @brief A statement the program lets go of, by trl_statement_free(),
 * deallocated on the server before the connection's next request, over a
 * scripted server [PROTOCOL Deallocate 'D'] [CLIENT Prepared statements].
 */
#include "codec/buffer.h"
#include "codec/kinds.h"
#include "harness.h"
#include "script.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The bytes of a u32. */
#define U32_BYTES 4U

/* The numbers of the statements the server was asked to deallocate. */
typedef struct deallocated {
    uint32_t numbers[SCRIPT_REQUESTS];
    size_t count;
} deallocated;

/* A little-endian u32 at the start of `body`. */
static uint32_t u32_of(trl_slice body) {
    uint32_t value = 0U;
    for (size_t i = U32_BYTES; i > 0U; --i) {
        value = (value << 8U) | body.bytes[i - 1U];
    }
    return value;
}

/* Answers Hello with Ready granting reset and describe, Prepare and
   Describe with Prepared of the number asked, and every other request
   with Complete, noting each Deallocate's number. */
static void serving(script *s, uint8_t kind, trl_slice body) {
    deallocated *d = s->data;
    static const char *const granted[] = {TRL_CAPABILITY_RESET, TRL_CAPABILITY_DESCRIBE};
    if (kind == TRL_KIND_HELLO) {
        script_ready(s, "ANN", granted, 2U);
    } else if (kind == TRL_KIND_PREPARE) {
        script_prepared(s, u32_of(body), 0U, 1U);
    } else if (kind == TRL_KIND_DESCRIBE) {
        script_prepared(s, 0U, 0U, 1U);
    } else if (kind == TRL_KIND_DEALLOCATE) {
        d->numbers[d->count++] = u32_of(body);
        script_complete(s, 0, "00000", false, false);
    } else if (kind != TRL_KIND_TERMINATE) {
        script_complete(s, 0, "00000", false, false);
    }
}

/* A connection over `s` noting the Deallocates in `d`. */
static trl_conn *connected(script *s, deallocated *d) {
    memset(d, 0, sizeof *d);
    script_init(s, serving, d);
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    trl_conn *conn = NULL;
    (void)script_connect(s, trust, NULL, &conn);
    trl_mechanism_free(trust);
    return conn;
}

/* Runs a query, whether it succeeded. */
static bool queried(trl_conn *conn) {
    trl_result *result = NULL;
    trl_status ran = trl_query(conn, "VALUES 1", &result);
    trl_result_free(result);
    return ran == TRL_OK;
}

/**
 * Verifies: [CLIENT Prepared statements] a statement freed is deallocated
 * before the connection's next request, which then reads its own reply;
 * one deallocated already, or described anew, is not deallocated again
 * as its handle is freed [PROTOCOL Deallocate 'D'].
 */
static void a_statement_freed_is_deallocated_before_the_next_request(trl_test *test) {
    script s;
    deallocated d;
    trl_conn *conn = connected(&s, &d);
    trl_statement *first = NULL;
    trl_statement *second = NULL;
    TRL_CHECK(test,
              trl_prepare(conn, "VALUES 1", &first) == TRL_OK && trl_prepare(conn, "VALUES 2", &second) == TRL_OK);
    trl_statement_free(first);
    TRL_CHECK(test, d.count == 0U && queried(conn) && d.count == 1U && d.numbers[0] == 0U);
    trl_statement *again = NULL;
    TRL_CHECK(test, trl_describe(conn, second, &again) == TRL_OK);
    trl_statement_free(again);
    TRL_CHECK(test, trl_deallocate(conn, second) == TRL_OK && d.count == 2U && d.numbers[1] == 1U);
    trl_statement_free(second);
    TRL_CHECK(test, queried(conn) && d.count == 2U && !trl_conn_is_lost(conn));
    trl_conn_free(conn);
    script_free(&s);
}

/**
 * Verifies: [CLIENT Prepared statements] a statement freed after its
 * session was renewed by Reset, or after its connection was freed, is not
 * deallocated, as the session's end released it [PROTOCOL Reset 'W'].
 */
static void a_statement_of_a_session_ended_is_not_deallocated(trl_test *test) {
    script s;
    deallocated d;
    trl_conn *conn = connected(&s, &d);
    trl_statement *statement = NULL;
    TRL_CHECK(test, trl_prepare(conn, "VALUES 1", &statement) == TRL_OK && trl_conn_reset(conn) == TRL_OK);
    trl_statement_free(statement);
    TRL_CHECK(test, queried(conn) && d.count == 0U);
    TRL_CHECK(test, trl_prepare(conn, "VALUES 1", &statement) == TRL_OK);
    trl_conn_free(conn);
    trl_statement_free(statement);
    TRL_CHECK(test, d.count == 0U);
    script_free(&s);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_statement_freed_is_deallocated_before_the_next_request),
        TRL_TEST_CASE(a_statement_of_a_session_ended_is_not_deallocated),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
