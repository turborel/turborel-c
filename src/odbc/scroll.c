/**
 * @file scroll.c
 * @brief A scrollable cursor kept on the server (RULES.md D2): under
 * manual commit, with `scroll` granted, a static cursor of a query is the
 * server's scrollable cursor, and SQLFetchScroll moves it a rowset at a
 * time by the orientation that reaches the rowset ODBC asks for
 * [PROTOCOL Fetch 'F'], so its rows are read as they are reached. The
 * cursor closes as its transaction ends, as the server's does.
 */
#include "odbc/odbc.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Where a rowset fetched leaves the cursor when it finds no row: before
   the first row or after the last. */
typedef enum beyond {
    BEYOND_BEFORE = 0,
    BEYOND_AFTER = 1,
} beyond;

/* A move asked of the server: its orientation and J, the first row of the
   rowset it reaches if known (0 if not), and where none leaves the cursor. */
typedef struct server_move {
    trl_orientation orientation;
    int64_t j;
    long long start;
    beyond none;
} server_move;

/* The rows of a rowset. */
static long long rowset_size(const trl_odbc_stmt *stmt) {
    return stmt->ard->array_size == 0U ? 1 : (long long)stmt->ard->array_size;
}

bool trl_odbc_scroll_may(const trl_odbc_stmt *stmt) {
    trl_conn *conn = stmt->dbc->conn;
    return stmt->cursor_type == SQL_CURSOR_STATIC && stmt->max_rows == 0U && !stmt->dbc->autocommit && conn != NULL &&
           trl_conn_granted(conn, TRL_CAPABILITY_SCROLL);
}

SQLRETURN trl_odbc_scroll_open(trl_odbc_stmt *stmt, trl_statement *statement, const trl_params *params, bool owned) {
    trl_cursor cursor = {statement, 0U};
    trl_result *result = NULL;
    /* The first row read as the cursor opens is fetched again by the first
       move, which is absolute, as every move from before the first row is. */
    trl_status opened = trl_cursor_open_scrollable(stmt->dbc->conn, cursor, params, 1U, &result);
    if (opened == TRL_NO_MEMORY) {
        return trl_odbc_no_memory(&stmt->diag);
    }
    if (opened != TRL_OK) {
        return trl_odbc_run_failed(stmt);
    }
    stmt->result = result;
    stmt->scrolled = statement;
    stmt->scrolled_owned = owned;
    stmt->scroll_start = 0;
    stmt->scroll_d = 0;
    stmt->fetched = false;
    stmt->row_count = -1;
    return trl_odbc_warned(&stmt->diag, stmt->dbc->conn);
}

/* Gives up the server's cursor, sending Close if `closing`: not of one
   its transaction's end closed already. */
static void given_up(trl_odbc_stmt *stmt, bool closing) {
    if (stmt->scrolled == NULL) {
        return;
    }
    trl_conn *conn = stmt->dbc->conn;
    bool open = conn != NULL && !trl_conn_is_lost(conn);
    if (open && closing) {
        trl_cursor cursor = {stmt->scrolled, 0U};
        (void)trl_cursor_close(conn, cursor);
    }
    if (stmt->scrolled_owned) {
        if (open) {
            (void)trl_deallocate(conn, stmt->scrolled);
        }
        trl_statement_free(stmt->scrolled);
    }
    stmt->scrolled = NULL;
    stmt->scrolled_owned = false;
}

void trl_odbc_scroll_close(trl_odbc_stmt *stmt) {
    given_up(stmt, true);
}

void trl_odbc_transaction_ended(trl_odbc_dbc *dbc) {
    /* Every cursor closes, as SQL_CB_CLOSE says; one on the server was
       closed there by the transaction's end, which closes every cursor
       opened in it, so no Close is sent (Turborel's RULES.md D3680). */
    for (trl_odbc_stmt *stmt = dbc->statements; stmt != NULL; stmt = stmt->next) {
        given_up(stmt, false);
        trl_odbc_close_cursor(stmt);
    }
}

/* Leaves the cursor where a move that found no row left it. */
static SQLRETURN found_none(trl_odbc_stmt *stmt, beyond where) {
    stmt->fetched = where == BEYOND_AFTER;
    stmt->rowset_rows = 0U;
    stmt->scroll_start = 0;
    stmt->scroll_d = 0;
    return SQL_NO_DATA;
}

/* Asks the server for the rowset `move` reaches: SQL_NO_DATA, the cursor
   beyond the rows, if it finds none; `*none` says whether it did. */
static SQLRETURN asked(trl_odbc_stmt *stmt, server_move move, bool *none) {
    trl_cursor cursor = {stmt->scrolled, 0U};
    trl_move by = {move.orientation, move.j};
    trl_result *result = NULL;
    trl_status fetched = trl_cursor_fetch_scrolled(stmt->dbc->conn, cursor, by, (uint32_t)rowset_size(stmt), &result);
    *none = false;
    if (fetched == TRL_NO_MEMORY) {
        return trl_odbc_no_memory(&stmt->diag);
    }
    if (fetched != TRL_OK) {
        return trl_odbc_failed(&stmt->diag, trl_conn_failure(stmt->dbc->conn));
    }
    size_t count = trl_result_row_count(result);
    bool more = trl_result_more(result);
    trl_result_free(stmt->result);
    stmt->result = result;
    if (count == 0U) {
        *none = true;
        return found_none(stmt, move.none);
    }
    stmt->scroll_start = move.start;
    stmt->scroll_d = more ? (long long)count - 1 : (long long)count;
    return trl_odbc_rowset_fetch(stmt, 0U);
}

/* Asks for `move`, and for the first rowset if it finds none and
   `then_first`. */
static SQLRETURN asked_or_first(trl_odbc_stmt *stmt, server_move move, bool then_first) {
    bool none = false;
    SQLRETURN got = asked(stmt, move, &none);
    if (none && then_first) {
        server_move first = {TRL_FETCH_FIRST, 0, 1, BEYOND_AFTER};
        got = asked(stmt, first, &none);
    }
    return got;
}

/* A move of `rows` from the rowset's first row, relative to where the
   server's cursor is. */
static server_move relative(const trl_odbc_stmt *stmt, long long rows, beyond none) {
    long long start = stmt->scroll_start > 0 ? stmt->scroll_start + rows : 0;
    server_move move = {TRL_FETCH_RELATIVE, (int64_t)(rows - stmt->scroll_d), start, none};
    return move;
}

/* PRIOR from a rowset whose first row's number is not known: whether a
   row is before it tells whether the rowset is the first. */
static SQLRETURN prior_unknown(trl_odbc_stmt *stmt) {
    trl_cursor cursor = {stmt->scrolled, 0U};
    trl_move back = {TRL_FETCH_RELATIVE, (int64_t)(-1 - stmt->scroll_d)};
    trl_result *result = NULL;
    if (trl_cursor_fetch_scrolled(stmt->dbc->conn, cursor, back, 1U, &result) != TRL_OK) {
        return trl_odbc_failed(&stmt->diag, trl_conn_failure(stmt->dbc->conn));
    }
    size_t count = trl_result_row_count(result);
    trl_result_free(result);
    if (count == 0U) {
        return found_none(stmt, BEYOND_BEFORE);
    }
    /* The server's cursor is on the row before the rowset. */
    stmt->scroll_d = -1;
    return asked_or_first(stmt, relative(stmt, -rowset_size(stmt), BEYOND_BEFORE), true);
}

/* LAST: the last rowset, or the first if the rows are fewer than one. */
static SQLRETURN last(trl_odbc_stmt *stmt) {
    server_move move = {TRL_FETCH_ABSOLUTE, (int64_t)-rowset_size(stmt), 0, BEYOND_AFTER};
    return asked_or_first(stmt, move, true);
}

/* NEXT, and PRIOR. */
static SQLRETURN stepped(trl_odbc_stmt *stmt, bool forward) {
    long long size = rowset_size(stmt);
    bool after = stmt->fetched && stmt->rowset_rows == 0U;
    if (!stmt->fetched) {
        server_move first = {TRL_FETCH_FIRST, 0, 1, BEYOND_AFTER};
        return forward ? asked_or_first(stmt, first, false) : found_none(stmt, BEYOND_BEFORE);
    }
    if (forward) {
        return after ? SQL_NO_DATA : asked_or_first(stmt, relative(stmt, size, BEYOND_AFTER), false);
    }
    if (after) {
        return last(stmt);
    }
    if (stmt->scroll_start == 0) {
        return prior_unknown(stmt);
    }
    if (stmt->scroll_start == 1) {
        return found_none(stmt, BEYOND_BEFORE);
    }
    return asked_or_first(stmt, relative(stmt, -size, BEYOND_BEFORE), true);
}

/* ABSOLUTE n: the nth row, or from the last if negative. */
static SQLRETURN absolute(trl_odbc_stmt *stmt, SQLLEN n) {
    if (n == 0) {
        return found_none(stmt, BEYOND_BEFORE);
    }
    server_move move = {TRL_FETCH_ABSOLUTE, (int64_t)n, n > 0 ? (long long)n : 0, n > 0 ? BEYOND_AFTER : BEYOND_BEFORE};
    return asked_or_first(stmt, move, false);
}

/* RELATIVE r: r rows on from the rowset's first row, or back. */
static SQLRETURN moved_by(trl_odbc_stmt *stmt, SQLLEN r) {
    if (!stmt->fetched) {
        return r >= 1 ? absolute(stmt, r) : found_none(stmt, BEYOND_BEFORE);
    }
    if (stmt->scroll_start > 0 && stmt->scroll_start + r < 1) {
        return found_none(stmt, BEYOND_BEFORE);
    }
    return asked_or_first(stmt, relative(stmt, (long long)r, r > 0 ? BEYOND_AFTER : BEYOND_BEFORE), false);
}

SQLRETURN trl_odbc_scroll_fetch(trl_odbc_stmt *stmt, SQLSMALLINT orientation, SQLLEN offset) {
    switch (orientation) {
    case SQL_FETCH_NEXT:
        return stepped(stmt, true);
    case SQL_FETCH_PRIOR:
        return stepped(stmt, false);
    case SQL_FETCH_FIRST: {
        server_move first = {TRL_FETCH_FIRST, 0, 1, BEYOND_AFTER};
        return asked_or_first(stmt, first, false);
    }
    case SQL_FETCH_LAST:
        return last(stmt);
    case SQL_FETCH_ABSOLUTE:
        return absolute(stmt, offset);
    default:
        return moved_by(stmt, offset);
    }
}
