/**
 * @file odbc_release_test.c
 * @brief The ODBC driver's prepared statements released as the program
 * lets go of them, so a long-lived connection preparing per request never
 * reaches the server's SERVER.MAX_STATEMENTS, 1024 by default (RULES.md
 * D2).
 */
#include "harness.h"
#include "odbc_live.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIPPED 77
/* Requests made one after another on one connection, past the server's
   1024 statements three times over. */
#define REQUESTS 3000

/* Whether `returned` succeeded; else the statement's SQLSTATE is told. */
static bool ran(SQLHSTMT stmt, SQLRETURN returned, int i) {
    if (SQL_SUCCEEDED(returned)) {
        return true;
    }
    (void)fprintf(stderr, "request %d: %s\n", i, odbc_state(SQL_HANDLE_STMT, stmt, NULL));
    return false;
}

/* A request on a statement handle of its own: allocated, prepared,
   executed with a parameter, its row fetched, and freed. */
static bool own_handle(SQLHDBC dbc, int i) {
    SQLHSTMT stmt = SQL_NULL_HSTMT;
    SQLINTEGER value = i;
    bool done =
        SQLAllocHandle(SQL_HANDLE_STMT, dbc, &stmt) == SQL_SUCCESS &&
        ran(stmt, SQLPrepare(stmt, sql_text("VALUES CAST(? AS INTEGER) + 1"), SQL_NTS), i) &&
        SQLBindParameter(stmt, 1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &value, 0, NULL) == SQL_SUCCESS &&
        ran(stmt, SQLExecute(stmt), i) && SQLFetch(stmt) == SQL_SUCCESS;
    (void)SQLFreeHandle(SQL_HANDLE_STMT, stmt);
    return done;
}

/**
 * Verifies: [DESIGN] D2 3000 requests on one connection never reach the
 * server's 1024 statements (TB918): each on a handle of its own,
 * SQLPrepare and SQLExecute, freed by SQLFreeHandle; each prepared again
 * on one handle, SQLPrepare destroying the one before; each run by
 * SQLExecDirect of a parameter, its statement destroyed once run; each a
 * static cursor kept on the server under manual commit, closed by
 * SQLCloseCursor.
 */
static void statements_let_go_of_are_released(trl_test *test) {
    odbc_opened o;
    TRL_CHECK(test, odbc_open(&o));
    bool every = true;
    for (int i = 0; every && i < REQUESTS; ++i) {
        every = own_handle(o.dbc, i);
    }
    TRL_CHECK(test, every);
    SQLINTEGER value = 1;
    (void)SQLBindParameter(o.stmt, 1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &value, 0, NULL);
    for (int i = 0; every && i < REQUESTS; ++i) {
        every = ran(o.stmt, SQLPrepare(o.stmt, sql_text("VALUES CAST(? AS INTEGER)"), SQL_NTS), i) &&
                ran(o.stmt, SQLExecute(o.stmt), i) && SQLFreeStmt(o.stmt, SQL_CLOSE) == SQL_SUCCESS;
    }
    TRL_CHECK(test, every);
    for (int i = 0; every && i < REQUESTS; ++i) {
        every = ran(o.stmt, SQLExecDirect(o.stmt, sql_text("VALUES CAST(? AS INTEGER)"), SQL_NTS), i) &&
                SQLFreeStmt(o.stmt, SQL_CLOSE) == SQL_SUCCESS;
    }
    TRL_CHECK(test, every);
    (void)SQLFreeStmt(o.stmt, SQL_RESET_PARAMS);
    (void)SQLSetConnectAttr(o.dbc, SQL_ATTR_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_OFF, 0);
    (void)SQLSetStmtAttr(o.stmt, SQL_ATTR_CURSOR_SCROLLABLE, (SQLPOINTER)SQL_SCROLLABLE, 0);
    for (int i = 0; every && i < REQUESTS; ++i) {
        every = ran(o.stmt, SQLExecDirect(o.stmt, sql_text("VALUES 1, 2"), SQL_NTS), i) &&
                SQLFetchScroll(o.stmt, SQL_FETCH_LAST, 0) == SQL_SUCCESS && SQLCloseCursor(o.stmt) == SQL_SUCCESS;
    }
    TRL_CHECK(test, every);
    TRL_CHECK(test, SQLEndTran(SQL_HANDLE_DBC, o.dbc, SQL_ROLLBACK) == SQL_SUCCESS);
    (void)SQLSetConnectAttr(o.dbc, SQL_ATTR_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_ON, 0);
    odbc_close(&o);
}

int main(int argc, char **argv) {
    bool skip = false;
    if (!odbc_start("live-odbc-release", &skip)) {
        return skip ? SKIPPED : EXIT_FAILURE;
    }
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(statements_let_go_of_are_released),
    };
    int run_result = trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
    odbc_stop();
    return run_result;
}
