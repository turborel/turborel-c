/**
 * @file gone_test.c
 * @brief The ODBC driver over a fake server whose database serves nothing
 * more: TBS01 and TBR04 given whole, the connection lost, nothing sent on
 * it again (RULES.md D2).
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

int main(int argc, char **argv) {
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_server_gone_over_odbc),
    };
    return trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
}
