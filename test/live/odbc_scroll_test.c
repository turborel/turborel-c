/**
 * @file odbc_scroll_test.c
 * @brief A static cursor scrolled by SQLFetchScroll against a live server,
 * its rows held on the client under autocommit and kept on the server,
 * moved there, under manual commit; each gives the same rowsets.
 */
#include "harness.h"
#include "odbc/odbc.h"
#include "odbc_live.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIPPED 77
/* The rows of a rowset. */
#define ROWSET 2
/* A row of the rowset not fetched. */
#define NO_KEY (-1)

/* A move of SQLFetchScroll, and the rowset it should give: what it
   returns, the rows fetched and their keys. */
typedef struct step {
    SQLLEN offset;
    SQLULEN fetched;
    SQLINTEGER keys[ROWSET];
    SQLSMALLINT orientation;
    SQLRETURN returned;
} step;

/* Moves over a rowset of two of the five rows 1 to 5, each orientation
   from before the first row, a rowset, and after the last. */
static const step steps[] = {
    {0, 2U, {1, 2}, SQL_FETCH_NEXT, SQL_SUCCESS},
    {0, 2U, {3, 4}, SQL_FETCH_NEXT, SQL_SUCCESS},
    {0, 1U, {5, NO_KEY}, SQL_FETCH_NEXT, SQL_SUCCESS},
    {0, 0U, {NO_KEY, NO_KEY}, SQL_FETCH_NEXT, SQL_NO_DATA},
    {0, 2U, {4, 5}, SQL_FETCH_PRIOR, SQL_SUCCESS},
    {0, 2U, {2, 3}, SQL_FETCH_PRIOR, SQL_SUCCESS},
    {0, 2U, {1, 2}, SQL_FETCH_PRIOR, SQL_SUCCESS},
    {0, 0U, {NO_KEY, NO_KEY}, SQL_FETCH_PRIOR, SQL_NO_DATA},
    {0, 2U, {1, 2}, SQL_FETCH_NEXT, SQL_SUCCESS},
    {0, 2U, {4, 5}, SQL_FETCH_LAST, SQL_SUCCESS},
    {0, 2U, {2, 3}, SQL_FETCH_PRIOR, SQL_SUCCESS},
    {0, 2U, {1, 2}, SQL_FETCH_PRIOR, SQL_SUCCESS},
    {0, 2U, {4, 5}, SQL_FETCH_LAST, SQL_SUCCESS},
    {-1, 1U, {5, NO_KEY}, SQL_FETCH_ABSOLUTE, SQL_SUCCESS},
    {-2, 2U, {3, 4}, SQL_FETCH_RELATIVE, SQL_SUCCESS},
    {0, 2U, {3, 4}, SQL_FETCH_RELATIVE, SQL_SUCCESS},
    {0, 0U, {NO_KEY, NO_KEY}, SQL_FETCH_ABSOLUTE, SQL_NO_DATA},
    {2, 2U, {2, 3}, SQL_FETCH_RELATIVE, SQL_SUCCESS},
    {9, 0U, {NO_KEY, NO_KEY}, SQL_FETCH_ABSOLUTE, SQL_NO_DATA},
    {0, 2U, {4, 5}, SQL_FETCH_PRIOR, SQL_SUCCESS},
    {-10, 0U, {NO_KEY, NO_KEY}, SQL_FETCH_RELATIVE, SQL_NO_DATA},
    {0, 2U, {1, 2}, SQL_FETCH_FIRST, SQL_SUCCESS},
    {-9, 0U, {NO_KEY, NO_KEY}, SQL_FETCH_ABSOLUTE, SQL_NO_DATA},
    {3, 2U, {3, 4}, SQL_FETCH_ABSOLUTE, SQL_SUCCESS},
};

/* Whether each step gives its rowset; the first that does not is told. */
static bool steps_taken(SQLHSTMT stmt) {
    SQLINTEGER keys[ROWSET] = {0, 0};
    SQLLEN lengths[ROWSET] = {0, 0};
    SQLULEN fetched = 0U;
    (void)SQLSetStmtAttr(stmt, SQL_ATTR_ROWS_FETCHED_PTR, &fetched, 0);
    (void)SQLBindCol(stmt, 1, SQL_C_SLONG, keys, 0, lengths);
    for (size_t i = 0U; i < sizeof steps / sizeof steps[0]; ++i) {
        const step *s = &steps[i];
        keys[0] = NO_KEY;
        keys[1] = NO_KEY;
        fetched = 0U;
        SQLRETURN returned = SQLFetchScroll(stmt, s->orientation, s->offset);
        bool same = returned == s->returned && (returned == SQL_NO_DATA || fetched == s->fetched);
        same = same && (returned == SQL_NO_DATA || (keys[0] == s->keys[0] && keys[1] == s->keys[1]));
        if (!same) {
            (void)fprintf(stderr, "step %zu: returned %d, fetched %lu, keys %d %d\n", i, (int)returned,
                          (unsigned long)fetched, (int)keys[0], (int)keys[1]);
            return false;
        }
    }
    return true;
}

/* Runs the steps over the static cursor of a query, by SQLExecDirect if
   `direct` else SQLPrepare and SQLExecute; whether each gave its rowset
   and the cursor was kept on the server if `on_server`. */
static bool scrolled(SQLHSTMT stmt, bool direct, bool on_server) {
    (void)SQLSetStmtAttr(stmt, SQL_ATTR_CURSOR_SCROLLABLE, (SQLPOINTER)SQL_SCROLLABLE, 0);
    (void)SQLSetStmtAttr(stmt, SQL_ATTR_ROW_ARRAY_SIZE, (SQLPOINTER)ROWSET, 0);
    SQLCHAR *sql = sql_text("SELECT K FROM SCROLLED ORDER BY K");
    SQLRETURN ran = SQL_ERROR;
    if (direct) {
        ran = SQLExecDirect(stmt, sql, SQL_NTS);
    } else if (SQLPrepare(stmt, sql, SQL_NTS) == SQL_SUCCESS) {
        ran = SQLExecute(stmt);
    }
    const trl_odbc_stmt *inside = trl_odbc_stmt_of(stmt);
    bool taken = ran == SQL_SUCCESS && (inside->scrolled != NULL) == on_server && steps_taken(stmt);
    (void)SQLFreeStmt(stmt, SQL_UNBIND);
    (void)SQLSetStmtAttr(stmt, SQL_ATTR_ROWS_FETCHED_PTR, NULL, 0);
    return SQLCloseCursor(stmt) == SQL_SUCCESS && taken;
}

/**
 * Verifies: [DESIGN] D2 SQLFetchScroll moves a static cursor (SQL_ATTR_
 * CURSOR_SCROLLABLE) by NEXT, PRIOR, FIRST, LAST, ABSOLUTE and RELATIVE,
 * a rowset at a time, from before the first row, a rowset and after the
 * last: held on the client under autocommit, and under manual commit the
 * server's scrollable cursor moved there [PROTOCOL Fetch 'F'], each giving
 * the same rowsets; a commit closes the server's.
 */
static void a_static_cursor_scrolls_on_the_server(trl_test *test) {
    odbc_opened o;
    TRL_CHECK(test, odbc_open(&o));
    TRL_CHECK(test, odbc_run(o.stmt, "CREATE TABLE SCROLLED (K INTEGER)") &&
                        odbc_run(o.stmt, "INSERT INTO SCROLLED VALUES (1), (2), (3), (4), (5)"));
    TRL_CHECK(test, scrolled(o.stmt, true, false));
    (void)SQLSetConnectAttr(o.dbc, SQL_ATTR_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_OFF, 0);
    TRL_CHECK(test, scrolled(o.stmt, true, true) && scrolled(o.stmt, false, true));
    TRL_CHECK(test, SQLExecute(o.stmt) == SQL_SUCCESS && SQLFetchScroll(o.stmt, SQL_FETCH_LAST, 0) == SQL_SUCCESS);
    TRL_CHECK(test, SQLEndTran(SQL_HANDLE_DBC, o.dbc, SQL_COMMIT) == SQL_SUCCESS);
    TRL_CHECK(test, SQLFetchScroll(o.stmt, SQL_FETCH_FIRST, 0) == SQL_ERROR);
    TRL_CHECK(test, strcmp(odbc_state(SQL_HANDLE_STMT, o.stmt, NULL), "24000") == 0);
    TRL_CHECK(test, SQLExecute(o.stmt) == SQL_SUCCESS && SQLCloseCursor(o.stmt) == SQL_SUCCESS);
    (void)SQLSetConnectAttr(o.dbc, SQL_ATTR_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_ON, 0);
    TRL_CHECK(test, odbc_run(o.stmt, "DROP TABLE SCROLLED CASCADE"));
    odbc_close(&o);
}

/**
 * Verifies: [DESIGN] D2 SQLSetPos positions a cursor to a row of its
 * rowset, which SQLGetData then reads, held or on the server; any other
 * operation, or a row out of the rowset, is refused; SQLGetInfo tells a
 * static cursor's orientations, positioning and blocks read by SQLGetData,
 * and that SQLEndTran closes cursors, as it closes a forward one.
 */
static void set_pos_positions_within_the_rowset(trl_test *test) {
    odbc_opened o;
    TRL_CHECK(test, odbc_open(&o));
    TRL_CHECK(test, odbc_run(o.stmt, "CREATE TABLE POSITIONED (K INTEGER)") &&
                        odbc_run(o.stmt, "INSERT INTO POSITIONED VALUES (1), (2), (3)"));
    for (int manual = 0; manual <= 1; ++manual) {
        SQLPOINTER commit = manual != 0 ? (SQLPOINTER)SQL_AUTOCOMMIT_OFF : (SQLPOINTER)SQL_AUTOCOMMIT_ON;
        (void)SQLSetConnectAttr(o.dbc, SQL_ATTR_AUTOCOMMIT, commit, 0);
        (void)SQLSetStmtAttr(o.stmt, SQL_ATTR_CURSOR_SCROLLABLE, (SQLPOINTER)SQL_SCROLLABLE, 0);
        (void)SQLSetStmtAttr(o.stmt, SQL_ATTR_ROW_ARRAY_SIZE, (SQLPOINTER)ROWSET, 0);
        TRL_CHECK(test, SQLExecDirect(o.stmt, sql_text("SELECT K FROM POSITIONED ORDER BY K"), SQL_NTS) == SQL_SUCCESS);
        TRL_CHECK(test, SQLSetPos(o.stmt, 1, SQL_POSITION, SQL_LOCK_NO_CHANGE) == SQL_ERROR);
        TRL_CHECK(test, SQLFetchScroll(o.stmt, SQL_FETCH_ABSOLUTE, 2) == SQL_SUCCESS);
        SQLINTEGER key = 0;
        TRL_CHECK(test, SQLSetPos(o.stmt, 2, SQL_POSITION, SQL_LOCK_NO_CHANGE) == SQL_SUCCESS);
        TRL_CHECK(test, SQLGetData(o.stmt, 1, SQL_C_SLONG, &key, 0, NULL) == SQL_SUCCESS && key == 3);
        TRL_CHECK(test, SQLSetPos(o.stmt, 3, SQL_POSITION, SQL_LOCK_NO_CHANGE) == SQL_ERROR &&
                            strcmp(odbc_state(SQL_HANDLE_STMT, o.stmt, NULL), "HY107") == 0);
        TRL_CHECK(test, SQLSetPos(o.stmt, 1, SQL_REFRESH, SQL_LOCK_NO_CHANGE) == SQL_ERROR &&
                            strcmp(odbc_state(SQL_HANDLE_STMT, o.stmt, NULL), "HYC00") == 0);
        TRL_CHECK(test, SQLSetPos(o.stmt, 1, SQL_POSITION, SQL_LOCK_NO_CHANGE) == SQL_SUCCESS);
        TRL_CHECK(test, SQLGetData(o.stmt, 1, SQL_C_SLONG, &key, 0, NULL) == SQL_SUCCESS && key == 2);
        TRL_CHECK(test, SQLCloseCursor(o.stmt) == SQL_SUCCESS);
    }
    SQLUINTEGER told = 0U;
    TRL_CHECK(test, SQLGetInfo(o.dbc, SQL_STATIC_CURSOR_ATTRIBUTES1, &told, 0, NULL) == SQL_SUCCESS);
    TRL_CHECK(test, told == (SQL_CA1_NEXT | SQL_CA1_ABSOLUTE | SQL_CA1_RELATIVE | SQL_CA1_POS_POSITION));
    TRL_CHECK(test, SQLGetInfo(o.dbc, SQL_POS_OPERATIONS, &told, 0, NULL) == SQL_SUCCESS && told == SQL_POS_POSITION);
    TRL_CHECK(test,
              SQLGetInfo(o.dbc, SQL_GETDATA_EXTENSIONS, &told, 0, NULL) == SQL_SUCCESS && (told & SQL_GD_BLOCK) != 0U);
    TRL_CHECK(test, SQLGetInfo(o.dbc, SQL_SCROLL_OPTIONS, &told, 0, NULL) == SQL_SUCCESS &&
                        told == (SQL_SO_FORWARD_ONLY | SQL_SO_STATIC));
    SQLUSMALLINT behavior = 0U;
    TRL_CHECK(test, SQLGetInfo(o.dbc, SQL_CURSOR_COMMIT_BEHAVIOR, &behavior, 0, NULL) == SQL_SUCCESS &&
                        behavior == SQL_CB_CLOSE);
    (void)SQLSetStmtAttr(o.stmt, SQL_ATTR_CURSOR_TYPE, (SQLPOINTER)SQL_CURSOR_FORWARD_ONLY, 0);
    TRL_CHECK(test, SQLExecDirect(o.stmt, sql_text("SELECT K FROM POSITIONED"), SQL_NTS) == SQL_SUCCESS);
    TRL_CHECK(test, SQLEndTran(SQL_HANDLE_DBC, o.dbc, SQL_ROLLBACK) == SQL_SUCCESS && SQLFetch(o.stmt) == SQL_ERROR);
    (void)SQLSetConnectAttr(o.dbc, SQL_ATTR_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_ON, 0);
    TRL_CHECK(test, odbc_run(o.stmt, "DROP TABLE POSITIONED CASCADE"));
    odbc_close(&o);
}

int main(int argc, char **argv) {
    bool skip = false;
    if (!odbc_start("live-odbc-scroll", &skip)) {
        return skip ? SKIPPED : EXIT_FAILURE;
    }
    static const trl_test_case cases[] = {
        TRL_TEST_CASE(a_static_cursor_scrolls_on_the_server),
        TRL_TEST_CASE(set_pos_positions_within_the_rowset),
    };
    int run_result = trl_test_main(argc, argv, cases, TRL_TEST_COUNT(cases));
    odbc_stop();
    return run_result;
}
