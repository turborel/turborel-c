/**
 * @file cancel_test.c
 * @brief Cancels that come late against a live server: a thread cancels
 * half a connection's calls, each at a random moment within 3 ms of its
 * start, often after it has ended, and no other call is ever stopped
 * [PROTOCOL Cancel 'Z'] [CLIENT Running statements].
 */
#ifndef __APPLE__
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
#define _POSIX_C_SOURCE 200809L
#endif
#include "format.h"
#include "harness.h"
#include "live.h"
#include "server.h"
#include "sync.h"
#include "turborel/turborel.h"

/* The platform declares its threads in headers of its own, which the
   include checker does not know (R-LINT-3). */
// NOLINTBEGIN(misc-include-cleaner)
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SKIPPED 77
#define PATH_BYTES 1024U
/* How long the calls run, in milliseconds. */
#define RUN_MS 8000U
/* The most a Cancel waits after its call begins, in microseconds. */
#define LATE_US 3000U
/* The nanoseconds of a microsecond, and xorshift32's shifts. */
#define NS_PER_US 1000L
#define XS_A 13U
#define XS_B 17U
#define XS_C 5U
/* A query that runs for a millisecond or so. */
#define QUERY                                                                                                          \
    "WITH RECURSIVE R(N) AS (SELECT CAST(1 AS INTEGER) FROM (VALUES (1)) AS V(X) UNION ALL SELECT N + 1 FROM R WHERE " \
    "N < 3000) "                                                                                                       \
    "SELECT COUNT(*) FROM R"

/* The call the canceller is told of: its ticket, whether to cancel it,
   and whether the calls are over. */
typedef struct told {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    uint64_t ticket;
    bool doomed;
    bool over;
    trl_canceller *canceller;
} told;

/* Cancels each doomed call it is told of, at a random moment within
   LATE_US of its start. */
static void *cancelling(void *argument) {
    told *t = argument;
    uint64_t seen = 0U;
    uint32_t state = 7U;
    for (;;) {
        (void)pthread_mutex_lock(&t->lock);
        while (!t->over && t->ticket == seen) {
            (void)pthread_cond_wait(&t->changed, &t->lock);
        }
        bool over = t->over;
        uint64_t ticket = t->ticket;
        bool doomed = t->doomed;
        (void)pthread_mutex_unlock(&t->lock);
        if (over) {
            return NULL;
        }
        seen = ticket;
        if (doomed) {
            /* A draw of xorshift32, enough to spread the Cancels. */
            state ^= state << XS_A;
            state ^= state >> XS_B;
            state ^= state << XS_C;
            long late = (long)(state % LATE_US);
            struct timespec wait = {0, late * NS_PER_US};
            (void)nanosleep(&wait, NULL);
            (void)trl_cancel_call(t->canceller, ticket);
        }
    }
}

/* Tells the canceller of a call begun. */
static void tell(told *t, uint64_t ticket, bool doomed) {
    (void)pthread_mutex_lock(&t->lock);
    t->ticket = ticket;
    t->doomed = doomed;
    (void)pthread_cond_signal(&t->changed);
    (void)pthread_mutex_unlock(&t->lock);
}

/**
 * Verifies: [PROTOCOL Cancel 'Z'] for 8 s a connection runs calls one
 * after another while a thread cancels every other one, by its ticket, at
 * a random moment within 3 ms of its start, often after it has ended: no
 * call not cancelled ever fails with SQLCODE -920 (TB920), as a Cancel of
 * a call ended sends nothing and the connection sends no request while
 * one is in flight [CLIENT Running statements].
 */
static void a_late_cancel_never_stops_another_call(trl_test *test) {
    trl_conn *conn = live_trusted(NULL);
    told t;
    memset(&t, 0, sizeof t);
    (void)pthread_mutex_init(&t.lock, NULL);
    (void)pthread_cond_init(&t.changed, NULL);
    TRL_CHECK(test, conn != NULL && trl_canceller_new(conn, &t.canceller) == TRL_OK);
    pthread_t thread;
    TRL_CHECK(test, pthread_create(&thread, NULL, cancelling, &t) == 0);
    size_t innocent = 0U;
    size_t innocent_stopped = 0U;
    size_t stopped = 0U;
    uint64_t end = trl_now_ms() + RUN_MS;
    for (uint64_t i = 0U; trl_now_ms() < end; ++i) {
        uint64_t ticket = 0U;
        (void)trl_conn_call_begin(conn, &ticket);
        bool doomed = i % 2U == 0U;
        tell(&t, ticket, doomed);
        trl_result *result = NULL;
        trl_status ran = trl_query(conn, QUERY, &result);
        trl_result_free(result);
        trl_conn_call_end(conn, ticket);
        bool cancelled = ran == TRL_FAILED && trl_failure_sqlcode(trl_conn_failure(conn)) == -920;
        innocent += doomed ? 0U : 1U;
        innocent_stopped += !doomed && cancelled ? 1U : 0U;
        stopped += doomed && cancelled ? 1U : 0U;
        if (ran != TRL_OK && !cancelled) {
            (void)fprintf(stderr, "call %llu: %s %s\n", (unsigned long long)i,
                          trl_failure_sqlstate(trl_conn_failure(conn)), trl_failure_message(trl_conn_failure(conn)));
        }
    }
    (void)pthread_mutex_lock(&t.lock);
    t.over = true;
    (void)pthread_cond_signal(&t.changed);
    (void)pthread_mutex_unlock(&t.lock);
    (void)pthread_join(thread, NULL);
    (void)fprintf(stderr, "%zu calls not cancelled, %zu of them stopped; %zu cancelled calls stopped\n", innocent,
                  innocent_stopped, stopped);
    TRL_CHECK(test, innocent > 0U && innocent_stopped == 0U);
    trl_canceller_free(t.canceller);
    (void)pthread_cond_destroy(&t.changed);
    (void)pthread_mutex_destroy(&t.lock);
    trl_conn_free(conn);
}

int main(int argc, char **argv) {
    char cwd[PATH_BYTES];
    char dir[PATH_BYTES + sizeof "/live-cancel"];
    if (getcwd(cwd, sizeof cwd) == NULL) {
        return EXIT_FAILURE;
    }
    trl_format(dir, sizeof dir, "%s/live-cancel", cwd);
    const char *why = NULL;
    if (!server_start(&live_server, dir, false, &why)) {
        (void)fprintf(stderr, "%s\n", why);
        return getenv("TRL_TEST_SERVER") == NULL ? SKIPPED : EXIT_FAILURE; // NOLINT(concurrency-mt-unsafe)
    }
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_late_cancel_never_stops_another_call),
    };
    int result = trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
    server_stop(&live_server);
    return result;
}
// NOLINTEND(misc-include-cleaner)
