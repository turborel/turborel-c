/**
 * @file closed_test.c
 * @brief A connection whose server closes it before Ready, as one shutting
 * down does, fails at once whatever the connect timeout, over fakes of
 * the test's own on real sockets [CLIENT Timeouts].
 */
#include "fake.h"
#include "format.h"
#include "harness.h"
#include "sync.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Room for a URI. */
#define URI_BYTES 256U
/* The longest a refused connect may take past the peer's close, in milliseconds. */
#define AT_ONCE_MS 1000U

/* How long a connect by the URI of TLS mode `mode` to the fake at `port`
   took, its connect timeout 30 s; whether it failed. */
static bool failed_at_once(uint16_t port, const char *mode, uint64_t held) {
    char uri[URI_BYTES];
    trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u/?tls_mode=%s&connect_timeout=30", (unsigned int)port,
               mode);
    uint64_t before = trl_now_ms();
    trl_conn *conn = NULL;
    trl_status status = trl_connect_uri(uri, &conn);
    uint64_t took = trl_now_ms() - before;
    if (took >= held + AT_ONCE_MS) {
        (void)fprintf(stderr, "%s: %llu ms, %s %s\n", mode, (unsigned long long)took,
                      trl_failure_sqlstate(trl_conn_failure(conn)), trl_failure_message(trl_conn_failure(conn)));
    }
    trl_conn_free(conn);
    return status == TRL_FAILED && took < held + AT_ONCE_MS;
}

/**
 * Verifies: [CLIENT Timeouts] a server that takes the connection and
 * closes it with no reply, at once or after holding it, as one shutting
 * down or a proxy before it does, or resets it, fails the connect as it
 * closes, in the clear, where TLS is preferred, its plain connection after
 * held as long, and where it is required, never waiting out the connect
 * timeout of 30 s [CLIENT Connecting].
 */
static void a_server_closing_fails_the_connect_at_once(trl_test *test) {
    static const char *const modes[] = {"disable", "prefer", "require"};
    static const fake_mode closing[] = {FAKE_CLOSE, FAKE_HOLDING_THEN_CLOSE, FAKE_RESET};
    for (size_t c = 0U; c < sizeof closing / sizeof closing[0]; ++c) {
        uint64_t held = closing[c] == FAKE_HOLDING_THEN_CLOSE ? FAKE_HOLD_MS : 0U;
        for (size_t i = 0U; i < sizeof modes / sizeof modes[0]; ++i) {
            /* Where TLS is preferred, the server held twice: TLS, then the plain connection after. */
            uint64_t waited = strcmp(modes[i], "prefer") == 0 ? 2U * held : held;
            fake f;
            memset(&f, 0, sizeof f);
            TRL_CHECK(test, fake_start(&f, closing[c], 2, NULL));
            TRL_CHECK(test, failed_at_once(f.port, modes[i], waited));
            fake_stop(&f);
        }
    }
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_server_closing_fails_the_connect_at_once),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
