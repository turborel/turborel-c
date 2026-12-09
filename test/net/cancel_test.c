/**
 * @file cancel_test.c
 * @brief A Cancel kept to the statement it was meant for, over fakes of the
 * test's own on real sockets: one of a call that has ended sends nothing,
 * and the connection sends no request while a Cancel of it is in flight
 * [PROTOCOL Cancel 'Z'].
 */
#include "codec/kinds.h"
#include "fake.h"
#include "harness.h"
#include "sync.h"
#include "turborel/turborel.h"

/* The platform declares its threads in headers of its own, which the
   include checker does not know (R-LINT-3). */
// NOLINTBEGIN(misc-include-cleaner)
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* How long the Cancel in flight waits for the fake, which holds it, in
   milliseconds; how long after it the connection's next request is made;
   and how much the request must have waited, with room for the clock. */
#define HELD_MS 2000U
#define AFTER_MS 300U
#define WAITED_MS 1200U

/* Connects to the fake `f` as ann by trust. */
static trl_conn *trusted(const fake *f) {
    trl_target *target = NULL;
    trl_mechanism *trust = NULL;
    trl_conn *conn = NULL;
    (void)trl_target_tcp("127.0.0.1", f->port, &target);
    (void)trl_mechanism_trust(&trust);
    if (trl_connect(target, "ann", trust, NULL, &conn) != TRL_OK) {
        trl_conn_free(conn);
        conn = NULL;
    }
    trl_mechanism_free(trust);
    trl_target_free(target);
    return conn;
}

/**
 * Verifies: [PROTOCOL Cancel 'Z'] a Cancel of a call marked ended sends
 * nothing, no connection made for it, so a Cancel that comes late never
 * stops the connection's next statement; one of a ticket 0 or of no
 * canceller is refused [CLIENT Running statements].
 */
static void a_cancel_of_a_call_ended_sends_nothing(trl_test *test) {
    fake f;
    memset(&f, 0, sizeof f);
    TRL_CHECK(test, fake_start(&f, FAKE_READY, 2, NULL));
    trl_conn *conn = trusted(&f);
    trl_canceller *canceller = NULL;
    TRL_CHECK(test, conn != NULL && trl_canceller_new(conn, &canceller) == TRL_OK);
    uint64_t ticket = 0U;
    TRL_CHECK(test, trl_conn_call_begin(conn, &ticket) == TRL_OK && ticket != 0U);
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_OK);
    trl_conn_call_end(conn, ticket);
    TRL_CHECK(test, trl_cancel_call(canceller, ticket) == TRL_OK && trl_conn_ping(conn) == TRL_OK);
    TRL_CHECK(test, trl_cancel_call(canceller, 0U) == TRL_INVALID_ARGUMENT &&
                        trl_cancel_call(NULL, ticket) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_conn_call_begin(conn, NULL) == TRL_INVALID_ARGUMENT);
    trl_canceller_free(canceller);
    trl_conn_free(conn);
    fake_stop(&f);
    TRL_CHECK(test, f.first[0] == TRL_KIND_HELLO && f.first[1] == 0U);
}

/* A Cancel sent from a thread of its own, held by the fake. */
static void *cancelling(void *argument) {
    (void)trl_cancel_within(argument, HELD_MS);
    return NULL;
}

/**
 * Verifies: [PROTOCOL Cancel 'Z'] while a Cancel of the connection is in
 * flight, the connection sends no request: its next waits until the
 * server has the Cancel, so the Cancel finds the statement it was sent
 * for, or none, never the next.
 */
static void no_request_goes_while_a_cancel_is_in_flight(trl_test *test) {
    fake f;
    memset(&f, 0, sizeof f);
    TRL_CHECK(test, fake_start(&f, FAKE_READY_HOLDING, 2, NULL));
    trl_conn *conn = trusted(&f);
    trl_canceller *canceller = NULL;
    TRL_CHECK(test, conn != NULL && trl_canceller_new(conn, &canceller) == TRL_OK);
    pthread_t thread;
    TRL_CHECK(test, pthread_create(&thread, NULL, cancelling, canceller) == 0);
    trl_sleep_ms(AFTER_MS);
    uint64_t before = trl_now_ms();
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_OK && trl_now_ms() - before >= WAITED_MS);
    (void)pthread_join(thread, NULL);
    trl_canceller_free(canceller);
    trl_conn_free(conn);
    fake_stop(&f);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_cancel_of_a_call_ended_sends_nothing),
        TRL_TEST_CASE(no_request_goes_while_a_cancel_is_in_flight),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
// NOLINTEND(misc-include-cleaner)
