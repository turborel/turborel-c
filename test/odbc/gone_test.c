/**
 * @file gone_test.c
 * @brief The ODBC driver over fake servers: one whose database serves
 * nothing more, TBS01 and TBR04 given whole, the connection lost, nothing
 * sent on it again; and a connection string naming a cluster's range
 * (RULES.md D2).
 */
#include "fake.h"
#include "format.h"
#include "harness.h"
#include "odbc/odbc.h"
#include "turborel/connection.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Room for a connection string, and for a diagnostic's message. */
#define TEXT_BYTES 256U
/* A SQLSTATE and its end. */
#define STATE_BYTES 6U

/* Whether the statement's first diagnostic is `sqlstate` of `native`. */
static bool told(SQLHSTMT stmt, const char *sqlstate, SQLINTEGER native) {
    SQLCHAR state[STATE_BYTES] = {0};
    SQLCHAR message[TEXT_BYTES] = {0};
    SQLINTEGER got = 0;
    SQLSMALLINT length = 0;
    SQLRETURN read =
        SQLGetDiagRec(SQL_HANDLE_STMT, stmt, 1, state, &got, message, (SQLSMALLINT)sizeof message, &length);
    return read == SQL_SUCCESS && strcmp((const char *)state, sqlstate) == 0 && got == native;
}

/* Whether a statement on a connection to `f` fails with `sqlstate`, and
   the next with it again, sending nothing. */
static bool gone_over_odbc(const fake *f, const char *sqlstate) {
    char connection[TEXT_BYTES];
    trl_format(connection, sizeof connection, "SERVER=127.0.0.1;PORT=%u;UID=ann;TLS_MODE=disable",
               (unsigned int)f->port);
    SQLHENV env = SQL_NULL_HENV;
    SQLHDBC dbc = SQL_NULL_HDBC;
    SQLHSTMT stmt = SQL_NULL_HSTMT;
    (void)SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env);
    (void)SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0);
    (void)SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc);
    bool gone = SQL_SUCCEEDED(
                    SQLDriverConnect(dbc, NULL, (SQLCHAR *)connection, SQL_NTS, NULL, 0, NULL, SQL_DRIVER_NOPROMPT)) &&
                SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt) == SQL_SUCCESS;
    SQLCHAR values[] = "VALUES 1";
    gone = gone && SQLExecDirect(stmt, values, SQL_NTS) == SQL_ERROR && told(stmt, sqlstate, -917);
    const trl_odbc_dbc *inside = trl_odbc_dbc_of(dbc);
    gone = gone && trl_conn_is_lost(inside->conn);
    gone = gone && SQLExecDirect(stmt, values, SQL_NTS) == SQL_ERROR && told(stmt, sqlstate, -917);
    (void)SQLFreeHandle(SQL_HANDLE_STMT, stmt);
    (void)SQLDisconnect(dbc);
    (void)SQLFreeHandle(SQL_HANDLE_DBC, dbc);
    (void)SQLFreeHandle(SQL_HANDLE_ENV, env);
    return gone;
}

/**
 * Verifies: [PROTOCOL Errors and notices] over ODBC, TBS01 and TBR04 are
 * given whole, SQLSTATE and native error -917, and lose the connection,
 * the statement never sent again (RULES.md D2).
 */
static void a_server_gone_over_odbc(trl_test *test) {
    static const fake_mode modes[] = {FAKE_FENCED, FAKE_REMOVED};
    static const char *const states[] = {"TBS01", "TBR04"};
    for (size_t i = 0U; i < sizeof modes / sizeof modes[0]; ++i) {
        fake f;
        memset(&f, 0, sizeof f);
        TRL_CHECK(test, fake_start(&f, modes[i], 1, NULL));
        TRL_CHECK(test, gone_over_odbc(&f, states[i]));
        fake_stop(&f);
    }
}

/* Whether SQLDriverConnect of `connection` succeeds, and its SQLSTATE
   into `state` if not. */
static bool driver_connected(const char *connection, char *state) {
    SQLHENV env = SQL_NULL_HENV;
    SQLHDBC dbc = SQL_NULL_HDBC;
    (void)SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env);
    (void)SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0);
    (void)SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc);
    SQLCHAR text[TEXT_BYTES];
    trl_format((char *)text, sizeof text, "%s", connection);
    bool made = SQL_SUCCEEDED(SQLDriverConnect(dbc, NULL, text, SQL_NTS, NULL, 0, NULL, SQL_DRIVER_NOPROMPT));
    if (!made) {
        SQLCHAR got[STATE_BYTES] = {0};
        SQLINTEGER native = 0;
        SQLSMALLINT length = 0;
        (void)SQLGetDiagRec(SQL_HANDLE_DBC, dbc, 1, got, &native, NULL, 0, &length);
        trl_format(state, STATE_BYTES, "%s", (const char *)got);
    }
    (void)SQLDisconnect(dbc);
    (void)SQLFreeHandle(SQL_HANDLE_DBC, dbc);
    (void)SQLFreeHandle(SQL_HANDLE_ENV, env);
    return made;
}

/**
 * Verifies: [CLIENT Where settings come from] a connection string's RANGE
 * names the range of a cluster, sent as Hello's attribute `range`, and a
 * range not a whole number from 1 is refused (SQLSTATE 08001), as the
 * driver's settings take it (Turborel's RULES.md D3619).
 */
static void a_connection_string_names_a_range(trl_test *test) {
    fake f;
    memset(&f, 0, sizeof f);
    TRL_CHECK(test, fake_start(&f, FAKE_READY, 1, NULL));
    char connection[TEXT_BYTES];
    char state[STATE_BYTES] = "";
    trl_format(connection, sizeof connection, "SERVER=127.0.0.1;PORT=%u;UID=ann;TLS_MODE=disable;RANGE=4",
               (unsigned int)f.port);
    TRL_CHECK(test, driver_connected(connection, state));
    fake_stop(&f);
    static const char value[] = "\x05\x00\x00\x00range\x01\x00\x00\x00"
                                "4";
    bool sent = false;
    for (size_t i = 0U; i + sizeof value - 1U <= f.hello_length && !sent; ++i) {
        sent = memcmp(f.hello + i, value, sizeof value - 1U) == 0;
    }
    TRL_CHECK(test, sent);
    trl_format(connection, sizeof connection, "SERVER=127.0.0.1;PORT=%u;UID=ann;TLS_MODE=disable;RANGE=0",
               (unsigned int)f.port);
    TRL_CHECK(test, !driver_connected(connection, state) && strcmp(state, "08001") == 0);
}

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_server_gone_over_odbc),
        TRL_TEST_CASE(a_connection_string_names_a_range),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
