/**
 * @file release_test.c
 * @brief A connection's prepared statements released as the program lets
 * go of them, so a long-lived connection preparing per request never
 * reaches the server's SERVER.MAX_STATEMENTS, 1024 by default
 * [CLIENT Prepared statements] [PROTOCOL Deallocate 'D'].
 */
#include "format.h"
#include "harness.h"
#include "live.h"
#include "server.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SKIPPED 77
#define PATH_BYTES 1024U
/* Requests made one after another on one connection, past the server's
   1024 statements three times over. */
#define REQUESTS 3000U
/* Statements freed with their cursors open, past the server's 1024. */
#define OPEN_CURSORS 1100U
/* The server's most statements of a connection, SERVER.MAX_STATEMENTS's default. */
#define MAX_STATEMENTS 1024U

/* One request in the idiom a program writes: prepare and execute, then,
   if `deallocates`, deallocate, and free; whether each step succeeded. */
static bool one_request(trl_conn *conn, uint32_t i, bool deallocates) {
    trl_statement *statement = NULL;
    trl_params *params = NULL;
    trl_result *result = NULL;
    char text[PATH_BYTES];
    trl_format(text, sizeof text, "%u", (unsigned int)i);
    bool done = trl_prepare(conn, "VALUES CAST(? AS INTEGER) + 1", &statement) == TRL_OK &&
                trl_params_new(&params) == TRL_OK && trl_params_add_text(params, text, strlen(text)) == TRL_OK &&
                trl_execute(conn, statement, params, &result) == TRL_OK && trl_result_row_count(result) == 1U;
    trl_result_free(result);
    trl_params_free(params);
    done = done && (!deallocates || trl_deallocate(conn, statement) == TRL_OK);
    trl_statement_free(statement);
    if (!done) {
        (void)fprintf(stderr, "request %u: %s %s\n", (unsigned int)i, trl_failure_sqlstate(trl_conn_failure(conn)),
                      trl_failure_message(trl_conn_failure(conn)));
    }
    return done;
}

/**
 * Verifies: [CLIENT Prepared statements] 3000 requests on one connection,
 * each a statement prepared, executed and freed, never reach the server's
 * 1024 statements (TB918), each freed deallocated before the next
 * request; nor do 3000 deallocated and freed, nor 3000 queries of
 * parameters, which prepare a statement and destroy it themselves; 1024
 * held, the 1025th is refused, and once they are freed the next is
 * prepared [PROTOCOL Deallocate 'D'].
 */
static void statements_let_go_of_are_released(trl_test *test) {
    trl_conn *conn = live_trusted(NULL);
    bool every = true;
    for (uint32_t i = 0U; every && i < 2U * REQUESTS; ++i) {
        every = one_request(conn, i, i >= REQUESTS);
    }
    TRL_CHECK(test, every);
    static const char *const values[] = {"7"};
    for (uint32_t i = 0U; every && i < REQUESTS; ++i) {
        trl_result *result = NULL;
        every = trl_query_params(conn, "VALUES CAST(? AS INTEGER)", 1U, values, &result) == TRL_OK;
        trl_result_free(result);
    }
    TRL_CHECK(test, every);
    static trl_statement *held[MAX_STATEMENTS];
    for (uint32_t i = 0U; every && i < MAX_STATEMENTS; ++i) {
        every = trl_prepare(conn, "VALUES 1", &held[i]) == TRL_OK;
    }
    trl_statement *more = NULL;
    TRL_CHECK(test, every && trl_prepare(conn, "VALUES 1", &more) == TRL_FAILED);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "TB918") == 0);
    for (uint32_t i = 0U; i < MAX_STATEMENTS; ++i) {
        trl_statement_free(held[i]);
    }
    TRL_CHECK(test, trl_prepare(conn, "VALUES 1", &more) == TRL_OK);
    trl_statement_free(more);
    trl_conn_free(conn);
}

/**
 * Verifies: [CLIENT Prepared statements] 1100 statements on one
 * connection, each freed with its cursor open, never reach the server's
 * 1024 statements (TB918): each cursor is closed before its statement is
 * deallocated [PROTOCOL Close 'C'] [PROTOCOL Deallocate 'D'].
 */
static void statements_freed_with_cursors_open_are_released(trl_test *test) {
    trl_conn *conn = live_trusted(NULL);
    bool every = true;
    for (uint32_t i = 0U; every && i < OPEN_CURSORS; ++i) {
        trl_statement *statement = NULL;
        trl_result *result = NULL;
        every = trl_prepare(conn, "VALUES 1, 2, 3", &statement) == TRL_OK;
        trl_cursor cursor = {statement, 0U};
        every = every && trl_cursor_open(conn, cursor, NULL, 1U, &result) == TRL_OK && trl_result_more(result);
        trl_result_free(result);
        trl_statement_free(statement);
        if (!every) {
            (void)fprintf(stderr, "statement %u: %s %s\n", (unsigned int)i,
                          trl_failure_sqlstate(trl_conn_failure(conn)), trl_failure_message(trl_conn_failure(conn)));
        }
    }
    trl_result *result = NULL;
    TRL_CHECK(test, every && trl_query(conn, "ROLLBACK", &result) == TRL_OK);
    trl_result_free(result);
    trl_conn_free(conn);
}

int main(int argc, char **argv) {
    char cwd[PATH_BYTES];
    char dir[PATH_BYTES + sizeof "/live-release"];
    if (getcwd(cwd, sizeof cwd) == NULL) {
        return EXIT_FAILURE;
    }
    trl_format(dir, sizeof dir, "%s/live-release", cwd);
    const char *why = NULL;
    if (!server_start(&live_server, dir, false, &why)) {
        (void)fprintf(stderr, "%s\n", why);
        return getenv("TRL_TEST_SERVER") == NULL ? SKIPPED : EXIT_FAILURE; // NOLINT(concurrency-mt-unsafe)
    }
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(statements_let_go_of_are_released),
        TRL_TEST_CASE(statements_freed_with_cursors_open_are_released),
    };
    int result = trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
    server_stop(&live_server);
    return result;
}
