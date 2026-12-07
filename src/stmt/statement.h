/**
 * @file statement.h
 * @brief A prepared statement's handle, kept on the list of its
 * connection's while freeing it is to release it on the server, and the
 * cursors it opened, closed before it is deallocated.
 */
#ifndef TRL_STMT_STATEMENT_H
#define TRL_STMT_STATEMENT_H

#include "codec/arena.h"
#include "codec/fields.h"
#include "conn/conn.h"
#include "stmt/result.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief A prepared statement. */
struct trl_statement {
    trl_arena arena;
    uint32_t number;
    const trl_parameter *parameters;
    uint32_t parameter_count;
    /* A result of its columns and no row, for their names and types. */
    trl_result *columns;
    /* Of a CALL whose Prepared told tail 20: its procedure, null-ended,
       and each `?`, OUT ones too, in the order written. */
    const char *procedure_schema;
    const char *procedure_name;
    const trl_marker *markers;
    uint32_t marker_count;
    /* The connection that prepared it, while trl_statement_free() is to
       release it there, and its place in that connection's list. */
    trl_conn *conn;
    trl_statement *previous;
    trl_statement *next;
    /* The numbers of the cursors it opened that it has not closed, which
       may have closed since, closed before it is deallocated; its own. */
    uint32_t *cursors;
    size_t cursor_count;
    size_t cursor_room;
};

/** @brief Puts `statement` first on the list of `conn`'s statements, which freeing it releases on the server. */
void trl_statement_listed(trl_conn *conn, trl_statement *statement);

/** @brief Takes `statement` off `conn`'s list, as it is deallocated: freeing it then releases nothing. */
void trl_statement_off_list(trl_conn *conn, const trl_statement *statement);

/** @brief Notes that `cursor` is open, or, unless `open`, closed, to be closed before its statement is released. */
void trl_statement_cursor_noted(trl_conn *conn, trl_cursor cursor, bool open);

/**
 * @brief Lets go of `statement` as its handle is freed: if on its
 * connection's list, each cursor it opened closed and it deallocated
 * before the connection's next request; then off the list.
 */
void trl_statement_let_go(trl_statement *statement);

#endif
