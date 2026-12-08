/**
 * @file errors_test.c
 * @brief What the driver does with each class of the server's failures:
 * a server as gone, a transaction rolled back, a statement undone, and the
 * failures given whole, each over a scripted server that answers every
 * Query with one Error [PROTOCOL Errors and notices].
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

/* The Error a server answers each Query with. */
typedef struct answer {
    const char *sqlstate;
    int32_t sqlcode;
    bool active;
} answer;

/* Answers Hello with Ready, then each Query with the answer's Error. */
static void answering(script *s, uint8_t kind, trl_slice body) {
    (void)body;
    const answer *a = s->data;
    static const char *const granted[] = {TRL_CAPABILITY_PING};
    if (kind == TRL_KIND_HELLO) {
        script_ready(s, "ANN", granted, 1U);
    } else if (kind == TRL_KIND_QUERY) {
        trl_buffer error;
        trl_buffer_init(&error);
        trl_put_u32(&error, (uint32_t)a->sqlcode);
        script_put_string(&error, a->sqlstate);
        script_put_string(&error, "as the server says it");
        trl_put_flag(&error, false);
        trl_put_flag(&error, false);
        trl_put_flag(&error, a->active);
        script_reply(s, TRL_KIND_ERROR, &error);
        trl_buffer_free(&error);
    }
}

/* The outcome of one statement answered by an Error, then another. */
typedef struct outcome {
    bool whole;
    bool lost;
    bool active;
    bool next_sent;
} outcome;

/* Runs a statement answered as `a` says, then another. */
static outcome answered(answer a_copy) {
    const answer *a = &a_copy;
    script s;
    script_init(&s, answering, &a_copy);
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    trl_conn *conn = NULL;
    (void)script_connect(&s, trust, NULL, &conn);
    trl_result *result = NULL;
    outcome o = {false, false, false, false};
    trl_status ran = trl_query(conn, "UPDATE T SET A = 1", &result);
    const trl_failure *failure = trl_conn_failure(conn);
    o.whole = ran == TRL_FAILED && result == NULL && trl_failure_sqlcode(failure) == a->sqlcode &&
              strcmp(trl_failure_sqlstate(failure), a->sqlstate) == 0 &&
              strcmp(trl_failure_message(failure), "as the server says it") == 0;
    o.lost = trl_conn_is_lost(conn);
    o.active = trl_conn_in_transaction(conn);
    size_t sent = s.requests;
    /* Hello and the one Query: the statement never sent again. */
    o.whole = o.whole && sent == 2U;
    (void)trl_query(conn, "UPDATE T SET A = 1", &result);
    trl_result_free(result);
    o.next_sent = s.requests > sent;
    o.whole = o.whole && (!o.lost || strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), a->sqlstate) == 0);
    trl_conn_free(conn);
    trl_mechanism_free(trust);
    script_free(&s);
    return o;
}

/**
 * Verifies: [PROTOCOL Errors and notices] TBS01 (SQLCODE -917), a database
 * whose store's directory a newer opener took, and TBR04, a member removed
 * from its group, are given whole and lose the connection, the server as
 * gone, as does class 28 of SQLCODE -919, a user dropped mid-session: the statement is not sent again, and the next
 * call fails with the same failure, sending nothing.
 */
static void a_server_gone_loses_the_connection(trl_test *test) {
    /* A user dropped mid-session, 28000 of SQLCODE -919, as the server closes its session (Turborel's RULES.md
       D3720). */
    static const answer gone[] = {{"TBS01", -917, true}, {"TBR04", -917, false}, {"28000", -919, false}};
    for (size_t i = 0U; i < sizeof gone / sizeof gone[0]; ++i) {
        outcome o = answered(gone[i]);
        TRL_CHECK(test, o.whole && o.lost && !o.next_sent);
    }
}

/**
 * Verifies: [PROTOCOL Errors and notices] class 40, the transaction rolled
 * back, leaves no transaction active even of an Error that says one is,
 * the connection kept; TB911, a conflict, keeps the transaction active;
 * class 25, 25007 of a transaction over ranges mixing definitions and
 * rows among them, leaves the transaction as the Error's flag says; none is run
 * again by the driver.
 */
static void a_transactions_failure_leaves_it_as_told(trl_test *test) {
    static const answer rolled[] = {{"40000", -911, true}, {"40001", -911, true}, {"40002", -911, false}};
    for (size_t i = 0U; i < sizeof rolled / sizeof rolled[0]; ++i) {
        outcome o = answered(rolled[i]);
        TRL_CHECK(test, o.whole && !o.lost && !o.active);
    }
    answer conflict = {"TB911", -911, true};
    outcome o = answered(conflict);
    TRL_CHECK(test, o.whole && !o.lost && o.active);
    /* Class 25 is SQLCODE -917, as TBS01 and TBR04 are: a server gone is
       known by its SQLSTATE alone. */
    static const answer states[] = {
        {"25000", -917, true},
        {"25001", -917, true},
        {"25006", -917, false},
        {"25007", -900, true},
    };
    for (size_t i = 0U; i < sizeof states / sizeof states[0]; ++i) {
        o = answered(states[i]);
        TRL_CHECK(test, o.whole && !o.lost && o.next_sent && o.active == states[i].active);
    }
}

/**
 * Verifies: [PROTOCOL Errors and notices] TB918, the server's resources
 * spent, is the statement's failure, never the library's own of memory;
 * TB910, TB912, TB914, TB915 and TB916 are given whole, never of class
 * 08; a statement's class 28, of an SQLCODE other than -919, 28T02 on a
 * cluster node and SET SESSION AUTHORIZATION's 28000 of -104, leaves the
 * connection (Turborel's RULES.md D3720): each keeps the connection, and
 * none is run again by the driver.
 */
static void the_servers_own_failures_are_given_whole(trl_test *test) {
    static const answer kept[] = {
        {"TB918", -918, false}, {"TB910", -910, false}, {"TB912", -912, false}, {"TB914", -914, false},
        {"TB915", -915, false}, {"TB916", -916, false}, {"28T02", -104, false}, {"28000", -104, false},
    };
    for (size_t i = 0U; i < sizeof kept / sizeof kept[0]; ++i) {
        outcome o = answered(kept[i]);
        TRL_CHECK(test, o.whole && !o.lost && o.next_sent);
    }
}

/* Answers Hello with Ready granting change-user and role, then each
   ChangeUser with an Error of 0P000, a role not granted. */
static void refusing_the_role(script *s, uint8_t kind, trl_slice body) {
    (void)body;
    static const char *const granted[] = {TRL_CAPABILITY_CHANGE_USER, TRL_CAPABILITY_ROLE};
    if (kind == TRL_KIND_HELLO) {
        script_ready(s, "ANN", granted, 2U);
    } else if (kind == TRL_KIND_CHANGE_USER) {
        script_error(s, -551, "0P000", "the role CLERK is not granted to BOB", NULL);
    }
}

/**
 * Verifies: [PROTOCOL ChangeUser 'U'] a ChangeUser refused fails the
 * connection whatever its SQLSTATE: 0P000, a role not granted, given
 * whole, the connection lost, and the next call sending nothing.
 */
static void a_change_user_refused_for_its_role_loses_the_connection(trl_test *test) {
    script s;
    script_init(&s, refusing_the_role, NULL);
    trl_mechanism *trust = NULL;
    (void)trl_mechanism_trust(&trust);
    trl_conn *conn = NULL;
    TRL_CHECK(test, script_connect(&s, trust, NULL, &conn) == TRL_OK);
    TRL_CHECK(test, trl_conn_change_user_role(conn, "bob", trust, "clerk") == TRL_FAILED);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "0P000") == 0 &&
                        trl_failure_sqlcode(trl_conn_failure(conn)) == -551 && trl_conn_is_lost(conn));
    size_t sent = s.requests;
    trl_result *result = NULL;
    TRL_CHECK(test, trl_query(conn, "VALUES 1", &result) == TRL_FAILED && s.requests == sent);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "0P000") == 0);
    trl_conn_free(conn);
    trl_mechanism_free(trust);
    script_free(&s);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_server_gone_loses_the_connection),
        TRL_TEST_CASE(a_transactions_failure_leaves_it_as_told),
        TRL_TEST_CASE(the_servers_own_failures_are_given_whole),
        TRL_TEST_CASE(a_change_user_refused_for_its_role_loses_the_connection),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
