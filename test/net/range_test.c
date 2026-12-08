/**
 * @file range_test.c
 * @brief The range of a cluster a connection of settings names, and the
 * refusals of a cluster's nodes, over fakes of the test's own on real
 * sockets: 08T03 followed to the node it names, 08T05 passed for the next
 * host as any refusal (Turborel's RULES.md D3610, D3619).
 */
#include "codec/kinds.h"
#include "fake.h"
#include "format.h"
#include "harness.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Room for a list of ports. */
#define TEXT_BYTES 128U
/* A range's attribute and capability as the Hello writes the name, a
   count of 5 then its bytes. */
static const char range_name[] = "\x05\x00\x00\x00range";
/* The attribute's value 3, a count of 1 then its byte. */
static const char three[] = "\x01\x00\x00\x00"
                            "3";

/* A connection by the settings of `ports`, on 127.0.0.1, naming `range`
   if not null, within a connect timeout of 5 seconds; its status. */
static trl_status connected(const char *ports, const char *range, trl_conn **out) {
    trl_options *options = NULL;
    (void)trl_options_new(&options);
    (void)trl_options_set(options, TRL_SETTING_USER, "ann");
    char hosts[TEXT_BYTES] = "127.0.0.1";
    for (const char *at = strchr(ports, ','); at != NULL; at = strchr(at + 1, ',')) {
        size_t length = strlen(hosts);
        trl_format(hosts + length, sizeof hosts - length, ",127.0.0.1");
    }
    (void)trl_options_set(options, TRL_SETTING_HOST, hosts);
    (void)trl_options_set(options, TRL_SETTING_PORT, ports);
    (void)trl_options_set(options, TRL_SETTING_TLS_MODE, "disable");
    (void)trl_options_set(options, TRL_SETTING_CONNECT_TIMEOUT, "5");
    if (range != NULL) {
        (void)trl_options_set(options, TRL_SETTING_RANGE, range);
    }
    trl_settings *settings = NULL;
    *out = NULL;
    trl_status status = trl_settings_resolve(options, &settings);
    status = status == TRL_OK ? trl_settings_connect(settings, out) : status;
    trl_settings_free(settings);
    trl_options_free(options);
    return status;
}

/* How many times `what`, of `length` bytes, is in the fake's Hello, and
   where the last ends. */
static size_t found(const fake *f, const char *what, size_t length, size_t *end) {
    size_t count = 0U;
    for (size_t i = 0U; i + length <= f->hello_length; ++i) {
        if (memcmp(f->hello + i, what, length) == 0) {
            ++count;
            *end = i + length;
        }
    }
    return count;
}

/**
 * Verifies: [PROTOCOL Capabilities] every Hello asks for `range`, a range
 * named or not; settings naming a range send it as Hello's attribute
 * `range`, its decimal value [CLIENT Several servers].
 */
static void every_hello_asks_range(trl_test *test) {
    for (int named = 0; named <= 1; ++named) {
        fake f;
        memset(&f, 0, sizeof f);
        TRL_CHECK(test, fake_start(&f, FAKE_READY, 1, NULL));
        char port[TEXT_BYTES];
        trl_format(port, sizeof port, "%u", (unsigned int)f.port);
        trl_conn *conn = NULL;
        TRL_CHECK(test, connected(port, named != 0 ? " +3 " : NULL, &conn) == TRL_OK);
        trl_conn_free(conn);
        fake_stop(&f);
        size_t end = 0U;
        size_t times = found(&f, range_name, sizeof range_name - 1U, &end);
        TRL_CHECK(test, times == (named != 0 ? 2U : 1U));
        TRL_CHECK(test, named == 0 || memcmp(f.hello + end, three, sizeof three - 1U) == 0);
    }
}

/**
 * Verifies: [CLIENT Several servers] a refusal of 08T03 whose detail is a
 * host and port is followed at once to that node, which is kept; one
 * with no detail, no port or an empty host is a refusal as any other,
 * given as the server told it; an IPv6 address in brackets is followed
 * by its address, whose failure to connect is then the connection's
 * (Turborel's RULES.md D3610).
 */
static void a_refusal_sent_on_is_followed(trl_test *test) {
    fake ready;
    fake sending;
    memset(&ready, 0, sizeof ready);
    memset(&sending, 0, sizeof sending);
    TRL_CHECK(test, fake_start(&ready, FAKE_READY, 1, NULL));
    char writer[TEXT_BYTES];
    trl_format(writer, sizeof writer, "127.0.0.1:%u", (unsigned int)ready.port);
    TRL_CHECK(test, fake_start_sending(&sending, 1, writer));
    char port[TEXT_BYTES];
    trl_format(port, sizeof port, "%u", (unsigned int)sending.port);
    trl_conn *conn = NULL;
    TRL_CHECK(test, connected(port, "1", &conn) == TRL_OK && trl_conn_ping(conn) == TRL_OK);
    trl_conn_free(conn);
    fake_stop(&sending);
    fake_stop(&ready);
    TRL_CHECK(test, sending.first[0] == TRL_KIND_HELLO && ready.first[0] == TRL_KIND_HELLO);
    static const char *const unfollowed[] = {"", "127.0.0.1", ":7422"};
    for (size_t i = 0U; i < sizeof unfollowed / sizeof unfollowed[0]; ++i) {
        TRL_CHECK(test, fake_start_sending(&sending, 1, unfollowed[i]));
        trl_format(port, sizeof port, "%u", (unsigned int)sending.port);
        TRL_CHECK(test, connected(port, "1", &conn) == TRL_FAILED &&
                            strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08T03") == 0);
        trl_conn_free(conn);
        fake_stop(&sending);
    }
    TRL_CHECK(test, fake_start_sending(&sending, 1, "[::1]:1"));
    trl_format(port, sizeof port, "%u", (unsigned int)sending.port);
    TRL_CHECK(test, connected(port, "1", &conn) == TRL_FAILED &&
                        strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08T03") != 0);
    trl_conn_free(conn);
    fake_stop(&sending);
}

/**
 * Verifies: [CLIENT Several servers] a refusal of 08T03 is followed as
 * far as three times in a row; the fourth is a refusal as any other, the
 * connection given it and no fifth node tried.
 */
static void a_fourth_refusal_sent_on_is_not_followed(trl_test *test) {
    fake sending;
    memset(&sending, 0, sizeof sending);
    TRL_CHECK(test, fake_start_sending(&sending, 5, NULL));
    char port[TEXT_BYTES];
    trl_format(port, sizeof port, "%u", (unsigned int)sending.port);
    trl_conn *conn = NULL;
    TRL_CHECK(test, connected(port, "1", &conn) == TRL_FAILED &&
                        strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08T03") == 0);
    trl_conn_free(conn);
    fake_stop(&sending);
    TRL_CHECK(test, sending.first[3] == TRL_KIND_HELLO && sending.first[4] == 0U);
}

/**
 * Verifies: [CLIENT Several servers] a refusal of 08T05, a node of
 * several ranges with no default range and a connection naming none, is a
 * refusal as any other: the next host tried, made again in a later round
 * as another host's 08T02 makes the rounds again, and, of the last host,
 * given as the server told it, its message naming the ranges
 * (Turborel's RULES.md D3619).
 */
static void a_range_not_named_is_passed_for_the_next(trl_test *test) {
    fake unnamed;
    fake reopening;
    memset(&unnamed, 0, sizeof unnamed);
    memset(&reopening, 0, sizeof reopening);
    TRL_CHECK(test, fake_start(&unnamed, FAKE_UNNAMED, 4, NULL) && fake_start(&reopening, FAKE_REOPENING, 3, NULL));
    char ports[TEXT_BYTES];
    trl_format(ports, sizeof ports, "%u,%u", (unsigned int)unnamed.port, (unsigned int)reopening.port);
    trl_conn *conn = NULL;
    TRL_CHECK(test, connected(ports, NULL, &conn) == TRL_OK && trl_conn_ping(conn) == TRL_OK);
    trl_conn_free(conn);
    trl_format(ports, sizeof ports, "%u", (unsigned int)unnamed.port);
    TRL_CHECK(test, connected(ports, NULL, &conn) == TRL_FAILED &&
                        strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08T05") == 0 &&
                        strcmp(trl_failure_message(trl_conn_failure(conn)),
                               "the node serves the ranges 1 and 2: name one, or a database") == 0);
    trl_conn_free(conn);
    fake_stop(&unnamed);
    fake_stop(&reopening);
    TRL_CHECK(test, unnamed.first[2] == TRL_KIND_HELLO && unnamed.first[3] == TRL_KIND_HELLO);
    TRL_CHECK(test, reopening.first[2] == TRL_KIND_HELLO);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(every_hello_asks_range),
        TRL_TEST_CASE(a_refusal_sent_on_is_followed),
        TRL_TEST_CASE(a_fourth_refusal_sent_on_is_not_followed),
        TRL_TEST_CASE(a_range_not_named_is_passed_for_the_next),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
