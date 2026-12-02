/**
 * @file refused_test.c
 * @brief A login refused for good, SQLSTATE 08T01
 * [PROTOCOL Opening a connection], over a stream of the test's own. The
 * server's Error sent before Hello is read, so read even when Hello
 * cannot be written, or in reply to Hello, is the failure as the server
 * gave it.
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

#define HELD "the database is held: the account is suspended, call support"

/* Refuses Hello for good, as a server whose database is held. */
static void holding(script *s, uint8_t kind, trl_slice body) {
    (void)body;
    if (kind == TRL_KIND_HELLO) {
        script_error(s, -919, "08T01", HELD, NULL);
    }
}

/* Whether the connection is lost, refused for good as the server said. */
static bool refused_for_good(const trl_conn *conn) {
    const trl_failure *failure = trl_conn_failure(conn);
    return trl_conn_is_lost(conn) && trl_failure_sqlcode(failure) == -919 &&
           strcmp(trl_failure_sqlstate(failure), "08T01") == 0 && strcmp(trl_failure_message(failure), HELD) == 0;
}

/**
 * Verifies: [PROTOCOL Opening a connection] an Error the server sent before
 * reading Hello, whose peer closed so Hello cannot be written, is read and
 * is the failure, SQLSTATE 08T01 and its message as given; with nothing
 * sent, the write's own failure (SQLSTATE 08006).
 */
static void an_error_before_hello_is_read_though_hello_cannot_be_written(trl_test *test) {
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    script s;
    script_init(&s, NULL, NULL);
    script_error(&s, -919, "08T01", HELD, NULL);
    s.fail_writes = true;
    trl_conn *conn = NULL;
    TRL_CHECK(test, script_connect(&s, trust, NULL, &conn) == TRL_FAILED);
    TRL_CHECK(test, refused_for_good(conn) && s.requests == 0U && s.closed);
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_FAILED && refused_for_good(conn));
    trl_conn_free(conn);
    script_free(&s);
    script_init(&s, NULL, NULL);
    s.fail_writes = true;
    TRL_CHECK(test, script_connect(&s, trust, NULL, &conn) == TRL_FAILED && trl_conn_is_lost(conn));
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08006") == 0);
    TRL_CHECK(test, strcmp(trl_failure_message(trl_conn_failure(conn)),
                           "cannot send: the program's stream failed to write") == 0);
    trl_conn_free(conn);
    script_free(&s);
    trl_mechanism_free(trust);
}

/**
 * Verifies: [PROTOCOL Opening a connection] an Error sent before Hello is
 * read, Hello written all the same, and an Error in reply to Hello, are
 * each the failure, SQLSTATE 08T01 and the message as the server gave it,
 * the connection lost and closed.
 */
static void a_refusal_for_good_before_or_after_hello_is_the_failure(trl_test *test) {
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    script s;
    script_init(&s, NULL, NULL);
    script_error(&s, -919, "08T01", HELD, NULL);
    trl_conn *conn = NULL;
    TRL_CHECK(test, script_connect(&s, trust, NULL, &conn) == TRL_FAILED);
    TRL_CHECK(test, refused_for_good(conn) && s.requests == 1U && s.kinds[0] == TRL_KIND_HELLO && s.closed);
    trl_conn_free(conn);
    script_free(&s);
    script_init(&s, holding, NULL);
    TRL_CHECK(test, script_connect(&s, trust, NULL, &conn) == TRL_FAILED);
    TRL_CHECK(test, refused_for_good(conn) && s.requests == 1U && s.closed);
    trl_conn_free(conn);
    script_free(&s);
    trl_mechanism_free(trust);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(an_error_before_hello_is_read_though_hello_cannot_be_written),
        TRL_TEST_CASE(a_refusal_for_good_before_or_after_hello_is_the_failure),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
