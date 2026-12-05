/**
 * @file standard_test.c
 * @brief The standard API's shortest paths against a real server (RULES.md
 * R-TEST-8): a connection made of a URI, a statement run with its
 * parameters as text, and a value read as text by its row and column.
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
#define URI_BYTES 256U
/* The most characters, or octets, a string parameter holds. */
#define PARAMETER_LONGEST 32767U

/* The URI of the test's server, as ann, by trust. */
static char uri[URI_BYTES];

/**
 * Verifies: [DESIGN] D2 a connection made of a URI; a URI that cannot be
 * read, or a server not reached, a connection holding why; a null
 * pointer refused.
 */
static void a_connection_is_made_of_a_uri(trl_test *test) {
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_OK && strcmp(trl_conn_authorization(conn), "ANN") == 0);
    trl_conn_free(conn);
    TRL_CHECK(test, trl_connect_uri("http://ann@127.0.0.1", &conn) == TRL_FAILED);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "08001") == 0);
    trl_conn_free(conn);
    TRL_CHECK(test, trl_connect_uri("turborel://ann@127.0.0.1:1/?tls_mode=disable", &conn) == TRL_FAILED);
    TRL_CHECK(test, trl_conn_is_lost(conn));
    trl_conn_free(conn);
    TRL_CHECK(test, trl_connect_uri(NULL, &conn) == TRL_INVALID_ARGUMENT && conn == NULL);
    TRL_CHECK(test, trl_connect_uri(uri, NULL) == TRL_INVALID_ARGUMENT);
}

/**
 * Verifies: [DESIGN] D2 a statement run with its parameters as text, each
 * assigned to its parameter's type by the server, a null pointer the
 * null value; one with none run as by trl_query(); a value's text by its
 * row and column, kept by the result, null of the null value and past
 * the last; a failure the connection's, the statement destroyed still.
 */
static void parameters_go_as_text_and_values_come_as_text(trl_test *test) {
    trl_conn *conn = NULL;
    (void)trl_connect_uri(uri, &conn);
    trl_result *result = NULL;
    TRL_CHECK(test, trl_query_params(conn, "CREATE TABLE S (ID INTEGER, NAME VARCHAR(20), D DATE)", 0U, NULL,
                                     &result) == TRL_OK);
    trl_result_free(result);
    const char *const row[] = {"1", "Ann", "2020-01-31"};
    const char *const nulls[] = {"2", NULL, NULL};
    TRL_CHECK(test, trl_query_params(conn, "INSERT INTO S VALUES (?, ?, ?)", 3U, row, &result) == TRL_OK);
    trl_result_free(result);
    TRL_CHECK(test, trl_query_params(conn, "INSERT INTO S VALUES (?, ?, ?)", 3U, nulls, &result) == TRL_OK);
    trl_result_free(result);
    const char *const below[] = {"3"};
    TRL_CHECK(test, trl_query_params(conn, "SELECT ID, NAME, D FROM S WHERE ID < ? ORDER BY ID", 1U, below, &result) ==
                        TRL_OK);
    TRL_CHECK(test, trl_result_row_count(result) == 2U);
    const char *name = trl_result_text(result, 0U, 1U);
    TRL_CHECK(test, name != NULL && strcmp(name, "Ann") == 0 && trl_result_text(result, 0U, 1U) == name);
    TRL_CHECK(test, strcmp(trl_result_text(result, 0U, 2U), "2020-01-31") == 0);
    TRL_CHECK(test, trl_result_text(result, 1U, 1U) == NULL && trl_result_text(result, 2U, 0U) == NULL);
    TRL_CHECK(test, trl_result_text(result, 0U, 3U) == NULL && trl_result_text(NULL, 0U, 0U) == NULL);
    trl_result_free(result);
    const char *const wrong[] = {"not a number"};
    TRL_CHECK(test, trl_query_params(conn, "SELECT ID FROM S WHERE ID = ?", 1U, wrong, &result) == TRL_FAILED);
    TRL_CHECK(test, result == NULL && trl_failure_sqlcode(trl_conn_failure(conn)) != 0);
    TRL_CHECK(test, trl_query_params(conn, "SELECT FROM", 1U, wrong, &result) == TRL_FAILED);
    TRL_CHECK(test, trl_query_params(conn, "ROLLBACK", 0U, NULL, &result) == TRL_OK);
    trl_result_free(result);
    TRL_CHECK(test, trl_query_params(NULL, "VALUES 1", 0U, NULL, &result) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_query_params(conn, "VALUES ?", 1U, NULL, &result) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_query_params(conn, NULL, 0U, NULL, &result) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_query_params(conn, "VALUES 1", 0U, NULL, NULL) == TRL_INVALID_ARGUMENT);
    trl_conn_free(conn);
}

/* Runs `sql` once with the one parameter `value`, its result let go; whether it ran. */
static bool ran_with(trl_conn *conn, const char *sql, const char *value) {
    const char *const values[] = {value};
    trl_result *result = NULL;
    bool ran = trl_query_params(conn, sql, 1U, values, &result) == TRL_OK;
    trl_result_free(result);
    return ran;
}

/**
 * Verifies: [CLIENT What the server tells] a statement run once with its
 * parameters as text tells its own completion, not its Deallocate's: the
 * rows it changed, the identity values it generated, its warning and its
 * conditions [PROTOCOL Complete 'K'].
 */
static void a_statement_run_once_tells_its_completion(trl_test *test) {
    trl_conn *conn = NULL;
    (void)trl_connect_uri(uri, &conn);
    trl_result *result = NULL;
    TRL_CHECK(test, trl_query(conn,
                              "CREATE TABLE GQ (ID INTEGER GENERATED ALWAYS AS IDENTITY PRIMARY KEY, "
                              "N VARCHAR(5), X INTEGER)",
                              &result) == TRL_OK);
    trl_result_free(result);
    TRL_CHECK(test, ran_with(conn, "INSERT INTO GQ (N) VALUES (?), ('b')", "a"));
    uint64_t rows = 0U;
    TRL_CHECK(test, trl_conn_rows_affected(conn, &rows) && rows == 2U);
    TRL_CHECK(test, trl_conn_generated_count(conn) == 2U && strcmp(trl_conn_generated_at(conn, 1U), "2") == 0);
    TRL_CHECK(test, ran_with(conn, "UPDATE GQ SET N = ? WHERE ID > 0", "c"));
    TRL_CHECK(test, trl_conn_rows_affected(conn, &rows) && rows == 2U && trl_conn_generated_count(conn) == 0U);
    TRL_CHECK(test, ran_with(conn, "SELECT SUM(X) FROM GQ WHERE N = ?", "c"));
    const char *warning = trl_conn_warning(conn);
    TRL_CHECK(test, warning != NULL && strcmp(warning, "01003") == 0);
    TRL_CHECK(test,
              trl_query(conn, "CREATE PROCEDURE WARNS_ONCE (IN K INTEGER) MODIFIES SQL DATA SIGNAL SQLSTATE '01ABC'",
                        &result) == TRL_OK);
    trl_result_free(result);
    TRL_CHECK(test, ran_with(conn, "CALL WARNS_ONCE(?)", "1") && trl_conn_condition_count(conn) == 1U);
    TRL_CHECK(test, strcmp(trl_failure_sqlstate(trl_conn_condition_at(conn, 0U)), "01ABC") == 0);
    trl_conn_free(conn);
}

/* Runs `sql` once with `params`, its result let go; whether it ran. */
static bool ran_values(trl_conn *conn, const char *sql, const trl_params *params) {
    trl_result *result = NULL;
    bool ran = trl_query_values(conn, sql, params, &result) == TRL_OK;
    trl_result_free(result);
    return ran;
}

/* A JSON number of more than 18 digits, the most a JSON number holds
   exact, 34 of them significant, which a DECFLOAT holds exactly. */
#define WIDE_NUMBER "1234567890123456789012345678901234000000"

/**
 * Verifies: [CLIENT Prepared statements] a statement run once with its
 * parameters as typed values: octets not UTF-8 into a BLOB and a JSON
 * DECFLOAT kept as they were sent, which text would not be; its own
 * completion told, not its Deallocate's: the rows it changed, the
 * identity values it generated, its warning [PROTOCOL Complete 'K'];
 * none run as by trl_query(); a failure the connection's; a null pointer
 * refused.
 */
static void a_statement_run_once_takes_typed_values(trl_test *test) {
    trl_conn *conn = NULL;
    (void)trl_connect_uri(uri, &conn);
    trl_params *params = NULL;
    TRL_CHECK(test, trl_query_values(conn,
                                     "CREATE TABLE GT (ID INTEGER GENERATED ALWAYS AS IDENTITY PRIMARY KEY, "
                                     "B BLOB, J JSON, X INTEGER)",
                                     NULL, NULL) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, ran_values(conn,
                               "CREATE TABLE GT (ID INTEGER GENERATED ALWAYS AS IDENTITY PRIMARY KEY, "
                               "B BLOB, J JSON, X INTEGER)",
                               NULL));
    static const uint8_t octets[] = {0x00U, 0xFFU, 0x80U};
    TRL_CHECK(test, trl_params_new(&params) == TRL_OK && trl_params_add_bytes(params, octets, sizeof octets) == TRL_OK);
    TRL_CHECK(test, trl_params_add_json(params, WIDE_NUMBER, strlen(WIDE_NUMBER)) == TRL_OK);
    TRL_CHECK(test, ran_values(conn, "INSERT INTO GT (B, J) VALUES (?, ?), (?, ?)", NULL) == false);
    trl_params *twice = NULL;
    (void)trl_params_new(&twice);
    for (size_t i = 0U; i < 2U; ++i) {
        (void)trl_params_add_bytes(twice, octets, sizeof octets);
        (void)trl_params_add_json(twice, WIDE_NUMBER, strlen(WIDE_NUMBER));
    }
    TRL_CHECK(test, ran_values(conn, "INSERT INTO GT (B, J) VALUES (?, ?), (?, ?)", twice));
    uint64_t rows = 0U;
    TRL_CHECK(test, trl_conn_rows_affected(conn, &rows) && rows == 2U);
    TRL_CHECK(test, trl_conn_generated_count(conn) == 2U && strcmp(trl_conn_generated_at(conn, 1U), "2") == 0);
    trl_result *result = NULL;
    trl_params_clear(params);
    (void)trl_params_add_bytes(params, octets, sizeof octets);
    TRL_CHECK(test, trl_query_values(conn, "SELECT OCTET_LENGTH(B), B = ?, J FROM GT WHERE ID = 1", params, &result) ==
                        TRL_OK);
    TRL_CHECK(test, trl_result_row_count(result) == 1U && strcmp(trl_result_text(result, 0U, 0U), "3") == 0);
    TRL_CHECK(test, strcmp(trl_result_text(result, 0U, 1U), "TRUE") == 0);
    char json[64];
    size_t length = 0U;
    TRL_CHECK(test, trl_value_json_text(trl_result_value(result, 0U, 2U), json, sizeof json, &length) == TRL_OK &&
                        strcmp(json, WIDE_NUMBER) == 0);
    trl_result_free(result);
    trl_params_clear(params);
    (void)trl_params_add_text(params, "x", 1U);
    TRL_CHECK(test, ran_values(conn, "SELECT SUM(X) FROM GT WHERE CAST(ID AS VARCHAR(5)) <> ?", params));
    TRL_CHECK(test, trl_conn_warning(conn) != NULL && strcmp(trl_conn_warning(conn), "01003") == 0);
    TRL_CHECK(test, ran_values(conn, "UPDATE GT SET X = ? WHERE ID > 0", NULL) == false);
    TRL_CHECK(test, trl_failure_sqlcode(trl_conn_failure(conn)) != 0);
    TRL_CHECK(test, ran_values(conn, "ROLLBACK", NULL));
    TRL_CHECK(test, trl_query_values(NULL, "VALUES 1", NULL, &result) == TRL_INVALID_ARGUMENT);
    TRL_CHECK(test, trl_query_values(conn, NULL, NULL, &result) == TRL_INVALID_ARGUMENT);
    trl_params_free(twice);
    trl_params_free(params);
    trl_conn_free(conn);
}

/* The text of `count` characters `x`, the caller's to free. */
static char *long_text(size_t count) {
    char *text = malloc(count + 1U);
    if (text != NULL) {
        memset(text, 'x', count);
        text[count] = '\0';
    }
    return text;
}

/**
 * Verifies: [CLIENT Prepared statements] a string parameter compared with
 * a column is never cut to the column's length, so an over-long one
 * matches nothing and warns nothing, one of 32767 characters, the
 * longest, among them; one longer than the longest of its kind is refused
 * (SQLSTATE 07006), the connection kept; an INSERT into a shorter column still cuts it, warning 01004.
 */
static void a_compared_parameter_is_never_cut(trl_test *test) {
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_OK);
    trl_result *result = NULL;
    TRL_CHECK(test, trl_query(conn, "CREATE TABLE CUTS (V VARCHAR(5))", &result) == TRL_OK);
    trl_result_free(result);
    const char *const over_long[] = {"abcdefgh"};
    result = NULL;
    TRL_CHECK(test, trl_query_params(conn, "INSERT INTO CUTS VALUES (?)", 1U, over_long, &result) == TRL_OK &&
                        strcmp(trl_result_sqlstate(result), "01004") == 0);
    trl_result_free(result);
    result = NULL;
    TRL_CHECK(test, trl_query_params(conn, "SELECT V FROM CUTS WHERE V = ?", 1U, over_long, &result) == TRL_OK &&
                        trl_result_row_count(result) == 0U && strcmp(trl_result_sqlstate(result), "01004") != 0);
    trl_result_free(result);
    char *at_most = long_text(PARAMETER_LONGEST);
    const char *const most[] = {at_most};
    result = NULL;
    TRL_CHECK(test, at_most != NULL &&
                        trl_query_params(conn, "SELECT V FROM CUTS WHERE V = ?", 1U, most, &result) == TRL_OK &&
                        trl_result_row_count(result) == 0U);
    trl_result_free(result);
    free(at_most);
    char *longest = long_text(PARAMETER_LONGEST + 1U);
    const char *const past[] = {longest};
    result = NULL;
    TRL_CHECK(test, longest != NULL &&
                        trl_query_params(conn, "SELECT V FROM CUTS WHERE V = ?", 1U, past, &result) == TRL_FAILED &&
                        strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "07006") == 0 && !trl_conn_is_lost(conn));
    trl_result_free(result);
    free(longest);
    result = NULL;
    TRL_CHECK(test, trl_query(conn, "ROLLBACK", &result) == TRL_OK);
    trl_result_free(result);
    trl_conn_free(conn);
}

/* Whether a VARBINARY of `count` octets compared with a column of VARBINARY(5) gives `ran`, of no row if it ran. */
static bool octets_compared(trl_conn *conn, size_t count, trl_status ran) {
    uint8_t *octets = calloc(count, 1U);
    trl_params *params = NULL;
    trl_result *result = NULL;
    bool as_said = octets != NULL && trl_params_new(&params) == TRL_OK &&
                   trl_params_add_bytes(params, octets, count) == TRL_OK &&
                   trl_query_values(conn, "SELECT B FROM OCTETS WHERE B = ?", params, &result) == ran &&
                   (ran != TRL_OK || trl_result_row_count(result) == 0U);
    trl_result_free(result);
    trl_params_free(params);
    free(octets);
    return as_said;
}

/**
 * Verifies: [CLIENT Prepared statements] a binary string parameter
 * compared with a column is never cut to its length either: one of
 * 32767 octets, the longest, is taken and matches nothing; one of 32768
 * is refused (SQLSTATE 07006), the connection kept.
 */
static void a_compared_binary_parameter_is_never_cut(trl_test *test) {
    trl_conn *conn = NULL;
    TRL_CHECK(test, trl_connect_uri(uri, &conn) == TRL_OK);
    trl_result *result = NULL;
    TRL_CHECK(test, trl_query(conn, "CREATE TABLE OCTETS (B VARBINARY(5))", &result) == TRL_OK);
    trl_result_free(result);
    TRL_CHECK(test, octets_compared(conn, PARAMETER_LONGEST, TRL_OK));
    TRL_CHECK(test, octets_compared(conn, PARAMETER_LONGEST + 1U, TRL_FAILED) &&
                        strcmp(trl_failure_sqlstate(trl_conn_failure(conn)), "07006") == 0 && !trl_conn_is_lost(conn));
    result = NULL;
    TRL_CHECK(test, trl_query(conn, "ROLLBACK", &result) == TRL_OK);
    trl_result_free(result);
    trl_conn_free(conn);
}

int main(int argc, char **argv) {
    char cwd[PATH_BYTES];
    char dir[PATH_BYTES + sizeof "/live-standard"];
    if (getcwd(cwd, sizeof cwd) == NULL) {
        return EXIT_FAILURE;
    }
    trl_format(dir, sizeof dir, "%s/live-standard", cwd);
    const char *why = NULL;
    if (!server_start(&live_server, dir, false, &why)) {
        (void)fprintf(stderr, "%s\n", why);
        return getenv("TRL_TEST_SERVER") == NULL ? SKIPPED : EXIT_FAILURE; // NOLINT(concurrency-mt-unsafe)
    }
    trl_format(uri, sizeof uri, "turborel://ann@127.0.0.1:%u/?tls_mode=disable", (unsigned int)SERVER_PORT);
    trl_conn *owner = live_trusted(NULL);
    trl_result *result = NULL;
    bool ready = owner != NULL && trl_query(owner, "CREATE SCHEMA AUTHORIZATION ANN", &result) == TRL_OK;
    trl_result_free(result);
    ready = ready && trl_query(owner, "COMMIT", &result) == TRL_OK;
    trl_result_free(result);
    trl_conn_free(owner);
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_connection_is_made_of_a_uri),
        TRL_TEST_CASE(parameters_go_as_text_and_values_come_as_text),
        TRL_TEST_CASE(a_statement_run_once_tells_its_completion),
        TRL_TEST_CASE(a_statement_run_once_takes_typed_values),
        TRL_TEST_CASE(a_compared_parameter_is_never_cut),
        TRL_TEST_CASE(a_compared_binary_parameter_is_never_cut),
    };
    int run_result = ready ? trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases)) : EXIT_FAILURE;
    server_stop(&live_server);
    return run_result;
}
