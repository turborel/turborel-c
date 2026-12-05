/**
 * @file socket_test.c
 * @brief Connections over real sockets, to a server of the test's own
 * [CLIENT Connecting] [CLIENT Timeouts]: TCP and Unix sockets opened,
 * what the system says when they cannot be, the connect timeout bounding
 * a login, and cancel over a connection of its own [PROTOCOL Cancel 'Z'].
 */
#include "codec/kinds.h"
#include "fake.h"
#include "format.h"
#include "harness.h"
#include "sync.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#define SHORT_MS 100U
#define CANCEL_MS 50U
#define PATH_BYTES 104U

/* Connects to `target` as ann by trust, with a connect timeout of `ms`. */
static trl_status trusted(const trl_target *target, uint32_t ms, trl_conn **conn) {
    trl_conn_options *options = NULL;
    (void)trl_conn_options_new(&options);
    (void)trl_conn_options_timeouts(options, ms, TRL_NO_LIMIT);
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    trl_status made = trl_connect(target, "ann", trust, options, conn);
    trl_mechanism_free(trust);
    trl_conn_options_free(options);
    return made;
}

/* Whether the connection failed with a message beginning `prefix`, SQLSTATE 08006. */
static bool failed_with(const trl_conn *conn, const char *prefix) {
    const trl_failure *failure = trl_conn_failure(conn);
    return strncmp(trl_failure_message(failure), prefix, strlen(prefix)) == 0 &&
           strcmp(trl_failure_sqlstate(failure), "08006") == 0;
}

/**
 * Verifies: [CLIENT Connecting] over TCP, a login answered by Ready; Ping,
 * the read timeout set, a canceller sending the key alone over a
 * connection of its own, and Terminate.
 */
static void tcp_connects_and_cancels(trl_test *test) {
    fake f;
    TRL_CHECK(test, fake_start(&f, FAKE_READY, 2, NULL));
    trl_target *target = NULL;
    TRL_CHECK(test, trl_target_tcp("127.0.0.1", f.port, &target) == TRL_OK);
    trl_conn *conn = NULL;
    TRL_CHECK(test, trusted(target, TRL_CONNECT_WITHIN_MS, &conn) == TRL_OK);
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_OK);
    TRL_CHECK(test, trl_conn_set_read_timeout(conn, TRL_CONNECT_WITHIN_MS) == TRL_OK);
    TRL_CHECK(test, trl_conn_read_timeout(conn) == TRL_CONNECT_WITHIN_MS);
    trl_canceller *canceller = NULL;
    TRL_CHECK(test, trl_canceller_new(conn, &canceller) == TRL_OK);
    /* The fake takes one connection at a time: the session ends first. */
    TRL_CHECK(test, trl_conn_terminate(conn) == TRL_OK);
    TRL_CHECK(test, trl_cancel(canceller) == TRL_OK && trl_canceller_failure(canceller) != NULL);
    trl_conn_free(conn);
    fake_stop(&f);
    TRL_CHECK(test, f.first[0] == 'H' && f.first[1] == 'Z');
    trl_canceller_free(canceller);
    trl_target_free(target);
}

/**
 * Verifies: [CLIENT Timeouts] the connect timeout bounds each step of the
 * login: a server that never answers loses the connection (SQLSTATE
 * 08006), saying it did not answer in time; a cancel gives up after its
 * own limit.
 */
static void a_silent_server_runs_the_timeouts_out(trl_test *test) {
    fake f;
    TRL_CHECK(test, fake_start(&f, FAKE_SILENT, 2, NULL));
    trl_target *target = NULL;
    (void)trl_target_tcp("localhost", f.port, &target);
    trl_conn *conn = NULL;
    TRL_CHECK(test, trusted(target, SHORT_MS, &conn) == TRL_FAILED && trl_conn_is_lost(conn));
    TRL_CHECK(test, failed_with(conn, "cannot receive: the server did not answer in time"));
    trl_conn_free(conn);
    trl_canceller *canceller = NULL;
    trl_target *again = NULL;
    (void)trl_target_tcp("127.0.0.1", f.port, &again);
    TRL_CHECK(test, trusted(again, SHORT_MS, &conn) == TRL_FAILED);
    TRL_CHECK(test, trl_canceller_new(conn, &canceller) == TRL_FAILED && canceller == NULL);
    trl_conn_free(conn);
    fake_stop(&f);
    trl_target_free(again);
    trl_target_free(target);
}

/**
 * Verifies: [CLIENT Connecting] what the system says when a connection
 * cannot be made: refused, a host not found, a socket not there or of a
 * path too long (SQLSTATE 08006).
 */
static void the_system_says_why_it_cannot_connect(trl_test *test) {
    trl_target *target = NULL;
    trl_conn *conn = NULL;
    (void)trl_target_tcp("127.0.0.1", fake_closed_port(), &target);
    TRL_CHECK(test, trusted(target, SHORT_MS, &conn) == TRL_FAILED);
    TRL_CHECK(test, failed_with(conn, "cannot connect: ") &&
                        strstr(trl_failure_message(trl_conn_failure(conn)), "(os error") != NULL);
    trl_conn_free(conn);
    trl_target_free(target);
    (void)trl_target_tcp("no-such-host.invalid", TRL_DEFAULT_PORT, &target);
    TRL_CHECK(test, trusted(target, SHORT_MS, &conn) == TRL_FAILED);
    TRL_CHECK(test, failed_with(conn, "cannot connect: failed to lookup address information: "));
    trl_conn_free(conn);
    trl_target_free(target);
    (void)trl_target_local("/nonexistent/turborel.sock", &target);
    TRL_CHECK(test, trusted(target, SHORT_MS, &conn) == TRL_FAILED);
    TRL_CHECK(test, failed_with(conn, "cannot connect: No such file or directory"));
    trl_conn_free(conn);
    trl_target_free(target);
    char path[PATH_BYTES * 2U];
    memset(path, 'x', sizeof path - 1U);
    path[0] = '/';
    path[sizeof path - 1U] = '\0';
    (void)trl_target_local(path, &target);
    TRL_CHECK(test, trusted(target, SHORT_MS, &conn) == TRL_FAILED);
    TRL_CHECK(test, failed_with(conn, "cannot connect: path must be shorter than SUN_LEN"));
    trl_conn_free(conn);
    trl_target_free(target);
}

/**
 * Verifies: [CLIENT Connecting] over a Unix socket, a login answered;
 * `password` goes over it, a secret refused over plain TCP before any
 * connection is made (SQLSTATE 28000).
 */
static void a_unix_socket_takes_a_secret_tcp_does_not(trl_test *test) {
    char path[PATH_BYTES];
    trl_format(path, sizeof path, "fake-%ld.sock", (long)time(NULL));
    fake f;
    TRL_CHECK(test, fake_start(&f, FAKE_READY, 1, path));
    trl_target *target = NULL;
    (void)trl_target_local(path, &target);
    trl_mechanism *password = NULL;
    (void)trl_mechanism_password("secret", &password);
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_connect(target, "ann", password, NULL, &conn) == TRL_OK);
    trl_conn_free(conn);
    fake_stop(&f);
    trl_target_free(target);
    (void)trl_target_tcp("127.0.0.1", fake_closed_port(), &target);
    TRL_CHECK(test, trl_connect(target, "ann", password, NULL, &conn) == TRL_FAILED);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "28000") == 0);
    TRL_CHECK(test, strcmp(trl_failure_message(trl_conn_failure(conn)),
                           "password is sent only over TLS, a Unix socket or a named pipe, never over plain TCP") == 0);
    trl_conn_free(conn);
    trl_mechanism_free(password);
    trl_target_free(target);
}

/**
 * Verifies: [PROTOCOL Cancel 'Z'] a cancel to a server that closes at once
 * is done; to one that never closes, it gives up after its limit; to one
 * not there, it says why.
 */
static void a_cancel_gives_up_in_time(trl_test *test) {
    fake f;
    TRL_CHECK(test, fake_start(&f, FAKE_READY_HOLDING, 2, NULL));
    trl_target *target = NULL;
    (void)trl_target_tcp("127.0.0.1", f.port, &target);
    trl_conn *conn = NULL;
    TRL_CHECK(test, trusted(target, TRL_CONNECT_WITHIN_MS, &conn) == TRL_OK);
    trl_canceller *canceller = NULL;
    TRL_CHECK(test, trl_canceller_new(conn, &canceller) == TRL_OK);
    trl_conn_free(conn);
    clock_t began = clock();
    TRL_CHECK(test, trl_cancel_within(canceller, CANCEL_MS) == TRL_FAILED);
    TRL_CHECK(test, strncmp(trl_failure_message(trl_canceller_failure(canceller)), "cannot receive: ", 16U) == 0);
    TRL_CHECK(test, (clock() - began) / CLOCKS_PER_SEC < TRL_CANCEL_WITHIN_MS / 1000U);
    fake_stop(&f);
    TRL_CHECK(test, trl_cancel_within(canceller, CANCEL_MS) == TRL_FAILED);
    TRL_CHECK(test, strncmp(trl_failure_message(trl_canceller_failure(canceller)), "cannot connect: ", 16U) == 0);
    trl_canceller_free(canceller);
    TRL_CHECK(test, trl_cancel(NULL) == TRL_INVALID_ARGUMENT && trl_canceller_failure(NULL) == NULL);
    TRL_CHECK(test, trl_canceller_new(NULL, &canceller) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_canceller_new(NULL, NULL) == TRL_INVALID_ARGUMENT);
    trl_canceller_free(NULL);
    trl_target_free(target);
}

/**
 * Verifies: [CLIENT Several servers] a server that refuses a login as its
 * database is opened again (SQLSTATE 08004) is left, and the next server
 * tried and kept; alone, its refusal is the failure, of class 08, never
 * told as credentials refused (28000) [CLIENT Connecting].
 */
static void a_login_refused_for_now_tries_the_next_server(trl_test *test) {
    fake refusing;
    fake ready;
    memset(&refusing, 0, sizeof refusing);
    memset(&ready, 0, sizeof ready);
    TRL_CHECK(test, fake_start(&refusing, FAKE_REFUSING, 2, NULL) && fake_start(&ready, FAKE_READY, 1, NULL));
    char uri[PATH_BYTES * 2U];
    trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u,127.0.0.1:%u/?tls_mode=disable",
               (unsigned int)refusing.port, (unsigned int)ready.port);
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_OK && trl_conn_ping(conn) == TRL_OK);
    TRL_CHECK(test, refusing.first[0] == TRL_KIND_HELLO && ready.first[0] == TRL_KIND_HELLO);
    trl_conn_free(conn);
    trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u/?tls_mode=disable", (unsigned int)refusing.port);
    conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_FAILED && trl_conn_is_lost(conn));
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08004") == 0);
    trl_conn_free(conn);
    fake_stop(&refusing);
    fake_stop(&ready);
}

/**
 * Verifies: [CLIENT Several servers] a server that refuses as its
 * database is held REFUSED (SQLSTATE 08T01) ends the connecting at once:
 * its refusal given whole, as the server told it, and the next server
 * never tried [PROTOCOL A refusal not to be retried].
 */
static void a_refusal_not_to_be_retried_tries_no_next_server(trl_test *test) {
    fake held;
    fake ready;
    memset(&held, 0, sizeof held);
    memset(&ready, 0, sizeof ready);
    TRL_CHECK(test, fake_start(&held, FAKE_HELD, 1, NULL) && fake_start(&ready, FAKE_READY, 1, NULL));
    char uri[PATH_BYTES * 2U];
    trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u,127.0.0.1:%u/?tls_mode=disable", (unsigned int)held.port,
               (unsigned int)ready.port);
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_FAILED && trl_conn_is_lost(conn));
    const trl_failure *failure = trl_conn_failure(conn);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(failure), "08T01") == 0 && trl_failure_sqlcode(failure) == -919 &&
                        strcmp(trl_failure_message(failure), "the database is closed for maintenance") == 0);
    trl_conn_free(conn);
    TRL_CHECK(test, held.first[0] == TRL_KIND_HELLO);
    fake_stop(&held);
    /* The ready fake, never reached, is let go by a connection of the test's own. */
    trl_target *target = NULL;
    (void)trl_target_tcp("127.0.0.1", ready.port, &target);
    trl_conn *last = NULL;
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    (void)trl_connect(target, "ann", trust, NULL, &last);
    trl_conn_free(last);
    trl_mechanism_free(trust);
    trl_target_free(target);
    fake_stop(&ready);
}

/**
 * Verifies: [PROTOCOL The end of a connection] a server of TLS alone
 * refuses a client in the clear before reading its Hello, with one Error,
 * and closes as every server does: the client reads the Error before the
 * end of the stream and reports it (08004), not the end (08006); with
 * `prefer`, the handshake refused, the client in the clear is refused so
 * too [CLIENT TLS by mode].
 */
static void a_server_of_tls_alone_refuses_a_client_in_the_clear(trl_test *test) {
    static const char *const modes[] = {"disable", "prefer"};
    for (size_t i = 0U; i < sizeof modes / sizeof modes[0]; ++i) {
        fake f;
        memset(&f, 0, sizeof f);
        TRL_CHECK(test, fake_start(&f, FAKE_TLS_ALONE, i == 0U ? 1 : 2, NULL));
        char uri[PATH_BYTES * 2U];
        trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u/?tls_mode=%s", (unsigned int)f.port, modes[i]);
        trl_conn *conn = NULL;
        TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_FAILED && trl_conn_is_lost(conn));
        const trl_failure *failure = trl_conn_failure(conn);
        TRL_CHECK(test,
                  strcmp(trl_failure_sqlstate(failure), "08004") == 0 &&
                      strcmp(trl_failure_message(failure), "this server takes TCP connections over TLS only") == 0);
        trl_conn_free(conn);
        fake_stop(&f);
    }
}

/**
 * Verifies: [PROTOCOL The end of a connection] an Error that fails the
 * connection, with requests pipelined behind it: the first request fails
 * with the server's Error, read before the end of the stream, and each
 * request after it as lost by that Error, never as the end of the stream
 * (08006 of the driver's own); Terminate's wait for the close, read to the
 * end, succeeds [PROTOCOL Requests] [CLIENT Pipelines].
 */
static void a_fatal_error_ends_the_requests_behind_it(trl_test *test) {
    fake f;
    memset(&f, 0, sizeof f);
    TRL_CHECK(test, fake_start(&f, FAKE_FAILING, 2, NULL));
    char uri[PATH_BYTES * 2U];
    trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u/?tls_mode=disable", (unsigned int)f.port);
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_OK);
    trl_pipeline *pipeline = NULL;
    TRL_CHECK(test, trl_pipeline_new(conn, &pipeline) == TRL_OK && trl_pipeline_query(pipeline, "VALUES 1") == TRL_OK &&
                        trl_pipeline_query(pipeline, "VALUES 2") == TRL_OK &&
                        trl_pipeline_query(pipeline, "VALUES 3") == TRL_OK);
    TRL_CHECK(test, trl_pipeline_run(pipeline) == TRL_FAILED && trl_pipeline_count(pipeline) == 3U);
    for (size_t i = 0U; i < trl_pipeline_count(pipeline); ++i) {
        const trl_failure *failure = trl_pipeline_failure(pipeline, i);
        TRL_CHECK(test, trl_pipeline_outcome(pipeline, i) == TRL_PIPED_FAILED && failure != NULL &&
                            strcmp(trl_failure_message(failure), "the server is stopping") == 0);
    }
    TRL_CHECK(test, trl_conn_is_lost(conn) &&
                        strcmp(trl_failure_message(trl_conn_failure(conn)), "the server is stopping") == 0);
    trl_pipeline_free(pipeline);
    trl_conn_free(conn);
    conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_OK && trl_conn_terminate(conn) == TRL_OK);
    trl_conn_free(conn);
    fake_stop(&f);
}

/* Connects by trust to the fake at `port`, of the connect timeout `seconds`; the milliseconds it took into `took`. */
static trl_conn *timed_connect(uint16_t port, unsigned int seconds, uint64_t *took) {
    char uri[PATH_BYTES * 2U];
    trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u/?tls_mode=disable&connect_timeout=%u", (unsigned int)port,
               seconds);
    uint64_t before = trl_now_ms();
    trl_conn *conn = NULL;
    (void)trl_connect_uri(uri, &conn);
    *took = trl_now_ms() - before;
    return conn;
}

/**
 * Verifies: [CLIENT Several servers] a round of the hosts that kept none,
 * one refusing as its database is opened again (SQLSTATE 08T02), is made
 * again after a wait, the waits doubling, until the server takes the
 * login; with no connect timeout, none is made again, the refusal given;
 * past the connect timeout, the rounds end within it, the refusal given
 * [PROTOCOL Errors and notices].
 */
static void a_reopening_server_is_tried_again(trl_test *test) {
    fake f;
    memset(&f, 0, sizeof f);
    TRL_CHECK(test, fake_start(&f, FAKE_REOPENING, 4, NULL));
    uint64_t took = 0U;
    trl_conn *conn = timed_connect(f.port, 30U, &took);
    TRL_CHECK(test, !trl_conn_is_lost(conn) && trl_conn_ping(conn) == TRL_OK && took < 5000U);
    trl_conn_free(conn);
    fake_stop(&f);
    memset(&f, 0, sizeof f);
    TRL_CHECK(test, fake_start(&f, FAKE_REOPENING, 2, NULL));
    conn = timed_connect(f.port, 0U, &took);
    TRL_CHECK(test, trl_conn_is_lost(conn) && strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08T02") == 0);
    trl_conn_free(conn);
    conn = timed_connect(f.port, 1U, &took);
    TRL_CHECK(test, conn != NULL && !trl_conn_is_lost(conn));
    trl_conn_free(conn);
    fake_stop(&f);
    memset(&f, 0, sizeof f);
    TRL_CHECK(test, fake_start(&f, FAKE_REOPENING, 1000, NULL));
    conn = timed_connect(f.port, 1U, &took);
    TRL_CHECK(test, trl_conn_is_lost(conn) && strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08T02") == 0 &&
                        took <= 1500U);
    trl_conn_free(conn);
    fake_stop(&f);
}

/**
 * Verifies: [CLIENT TLS by mode] settings naming a Unix socket alone
 * connect with no authority trusted, as a socket uses no TLS whatever the
 * mode, the default verify-full among them [CLIENT Where settings come from].
 */
static void a_socket_alone_needs_no_authority(trl_test *test) {
    /* An absolute path, as settings name a socket by, and a short one, as a socket's path must be. */
    char path[PATH_BYTES];
    trl_format(path, sizeof path, "/tmp/trl-alone-%ld.sock", (long)time(NULL));
    fake f;
    memset(&f, 0, sizeof f);
    TRL_CHECK(test, fake_start(&f, FAKE_READY, 1, path));
    trl_options *options = NULL;
    (void)trl_options_new(&options);
    (void)trl_options_set(options, TRL_SETTING_USER, "ann");
    (void)trl_options_set(options, TRL_SETTING_HOST, path);
    trl_settings *settings = NULL;
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_settings_resolve(options, &settings) == TRL_OK &&
                        trl_settings_tls_mode(settings) == TRL_TLS_VERIFY_FULL &&
                        trl_settings_connect(settings, &conn) == TRL_OK && trl_conn_ping(conn) == TRL_OK);
    trl_conn_free(conn);
    trl_settings_free(settings);
    trl_options_free(options);
    fake_stop(&f);
}

/* Whether a pool of the settings of the fakes at `first` and `second`,
   the first answering its first Query with a failure, makes its next
   connection after it without failing; each connection lives a
   millisecond, so none is reset or kept. */
static bool pool_goes_on(fake *first, fake *second) {
    char ports[PATH_BYTES];
    trl_format(ports, sizeof ports, "%u,%u", (unsigned int)first->port, (unsigned int)second->port);
    trl_options *options = NULL;
    (void)trl_options_new(&options);
    (void)trl_options_set(options, TRL_SETTING_USER, "ann");
    (void)trl_options_set(options, TRL_SETTING_HOST, "127.0.0.1,127.0.0.1");
    (void)trl_options_set(options, TRL_SETTING_PORT, ports);
    (void)trl_options_set(options, TRL_SETTING_TLS_MODE, "disable");
    trl_settings *settings = NULL;
    trl_pool *pool = NULL;
    trl_pool_config config = trl_pool_config_default();
    config.check = false;
    config.max_lifetime_ms = 1U;
    bool passed =
        trl_settings_resolve(options, &settings) == TRL_OK && trl_pool_of_settings(settings, &config, &pool) == TRL_OK;
    trl_conn *conn = NULL;
    trl_result *result = NULL;
    passed = passed && trl_pool_get(pool, &conn) == TRL_OK && trl_query(conn, "VALUES 1", &result) == TRL_FAILED;
    trl_sleep_ms(2U);
    trl_pool_release(pool, conn);
    conn = NULL;
    passed = passed && trl_pool_get(pool, &conn) == TRL_OK && trl_conn_ping(conn) == TRL_OK;
    trl_pool_release(pool, conn);
    trl_pool_free(pool);
    trl_settings_free(settings);
    trl_options_free(options);
    return passed;
}

/**
 * Verifies: [CLIENT Several servers] a server that answers TBS01, its
 * store's directory taken, or TBR04, a member removed from its group, is
 * as gone: its connection lost, and a pool's next connection made to the
 * next host, that server sent nothing more [PROTOCOL Errors and notices].
 */
static void a_server_gone_is_passed_for_the_next(trl_test *test) {
    static const fake_mode modes[] = {FAKE_FENCED, FAKE_REMOVED};
    for (size_t i = 0U; i < sizeof modes / sizeof modes[0]; ++i) {
        fake gone;
        fake kept;
        memset(&gone, 0, sizeof gone);
        memset(&kept, 0, sizeof kept);
        TRL_CHECK(test, fake_start(&gone, modes[i], 2, NULL) && fake_start(&kept, FAKE_READY, 1, NULL));
        TRL_CHECK(test, pool_goes_on(&gone, &kept));
        fake_stop(&gone);
        fake_stop(&kept);
        TRL_CHECK(test, gone.first[0] == TRL_KIND_HELLO && gone.first[1] == 0U && kept.first[0] == TRL_KIND_HELLO);
    }
}

/**
 * Verifies: [CLIENT Several servers] a server gone is known by its
 * SQLSTATE alone: a backup's refusal of a change, 25000 of SQLCODE -917
 * as TBS01 and TBR04 are, keeps the connection, and a pool's next
 * connection is made to that server again [PROTOCOL Errors and notices].
 */
static void a_backups_refusal_keeps_its_host(trl_test *test) {
    fake backup;
    fake other;
    memset(&backup, 0, sizeof backup);
    memset(&other, 0, sizeof other);
    TRL_CHECK(test, fake_start(&backup, FAKE_BACKUP, 2, NULL) && fake_start(&other, FAKE_READY, 1, NULL));
    TRL_CHECK(test, pool_goes_on(&backup, &other));
    fake_stop(&backup);
    fake_stop(&other);
    TRL_CHECK(test, backup.first[1] == TRL_KIND_HELLO && other.first[0] == 0U);
}

/**
 * Verifies: [CLIENT Several servers] a login refused with SQLSTATE 53100,
 * its database waiting for room under STORAGE.MAX_BYTES, passes to the
 * next host; with no other, it is given as the server told it, the
 * server's own resources and not the driver's memory, and no round is
 * made again for it within the connect timeout [PROTOCOL Opening a connection].
 */
static void a_login_waiting_for_room_tries_the_next_and_no_round_again(trl_test *test) {
    fake full;
    fake ready;
    memset(&full, 0, sizeof full);
    memset(&ready, 0, sizeof ready);
    TRL_CHECK(test, fake_start(&full, FAKE_FULL, 3, NULL) && fake_start(&ready, FAKE_READY, 1, NULL));
    char uri[PATH_BYTES * 2U];
    trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u,127.0.0.1:%u/?tls_mode=disable", (unsigned int)full.port,
               (unsigned int)ready.port);
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_OK && trl_conn_ping(conn) == TRL_OK);
    TRL_CHECK(test, full.first[0] == TRL_KIND_HELLO && ready.first[0] == TRL_KIND_HELLO);
    trl_conn_free(conn);
    trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u/?tls_mode=disable&connect_timeout=5",
               (unsigned int)full.port);
    conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_FAILED && trl_conn_is_lost(conn));
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "53100") == 0 &&
                        trl_failure_sqlcode(trl_conn_failure(conn)) == -918);
    trl_conn_free(conn);
    fake_stop(&full);
    fake_stop(&ready);
    TRL_CHECK(test, full.first[1] == TRL_KIND_HELLO && full.first[2] == 0U);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(tcp_connects_and_cancels),
        TRL_TEST_CASE(a_silent_server_runs_the_timeouts_out),
        TRL_TEST_CASE(the_system_says_why_it_cannot_connect),
        TRL_TEST_CASE(a_unix_socket_takes_a_secret_tcp_does_not),
        TRL_TEST_CASE(a_cancel_gives_up_in_time),
        TRL_TEST_CASE(a_login_refused_for_now_tries_the_next_server),
        TRL_TEST_CASE(a_refusal_not_to_be_retried_tries_no_next_server),
        TRL_TEST_CASE(a_server_of_tls_alone_refuses_a_client_in_the_clear),
        TRL_TEST_CASE(a_fatal_error_ends_the_requests_behind_it),
        TRL_TEST_CASE(a_reopening_server_is_tried_again),
        TRL_TEST_CASE(a_socket_alone_needs_no_authority),
        TRL_TEST_CASE(a_server_gone_is_passed_for_the_next),
        TRL_TEST_CASE(a_backups_refusal_keeps_its_host),
        TRL_TEST_CASE(a_login_waiting_for_room_tries_the_next_and_no_round_again),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
