/**
 * @file held_test.c
 * @brief A server that refuses for good, SQLSTATE 08T01
 * [PROTOCOL Opening a connection], over real sockets to a fake of the
 * test's own. It is never tried again, never passed for the next server
 * [CLIENT Several servers], and a pool's get fails so after one attempt
 * [CLIENT Pools].
 */
#include "codec/kinds.h"
#include "fake.h"
#include "format.h"
#include "harness.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define URI_BYTES 256U

/* Whether `failure` is the fake's refusal for good, as it gave it. */
static bool held(const trl_failure *failure) {
    return trl_failure_sqlcode(failure) == -919 && strcmp(trl_failure_sqlstate(failure), "08T01") == 0 &&
           strcmp(trl_failure_message(failure), FAKE_HELD_MESSAGE) == 0;
}

/* The URI of the hosts `first` then `second`, into `uri` of URI_BYTES. */
static void uri_of(char *uri, const fake *first, const fake *second) {
    trl_format(uri, URI_BYTES, "turborel://ann@127.0.0.1:%u,127.0.0.1:%u/?tls_mode=disable", (unsigned int)first->port,
               (unsigned int)second->port);
}

/* Connects by the URI of the hosts `first` then `second`; whether it
   failed as `first` refused it, the connection lost. */
static bool connect_refused(const fake *first, const fake *second) {
    char uri[URI_BYTES];
    uri_of(uri, first, second);
    trl_conn *conn = NULL;
    bool refused = trl_connect_uri(uri, &conn) == TRL_FAILED && trl_conn_is_lost(conn) && held(trl_conn_failure(conn));
    trl_conn_free(conn);
    return refused;
}

/**
 * Verifies: [CLIENT Several servers] a server that refuses for good
 * (SQLSTATE 08T01) before it reads Hello ends the connect at once with its
 * own failure, the message as it gave it [PROTOCOL Opening a connection].
 * It is connected to once, and the next server never.
 */
static void a_refusal_for_good_before_hello_tries_no_other_server(trl_test *test) {
    fake refusing;
    fake ready;
    memset(&refusing, 0, sizeof refusing);
    memset(&ready, 0, sizeof ready);
    TRL_CHECK(test, fake_start(&refusing, FAKE_HELD, 2, NULL) && fake_start(&ready, FAKE_READY, 1, NULL));
    TRL_CHECK(test, connect_refused(&refusing, &ready));
    fake_stop(&refusing);
    fake_stop(&ready);
    TRL_CHECK(test, refusing.accepted == 1 && ready.accepted == 0);
}

/**
 * Verifies: [CLIENT Several servers] a server that refuses Hello for good
 * (SQLSTATE 08T01) ends the connect at once with its own failure
 * [PROTOCOL Opening a connection], after one Hello, and the next server
 * never connected to.
 */
static void a_refusal_for_good_of_hello_tries_no_other_server(trl_test *test) {
    fake refusing;
    fake ready;
    memset(&refusing, 0, sizeof refusing);
    memset(&ready, 0, sizeof ready);
    TRL_CHECK(test, fake_start(&refusing, FAKE_HELD_AT_HELLO, 2, NULL) && fake_start(&ready, FAKE_READY, 1, NULL));
    TRL_CHECK(test, connect_refused(&refusing, &ready));
    fake_stop(&refusing);
    fake_stop(&ready);
    TRL_CHECK(test, refusing.accepted == 1 && refusing.first[0] == TRL_KIND_HELLO && ready.accepted == 0);
}

/**
 * Verifies: [CLIENT Pools] a get whose new connection is refused for good
 * (SQLSTATE 08T01) fails with that failure after one attempt, none made,
 * and the next server of its settings never connected to
 * [CLIENT Several servers].
 */
static void a_pool_get_refused_for_good_tries_once(trl_test *test) {
    fake refusing;
    fake ready;
    memset(&refusing, 0, sizeof refusing);
    memset(&ready, 0, sizeof ready);
    TRL_CHECK(test, fake_start(&refusing, FAKE_HELD, 2, NULL) && fake_start(&ready, FAKE_READY, 1, NULL));
    char uri[URI_BYTES];
    uri_of(uri, &refusing, &ready);
    trl_settings *settings = NULL;
    trl_pool *pool = NULL;
    TRL_CHECK(test, trl_settings_from_uri(uri, &settings) == TRL_OK);
    TRL_CHECK(test, trl_pool_of_settings(settings, NULL, &pool) == TRL_OK);
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_pool_get(pool, &conn) == TRL_FAILED && held(trl_conn_failure(conn)));
    size_t made = 1U;
    size_t idle = 1U;
    trl_pool_counts(pool, &made, &idle);
    TRL_CHECK(test, made == 0U && idle == 0U);
    trl_conn_free(conn);
    trl_pool_free(pool);
    trl_settings_free(settings);
    fake_stop(&refusing);
    fake_stop(&ready);
    TRL_CHECK(test, refusing.accepted == 1 && ready.accepted == 0);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_refusal_for_good_before_hello_tries_no_other_server),
        TRL_TEST_CASE(a_refusal_for_good_of_hello_tries_no_other_server),
        TRL_TEST_CASE(a_pool_get_refused_for_good_tries_once),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
