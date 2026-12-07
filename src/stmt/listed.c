/**
 * @file listed.c
 * @brief The handles of a connection's statements that freeing releases on
 * the server: each cursor a statement opened closed, then the statement
 * deallocated, before the connection's next request
 * [PROTOCOL Deallocate 'D'] [CLIENT Prepared statements].
 */
#include "conn/conn.h"
#include "memory.h"
#include "stmt/statement.h"
#include "stmt/stmt.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/* The room of a statement's first list of cursors, and how much each room
   grows on the one before. */
#define TRL_CURSORS_FIRST 1U
#define TRL_CURSORS_GROWTH 2U

/* Puts `statement` first in the list of `conn`'s statements to release. */
void trl_statement_listed(trl_conn *conn, trl_statement *statement) {
    statement->conn = conn;
    statement->next = conn->statements;
    if (conn->statements != NULL) {
        conn->statements->previous = statement;
    }
    conn->statements = statement;
}

/* Takes `statement` off its connection's list, if it is on one. */
static void unlisted(trl_statement *statement) {
    trl_conn *conn = statement->conn;
    if (conn == NULL) {
        return;
    }
    if (statement->previous != NULL) {
        statement->previous->next = statement->next;
    } else {
        conn->statements = statement->next;
    }
    if (statement->next != NULL) {
        statement->next->previous = statement->previous;
    }
    statement->conn = NULL;
    statement->previous = NULL;
    statement->next = NULL;
}

/* The handle `statement` on `conn`'s list, or null if it is on none. */
static trl_statement *on_list(trl_conn *conn, const trl_statement *statement) {
    for (trl_statement *at = conn->statements; at != NULL; at = at->next) {
        if (at == statement) {
            return at;
        }
    }
    return NULL;
}

/* Takes the handle `statement`, of `conn`, off the list, as it is
   deallocated or its session renewed: freeing it releases nothing. */
void trl_statement_off_list(trl_conn *conn, const trl_statement *statement) {
    trl_statement *listed_one = on_list(conn, statement);
    if (listed_one != NULL) {
        unlisted(listed_one);
    }
}

/* Notes that `cursor` of `statement` is open, or, unless `open`, that it is
   closed. A cursor a transaction's end closed stays noted, its Close as it
   is let go of failing as of one not open. */
void trl_statement_cursor_noted(trl_conn *conn, trl_cursor cursor, bool open) {
    trl_statement *s = on_list(conn, cursor.statement);
    if (s == NULL) {
        return;
    }
    size_t at = 0U;
    while (at < s->cursor_count && s->cursors[at] != cursor.number) {
        ++at;
    }
    if (!open) {
        if (at < s->cursor_count) {
            s->cursors[at] = s->cursors[--s->cursor_count];
        }
        return;
    }
    if (at < s->cursor_count) {
        return;
    }
    if (s->cursor_count == s->cursor_room) {
        size_t room = s->cursor_room == 0U ? TRL_CURSORS_FIRST : s->cursor_room * TRL_CURSORS_GROWTH;
        uint32_t *grown = trl_realloc(s->cursors, room * sizeof *grown);
        if (grown == NULL) {
            return;
        }
        s->cursors = grown;
        s->cursor_room = room;
    }
    s->cursors[s->cursor_count++] = cursor.number;
}

void trl_statements_let_go(trl_conn *conn) {
    while (conn->statements != NULL) {
        unlisted(conn->statements);
    }
    conn->released_count = 0U;
}

void trl_statement_let_go(trl_statement *statement) {
    if (statement->conn != NULL && !trl_conn_is_lost(statement->conn)) {
        /* Each cursor it opened closed first, as a statement whose cursor
           is open is not deallocated [PROTOCOL Deallocate 'D']. */
        for (size_t i = 0U; i < statement->cursor_count; ++i) {
            trl_release close = {statement->number, statement->cursors[i], true};
            (void)trl_conn_release(statement->conn, close);
        }
        trl_release deallocate = {statement->number, 0U, false};
        (void)trl_conn_release(statement->conn, deallocate);
    }
    unlisted(statement);
    free(statement->cursors);
    statement->cursors = NULL;
    statement->cursor_count = 0U;
}
