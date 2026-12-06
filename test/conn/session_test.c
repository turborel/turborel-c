/**
 * @file session_test.c
 * @brief A connection's session, against a server of the test's own:
 * Ping [PROTOCOL Ping 'G'], Terminate [PROTOCOL Terminate 'X'], what is
 * asked for [CLIENT What a connection asks for], Statuses kept
 * [CLIENT What the server tells], compressed frames
 * [PROTOCOL Compressed frames], and the longest reply taken
 * [CLIENT Timeouts].
 */
#include "codec/buffer.h"
#include "codec/compress.h"
#include "codec/error.h"
#include "codec/kinds.h"
#include "conn/conn.h" // NOLINT(misc-include-cleaner): the connection's fields, set as a server would
#include "harness.h"
#include "script.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define HEADER_BYTES 5U
#define U32_BYTES 4U
#define LONG_STATUS 2048U

/* What a test's server does after Ready. */
typedef enum after {
    AFTER_PONG = 0,
    AFTER_STATUS_PONG,
    AFTER_ERROR_08,
    AFTER_ERROR_42,
    AFTER_COMPRESSED_PONG,
    AFTER_LONG_PONG,
    AFTER_ROWS,
    AFTER_TERMINATE_ERROR,
    AFTER_TERMINATE_NOTICE_ERROR,
    AFTER_TERMINATE_NOTICE,
    AFTER_TERMINATE_COMPRESSED_ERROR,
    AFTER_TERMINATE_BROKEN_OFF,
} after;

/* The capabilities a test's server grants. */
typedef struct serving {
    after after;
    bool compression;
    /* How long a stream that bounds itself was bounded to as Hello came. */
    uint32_t bound_at_hello;
} serving;

/* Writes a long Status compressed, a z frame holding it, then a Pong. */
static void compressed_pong(script *s) {
    trl_buffer frame;
    trl_buffer_init(&frame);
    size_t start = trl_frame_start(&frame, TRL_KIND_STATUS);
    for (size_t i = 0U; i < 2U; ++i) {
        trl_put_u32(&frame, LONG_STATUS / 2U);
        for (size_t j = 0U; j < LONG_STATUS / 2U; ++j) {
            trl_put_u8(&frame, 'x');
        }
    }
    trl_frame_finish(&frame, start);
    trl_codec_error error = {0, "", ""};
    trl_slice frames = {frame.data, frame.length};
    (void)trl_compress_frames(&s->to_client, frames, 0U, &error);
    trl_buffer_free(&frame);
    script_bare(s, TRL_KIND_PONG);
}

/* Writes a failing commit's long Error compressed, as a server may send it. */
static void compressed_error(script *s) {
    char message[LONG_STATUS];
    memset(message, 'x', sizeof message - 1U);
    message[sizeof message - 1U] = '\0';
    size_t before = s->to_client.length;
    script_error(s, -320, "40002", message, NULL);
    trl_buffer frame;
    trl_buffer_init(&frame);
    trl_put_raw(&frame, s->to_client.data + before, s->to_client.length - before);
    s->to_client.length = before;
    trl_codec_error error = {0, "", ""};
    trl_slice frames = {frame.data, frame.length};
    (void)trl_compress_frames(&s->to_client, frames, 0U, &error);
    trl_buffer_free(&frame);
}

/* Answers Terminate as the test asks, before the server closes. */
static void after_terminate(script *s, const serving *plan) {
    if (plan->after == AFTER_TERMINATE_NOTICE_ERROR || plan->after == AFTER_TERMINATE_NOTICE) {
        script_notice(s, "01000", "a warning");
    }
    if (plan->after == AFTER_TERMINATE_NOTICE_ERROR) {
        script_status(s, "READ_ONLY", "NO");
    }
    if (plan->after == AFTER_TERMINATE_ERROR || plan->after == AFTER_TERMINATE_NOTICE_ERROR) {
        script_error(s, -320, "40002", "a deferred constraint is not satisfied", NULL);
    }
    if (plan->after == AFTER_TERMINATE_COMPRESSED_ERROR) {
        compressed_error(s);
    }
    if (plan->after == AFTER_TERMINATE_BROKEN_OFF) {
        static const uint8_t broken[] = {TRL_KIND_NOTICE, 40U, 0U, 0U, 0U, 5U, 0U};
        trl_put_raw(&s->to_client, broken, sizeof broken);
    }
}

/* Answers each request after Ready as the test asks. */
static void after_ready(script *s, const serving *plan, uint8_t kind) {
    static const uint8_t long_header[] = {TRL_KIND_PONG, 100U, 0U, 0U, 0U};
    if (kind == TRL_KIND_TERMINATE) {
        after_terminate(s, plan);
        return;
    }
    switch (plan->after) {
    case AFTER_STATUS_PONG:
        script_status(s, "SESSION.TIME_ZONE", "+02:00");
        script_bare(s, TRL_KIND_PONG);
        break;
    case AFTER_ERROR_08:
        script_error(s, -919, "08006", "the server is stopping", NULL);
        break;
    case AFTER_ERROR_42:
        script_error(s, -900, "0A000", "not now", NULL);
        break;
    case AFTER_COMPRESSED_PONG:
        compressed_pong(s);
        break;
    case AFTER_LONG_PONG:
        trl_put_raw(&s->to_client, long_header, sizeof long_header);
        break;
    case AFTER_ROWS:
        script_bare(s, TRL_KIND_SUSPENDED);
        break;
    case AFTER_PONG:
    case AFTER_TERMINATE_ERROR:
    case AFTER_TERMINATE_NOTICE_ERROR:
    case AFTER_TERMINATE_NOTICE:
    case AFTER_TERMINATE_COMPRESSED_ERROR:
    case AFTER_TERMINATE_BROKEN_OFF:
    default:
        script_bare(s, TRL_KIND_PONG);
        break;
    }
}

/* A server granting `ping` and `status`, and `compression` if asked. */
static void respond(script *s, uint8_t kind, trl_slice body) {
    (void)body;
    serving *plan = s->data;
    static const char *const granted[] = {TRL_CAPABILITY_STATUS, TRL_CAPABILITY_PING, TRL_CAPABILITY_COMPRESSION};
    if (kind == TRL_KIND_HELLO) {
        plan->bound_at_hello = s->bound_ms;
        script_status(s, "SESSION.TIME_ZONE", "+00:00");
        script_ready(s, "ANN", granted, plan->compression ? 3U : 2U);
        return;
    }
    after_ready(s, plan, kind);
}

/* Connects to a server answering as `plan` says, by trust. */
static trl_conn *connected(script *s, serving *plan, const trl_conn_options *options) {
    script_init(s, respond, plan);
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    trl_conn *conn = NULL;
    (void)script_connect(s, trust, options, &conn);
    trl_mechanism_free(trust);
    return conn;
}

/**
 * Verifies: [PROTOCOL Ping 'G'] Ping is answered by Pong, a Status before
 * it kept at once [CLIENT What the server tells]; an Error of class 08
 * loses the connection, another does not, and a reply out of turn loses it.
 */
static void ping_is_answered_by_pong(trl_test *test) {
    serving plan = {AFTER_STATUS_PONG, false, 0U};
    script s;
    trl_conn *conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_OK);
    TRL_CHECK(test, s.kinds[1] == TRL_KIND_PING && strcmp(trl_conn_setting(conn, "SESSION.TIME_ZONE"), "+02:00") == 0);
    TRL_CHECK(test, trl_conn_setting_count(conn) == 1U);
    plan.after = AFTER_ERROR_42;
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_FAILED && !trl_conn_is_lost(conn));
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "0A000") == 0);
    plan.after = AFTER_ERROR_08;
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_FAILED && trl_conn_is_lost(conn));
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_FAILED);
    TRL_CHECK(test, strcmp(trl_failure_message(trl_conn_failure(conn)), "the server is stopping") == 0);
    trl_conn_free(conn);
    script_free(&s);
    plan.after = AFTER_ROWS;
    conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_FAILED && trl_conn_is_lost(conn));
    TRL_CHECK(test, strcmp(trl_failure_message(trl_conn_failure(conn)), "the server sent no Pong") == 0);
    trl_conn_free(conn);
    script_free(&s);
}

/**
 * Verifies: [CLIENT What a connection asks for] a method needing a
 * capability not granted fails before it sends anything, the connection
 * kept, so no request or tail field of a capability not granted is sent
 * [PROTOCOL Capabilities].
 */
static void a_capability_not_granted_sends_nothing(trl_test *test) {
    serving plan = {AFTER_PONG, false, 0U};
    script s;
    script_init(&s, NULL, &plan);
    script_ready(&s, "ANN", NULL, 0U);
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    trl_conn *conn = NULL;
    TRL_CHECK(test, script_connect(&s, trust, NULL, &conn) == TRL_OK);
    size_t written = s.from_client.length;
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_FAILED && s.from_client.length == written);
    TRL_CHECK(test, strcmp(trl_failure_message(trl_conn_failure(conn)), "the server did not grant ping") == 0);
    TRL_CHECK(test, !trl_conn_is_lost(conn));
    trl_conn_free(conn);
    trl_mechanism_free(trust);
    script_free(&s);
}

/* The capabilities field of the Hello the client wrote: their count. */
static uint32_t asked_count(const script *s) {
    const uint8_t *at = s->from_client.data + HEADER_BYTES + U32_BYTES;
    for (int field = 0; field < 3; ++field) {
        at += U32_BYTES + ((uint32_t)at[0] | ((uint32_t)at[1] << 8U));
    }
    return (uint32_t)at[0] | ((uint32_t)at[1] << 8U);
}

/**
 * Verifies: [CLIENT What a connection asks for] an offer of the program's
 * own: none, compression added, a connection attribute carried in
 * Hello's tail, tag 1 [PROTOCOL Hello 'H'].
 */
static void an_offer_of_the_programs_own(trl_test *test) {
    trl_conn_options *options = NULL;
    TRL_CHECK(test, trl_conn_options_new(&options) == TRL_OK);
    serving plan = {AFTER_PONG, false, 0U};
    script s;
    trl_conn *conn = connected(&s, &plan, options);
    TRL_CHECK(test, asked_count(&s) == 25U);
    trl_conn_free(conn);
    script_free(&s);
    TRL_CHECK(test, trl_conn_options_ask_none(options) == TRL_OK);
    conn = connected(&s, &plan, options);
    TRL_CHECK(test, asked_count(&s) == 0U && s.from_client.data[s.from_client.length - 1U] == 0U);
    trl_conn_free(conn);
    script_free(&s);
    TRL_CHECK(test, trl_conn_options_ask(options, TRL_CAPABILITY_COMPRESSION) == TRL_OK);
    TRL_CHECK(test, trl_conn_options_ask(options, TRL_CAPABILITY_COMPRESSION) == TRL_OK);
    TRL_CHECK(test, trl_conn_options_attribute(options, "application", "payroll") == TRL_OK);
    conn = connected(&s, &plan, options);
    TRL_CHECK(test, asked_count(&s) == (trl_compression_built() ? 1U : 0U));
    static const char tail[] = "application\x07\x00\x00\x00payroll";
    TRL_CHECK(test,
              memcmp(s.from_client.data + s.from_client.length - (sizeof tail - 1U), tail, sizeof tail - 1U) == 0);
    trl_conn_free(conn);
    script_free(&s);
    TRL_CHECK(test, trl_conn_options_attribute(options, "", "x") == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_conn_options_ask(options, "") == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_conn_options_compress_from(options, 1U) == TRL_OK);
    TRL_CHECK(test, trl_conn_options_timeouts(options, 1U, 2U) == TRL_OK);
    TRL_CHECK(test, trl_conn_options_new(NULL) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_conn_options_ask_none(NULL) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_conn_options_compress_from(NULL, 1U) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_conn_options_timeouts(NULL, 1U, 1U) == TRL_INVALID_ARGUMENT);
    trl_conn_options_free(options);
    trl_conn_options_free(NULL);
}

/**
 * Verifies: [PROTOCOL Compressed frames] once `compression` is granted, a
 * z frame received is inflated and read; one received when it was not
 * granted fails the connection.
 */
static void compressed_frames_only_once_granted(trl_test *test) {
    if (!trl_compression_built()) {
        return;
    }
    serving plan = {AFTER_COMPRESSED_PONG, true, 0U};
    script s;
    trl_conn *conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_OK);
    TRL_CHECK(test, s.kinds[1] == TRL_KIND_PING);
    TRL_CHECK(test, trl_conn_setting_count(conn) == 2U);
    trl_conn_free(conn);
    script_free(&s);
    plan.compression = false;
    conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_FAILED && trl_conn_is_lost(conn));
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08006") == 0);
    trl_conn_free(conn);
    script_free(&s);
}

/**
 * Verifies: [CLIENT Timeouts] a reply longer than the bytes the program
 * takes loses the connection; a stream the program opened is bounded by
 * its maker, so its read timeout is not set.
 */
static void a_longer_reply_loses_the_connection(trl_test *test) {
    serving plan = {AFTER_LONG_PONG, false, 0U};
    script s;
    trl_conn *conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_set_max_body(conn, 0U) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_conn_set_max_body(conn, TRL_MAX_BODY_BYTES + 1U) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_conn_set_max_body(conn, 10U) == TRL_OK);
    TRL_CHECK(test, trl_conn_ping(conn) == TRL_FAILED && trl_conn_is_lost(conn));
    TRL_CHECK(test, strcmp(trl_failure_message(trl_conn_failure(conn)),
                           "a message of 100 bytes is longer than the 10 taken") == 0);
    TRL_CHECK(test, trl_conn_set_read_timeout(conn, 5U) == TRL_FAILED);
    TRL_CHECK(test, trl_conn_read_timeout(conn) == TRL_NO_LIMIT);
    trl_canceller *canceller = NULL;
    TRL_CHECK(test, trl_canceller_new(conn, &canceller) == TRL_FAILED && canceller == NULL);
    TRL_CHECK(test, trl_failure_sqlcode(trl_conn_failure(conn)) == -910);
    trl_conn_free(conn);
    script_free(&s);
}

/* A connection to a server answering as `plan` says, a transaction open. */
static trl_conn *in_a_transaction(script *s, serving *plan) {
    trl_conn *conn = connected(s, plan, NULL);
    conn->active = true;
    return conn;
}

/* Whether `s` was sent a Query after Ready, and nothing after it. */
static bool query_alone(const script *s) {
    return s->requests == 2U && s->kinds[1] == TRL_KIND_QUERY;
}

/**
 * Verifies: [CLIENT Connecting] a close with a transaction open sends
 * ROLLBACK, and Terminate only once it succeeds; a ROLLBACK the server
 * refuses fails the close, the connection dropped with no Terminate, so
 * SESSION.COMMIT_AT_END commits nothing; one that fails as the connection
 * breaks, an Error of class 08 or a reply out of turn, closes it as well
 * [PROTOCOL Terminate 'X'].
 */
static void a_close_rolls_back_before_terminate(trl_test *test) {
    serving plan = {AFTER_ERROR_42, false, 0U};
    script s;
    trl_conn *conn = in_a_transaction(&s, &plan);
    TRL_CHECK(test, trl_conn_close(conn) == TRL_FAILED && query_alone(&s) && trl_conn_is_lost(conn));
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "0A000") == 0);
    trl_conn_free(conn);
    script_free(&s);
    static const after broken[] = {AFTER_ERROR_08, AFTER_PONG};
    for (size_t i = 0U; i < sizeof broken / sizeof broken[0]; ++i) {
        plan.after = broken[i];
        conn = in_a_transaction(&s, &plan);
        TRL_CHECK(test, trl_conn_close(conn) == TRL_OK && query_alone(&s) && trl_conn_is_lost(conn));
        trl_conn_free(conn);
        script_free(&s);
    }
}

/**
 * Verifies: [PROTOCOL Terminate 'X'] Terminate ends the session; a
 * failing commit's Error, sent before the server closes, is its failure;
 * every call after fails, the connection lost.
 */
static void terminate_gives_a_failing_commit(trl_test *test) {
    serving plan = {AFTER_PONG, false, 0U};
    script s;
    trl_conn *conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_terminate(conn) == TRL_OK && s.kinds[1] == TRL_KIND_TERMINATE);
    TRL_CHECK(test, trl_conn_is_lost(conn) && trl_conn_ping(conn) == TRL_FAILED);
    TRL_CHECK(test, strcmp(trl_failure_message(trl_conn_failure(conn)), "the connection was terminated") == 0);
    TRL_CHECK(test, trl_conn_terminate(conn) == TRL_FAILED);
    trl_conn_free(conn);
    script_free(&s);
    plan.after = AFTER_TERMINATE_ERROR;
    conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_terminate(conn) == TRL_FAILED);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "40002") == 0);
    trl_conn_free(conn);
    script_free(&s);
}

/**
 * Verifies: [CLIENT Connecting] a Notice and a Status before the Error
 * that ends Terminate are read past, and the Error reported; a Notice
 * before the close ends it well, a frame broken off by it fails as the
 * connection's (08006); an Error sent compressed, once
 * `compression` is granted, inflated and reported [PROTOCOL Compressed frames].
 */
static void terminate_reads_past_a_notice_to_its_error(trl_test *test) {
    serving plan = {AFTER_TERMINATE_NOTICE_ERROR, false, 0U};
    script s;
    trl_conn *conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_terminate(conn) == TRL_FAILED);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "40002") == 0);
    trl_conn_free(conn);
    script_free(&s);
    plan.after = AFTER_TERMINATE_NOTICE;
    conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_terminate(conn) == TRL_OK);
    trl_conn_free(conn);
    script_free(&s);
    plan.after = AFTER_TERMINATE_BROKEN_OFF;
    conn = connected(&s, &plan, NULL);
    TRL_CHECK(test, trl_conn_terminate(conn) == TRL_FAILED);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08006") == 0);
    trl_conn_free(conn);
    script_free(&s);
    if (trl_compression_built()) {
        plan.after = AFTER_TERMINATE_COMPRESSED_ERROR;
        plan.compression = true;
        conn = connected(&s, &plan, NULL);
        TRL_CHECK(test, trl_conn_terminate(conn) == TRL_FAILED);
        TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "40002") == 0);
        trl_conn_free(conn);
        script_free(&s);
    }
}

/**
 * Verifies: [CLIENT Timeouts] a stream of the program's own that bounds
 * itself logs in within the connect timeout the options give, then is
 * bounded by their read timeout, its read timeout settable as a
 * connection's, and Terminate waits at most
 * it; one its maker bounds cannot be [CLIENT Connecting].
 */
static void a_stream_that_bounds_itself(trl_test *test) {
    serving plan = {AFTER_PONG, false, 0U};
    script s;
    script_init(&s, respond, &plan);
    s.bounds = true;
    trl_conn_options *options = NULL;
    (void)trl_conn_options_new(&options);
    (void)trl_conn_options_timeouts(options, 100U, 250U);
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    trl_conn *conn = NULL;
    TRL_CHECK(test, script_connect(&s, trust, options, &conn) == TRL_OK && s.bounded && s.bound_ms == 250U);
    TRL_CHECK(test, plan.bound_at_hello == 100U);
    TRL_CHECK(test, trl_conn_read_timeout(conn) == 250U);
    TRL_CHECK(test, trl_conn_set_read_timeout(conn, 0U) == TRL_OK && s.bound_ms == 0U);
    TRL_CHECK(test, trl_conn_terminate(conn) == TRL_OK && s.bound_ms == 60000U);
    trl_conn_free(conn);
    script_free(&s);
    conn = connected(&s, &plan, options);
    TRL_CHECK(test, trl_conn_set_read_timeout(conn, 10U) == TRL_FAILED && !s.bounded);
    trl_conn_free(conn);
    script_free(&s);
    trl_conn_options_free(options);
    trl_mechanism_free(trust);
}

/**
 * Verifies: [PROTOCOL The tail] a connection's attributes are kept within
 * the protocol's bounds before anything is sent: a name of 64 bytes and a
 * value of 1024 are taken, one longer of either refused, and a 33rd
 * attribute refused.
 */
static void connection_attributes_are_bounded(trl_test *test) {
    enum { NAME_MOST = 64, VALUE_MOST = 1024, MOST = 32 };
    char name[NAME_MOST + 2];
    char value[VALUE_MOST + 2];
    memset(name, 'n', sizeof name - 1U);
    memset(value, 'v', sizeof value - 1U);
    name[NAME_MOST + 1] = '\0';
    value[VALUE_MOST + 1] = '\0';
    trl_conn_options *options = NULL;
    TRL_CHECK(test, trl_conn_options_new(&options) == TRL_OK);
    TRL_CHECK(test, trl_conn_options_attribute(options, name, "x") == TRL_INVALID_ARGUMENT &&
                        trl_conn_options_attribute(options, "x", value) == TRL_INVALID_ARGUMENT);
    name[NAME_MOST] = '\0';
    value[VALUE_MOST] = '\0';
    TRL_CHECK(test, trl_conn_options_attribute(options, name, value) == TRL_OK);
    for (int i = 1; i < MOST; ++i) {
        TRL_CHECK(test, trl_conn_options_attribute(options, "x", "y") == TRL_OK);
    }
    TRL_CHECK(test, trl_conn_options_attribute(options, "x", "y") == TRL_INVALID_ARGUMENT);
    trl_conn_options_free(options);
}

/* A server trusting the user, which answers every Query with a commit in doubt (08007). */
static void in_doubt(script *s, uint8_t kind, trl_slice body) {
    (void)body;
    static const char *const granted[] = {TRL_CAPABILITY_PING};
    if (kind == TRL_KIND_HELLO) {
        script_ready(s, "ANN", granted, 1U);
    } else if (kind == TRL_KIND_QUERY) {
        script_error(s, -922, "08007", "the commit's outcome is unknown", NULL);
    }
}

/**
 * Verifies: [PROTOCOL Errors and notices] a COMMIT answered by SQLSTATE
 * 08007 (SQLCODE -922), a commit in doubt, is given whole to the program,
 * never sent again or replayed: one Query sent, the failure the server's,
 * the connection lost by it, and the next call failing with it, sending
 * nothing.
 */
static void a_commit_in_doubt_is_never_sent_again(trl_test *test) {
    script s;
    script_init(&s, in_doubt, NULL);
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    trl_conn *conn = NULL;
    TRL_CHECK(test, script_connect(&s, trust, NULL, &conn) == TRL_OK);
    trl_result *result = NULL;
    TRL_CHECK(test, trl_query(conn, "COMMIT", &result) == TRL_FAILED && result == NULL);
    const trl_failure *failure = trl_conn_failure(conn);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(failure), "08007") == 0 && trl_failure_sqlcode(failure) == -922 &&
                        strcmp(trl_failure_message(failure), "the commit's outcome is unknown") == 0);
    TRL_CHECK(test, trl_conn_is_lost(conn) && trl_query(conn, "COMMIT", &result) == TRL_FAILED &&
                        strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08007") == 0);
    TRL_CHECK(test, s.requests == 2U && s.kinds[0] == TRL_KIND_HELLO && s.kinds[1] == TRL_KIND_QUERY);
    trl_conn_free(conn);
    trl_mechanism_free(trust);
    script_free(&s);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(ping_is_answered_by_pong),
        TRL_TEST_CASE(a_capability_not_granted_sends_nothing),
        TRL_TEST_CASE(an_offer_of_the_programs_own),
        TRL_TEST_CASE(compressed_frames_only_once_granted),
        TRL_TEST_CASE(a_longer_reply_loses_the_connection),
        TRL_TEST_CASE(terminate_gives_a_failing_commit),
        TRL_TEST_CASE(a_close_rolls_back_before_terminate),
        TRL_TEST_CASE(a_commit_in_doubt_is_never_sent_again),
        TRL_TEST_CASE(connection_attributes_are_bounded),
        TRL_TEST_CASE(terminate_reads_past_a_notice_to_its_error),
        TRL_TEST_CASE(a_stream_that_bounds_itself),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
