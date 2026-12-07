/**
 * @file prepared.c
 * @brief Prepared statements [CLIENT Prepared statements]: Prepare
 * [PROTOCOL Prepare 'P'], Execute [PROTOCOL Execute 'E'] of all rows or of
 * a cursor, Fetch [PROTOCOL Fetch 'F'], Close [PROTOCOL Close 'C'],
 * Describe [PROTOCOL Describe 'Y'] and Deallocate
 * [PROTOCOL Deallocate 'D'].
 */
#include "codec/arena.h"
#include "codec/buffer.h"
#include "codec/error.h"
#include "codec/fields.h"
#include "codec/kinds.h"
#include "codec/replies.h"
#include "codec/requests.h"
#include "conn/conn.h"
#include "data/params.h"
#include "failure.h"
#include "memory.h"
#include "stmt/result.h"
#include "stmt/stmt.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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
};

/* Puts `statement` first in the list of `conn`'s statements to release. */
static void listed(trl_conn *conn, trl_statement *statement) {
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

/* Takes the handle `statement`, of `conn`, off the list, as it is
   deallocated or its session renewed: freeing it releases nothing. */
static void let_go(trl_conn *conn, const trl_statement *statement) {
    for (trl_statement *at = conn->statements; at != NULL; at = at->next) {
        if (at == statement) {
            unlisted(at);
            return;
        }
    }
}

void trl_statements_let_go(trl_conn *conn) {
    while (conn->statements != NULL) {
        unlisted(conn->statements);
    }
    conn->released_count = 0U;
}

/* A copy of `text` in `arena`, null-ended; null if memory cannot be had. */
static const char *text_kept(trl_arena *arena, trl_slice text) {
    char *copy = trl_arena_alloc(arena, text.length + 1U, 1U);
    if (copy != NULL) {
        if (text.length > 0U) {
            memcpy(copy, text.bytes, text.length);
        }
        copy[text.length] = '\0';
    }
    return copy;
}

/* Keeps what tail 20 told of a CALL; whether memory could be had. */
static bool called_kept(trl_statement *statement, const trl_reply *reply) {
    if (!reply->as.prepared.called) {
        return true;
    }
    statement->procedure_schema = text_kept(&statement->arena, reply->as.prepared.procedure_schema);
    statement->procedure_name = text_kept(&statement->arena, reply->as.prepared.procedure_name);
    statement->markers = reply->as.prepared.markers;
    statement->marker_count = reply->as.prepared.marker_count;
    return statement->procedure_schema != NULL && statement->procedure_name != NULL;
}

/* Reads Prepared into a new statement. */
static bool read_prepared(trl_conn *conn, trl_statement **out) {
    trl_statement *statement = trl_calloc(1U, sizeof *statement);
    trl_result *columns = trl_result_make();
    if (statement == NULL || columns == NULL) {
        free(statement);
        trl_result_free(columns);
        trl_failure_no_memory(&conn->failure);
        return false;
    }
    trl_arena_init(&statement->arena);
    statement->columns = columns;
    conn->keep = &columns->arena;
    trl_reply reply;
    bool received = trl_conn_receive(conn, &reply);
    conn->keep = NULL;
    bool made = false;
    if (received && reply.kind == TRL_KIND_PREPARED) {
        statement->number = reply.as.prepared.statement;
        statement->parameters = reply.as.prepared.parameters;
        statement->parameter_count = reply.as.prepared.parameter_count;
        made = trl_result_take_columns(columns, reply.as.prepared.columns, reply.as.prepared.column_count) &&
               called_kept(statement, &reply);
        if (!made) {
            trl_failure_no_memory(&conn->failure);
        }
    } else if (received && reply.kind == TRL_KIND_ERROR) {
        trl_conn_failed_by(conn, &reply.as.error);
    } else if (received) {
        trl_conn_lose_by(conn, "the server sent no Prepared");
    }
    if (!made) {
        trl_statement_free(statement);
        return false;
    }
    *out = statement;
    return true;
}

trl_status trl_prepare(trl_conn *conn, const char *sql, trl_statement **out) {
    if (out == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (conn == NULL || sql == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    uint32_t number = conn->next_statement++;
    trl_slice text = {(const uint8_t *)sql, strlen(sql)};
    trl_codec_error error = {0, "", ""};
    if (!trl_encode_prepare(&conn->out, number, text, &error)) {
        (void)trl_conn_codec_failed(conn, &error);
        return TRL_FAILED;
    }
    if (!trl_conn_send(conn) || !read_prepared(conn, out)) {
        return TRL_FAILED;
    }
    listed(conn, *out);
    return TRL_OK;
}

bool trl_execute_encode(const trl_conn *conn, const trl_statement *statement, const trl_params *params, bool ends,
                        trl_encoding to) {
    trl_execute_request execute;
    memset(&execute, 0, sizeof execute);
    execute.statement = statement->number;
    execute.values = trl_params_values(params);
    execute.value_count = trl_params_count(params);
    execute.ends = ends;
    execute.attribute_count = trl_conn_query_attributes(conn, &execute.attributes);
    return trl_encode_execute(to.out, &execute, to.error);
}

uint32_t trl_statement_number(const trl_statement *statement) {
    return statement->number;
}

uint32_t trl_statements_prepared(const trl_conn *conn) {
    return conn->next_statement;
}

void trl_statements_gone(trl_conn *conn) {
    trl_statements_let_go(conn);
    conn->next_statement = 0U;
}

/* How an Execute opens its cursor: of `rows` at most (0 for all), ending
   its transaction if `ends`, scrollable if `scroll`. */
typedef struct opening {
    uint32_t rows;
    bool ends;
    bool scroll;
} opening;

/* Sends Execute of `statement`'s cursor `number`, opened as `how` says. */
static bool send_execute(trl_conn *conn, trl_cursor cursor, const trl_params *params, opening how) {
    trl_execute_request execute;
    memset(&execute, 0, sizeof execute);
    execute.statement = cursor.statement->number;
    execute.cursor = cursor.number;
    execute.values = trl_params_values(params);
    execute.value_count = trl_params_count(params);
    execute.rows = how.rows;
    execute.ends = how.ends;
    execute.scroll = how.scroll;
    execute.attribute_count = trl_conn_query_attributes(conn, &execute.attributes);
    trl_codec_error error = {0, "", ""};
    if (!trl_encode_execute(&conn->out, &execute, &error)) {
        return trl_conn_codec_failed(conn, &error);
    }
    return trl_conn_send(conn);
}

/* Reads a statement's completion into `result`. */
static bool read_completion(trl_conn *conn, trl_result *result) {
    trl_reply reply;
    if (!trl_conn_receive(conn, &reply)) {
        return false;
    }
    if (reply.kind == TRL_KIND_COMPLETE) {
        trl_result_complete(result, &reply.as.complete);
        return true;
    }
    if (reply.kind == TRL_KIND_ERROR) {
        trl_conn_failed_by(conn, &reply.as.error);
        return false;
    }
    trl_conn_lose_by(conn, "the server sent no completion");
    return false;
}

/* Reads an Execute's or a Fetch's replies into a new result: its rows, of
   the statement's columns, or its completion of a statement of none. */
static trl_status read_result(trl_conn *conn, const trl_statement *statement, bool rows_alone, trl_result **out) {
    trl_result *result = trl_result_make();
    if (result == NULL) {
        trl_failure_no_memory(&conn->failure);
        return TRL_FAILED;
    }
    bool read = false;
    conn->keep = &result->arena;
    if (!rows_alone && statement->columns->column_count == 0U) {
        read = read_completion(conn, result);
    } else if (trl_result_set_columns(result, statement->columns->columns, statement->columns->column_count)) {
        read = trl_read_rows(conn, result);
    } else {
        trl_failure_no_memory(&conn->failure);
    }
    conn->keep = NULL;
    if (!read) {
        trl_result_free(result);
        return TRL_FAILED;
    }
    *out = result;
    return TRL_OK;
}

/* Whether the arguments of a cursor's call are whole. */
static bool cursor_given(const trl_conn *conn, trl_cursor cursor, trl_result **out) {
    if (out != NULL) {
        *out = NULL;
    }
    return conn != NULL && cursor.statement != NULL && out != NULL;
}

trl_status trl_execute_read(trl_conn *conn, const trl_statement *statement, trl_result **out) {
    *out = NULL;
    return read_result(conn, statement, false, out);
}

trl_status trl_execute(trl_conn *conn, const trl_statement *statement, const trl_params *params, trl_result **out) {
    trl_cursor cursor = {statement, 0U};
    if (!cursor_given(conn, cursor, out)) {
        return TRL_INVALID_ARGUMENT;
    }
    opening how = {0U, conn->autocommit, false};
    if (!send_execute(conn, cursor, params, how)) {
        return TRL_FAILED;
    }
    return read_result(conn, statement, false, out);
}

/* Opens a cursor, scrollable if `scroll`, with `scroll` granted. */
static trl_status cursor_opened(trl_conn *conn, trl_cursor cursor, const trl_params *params, opening how,
                                trl_result **out) {
    if (!cursor_given(conn, cursor, out)) {
        return TRL_INVALID_ARGUMENT;
    }
    if (!trl_conn_needs(conn, cursor.number == 0U, TRL_CAPABILITY_CURSORS) ||
        !trl_conn_needs(conn, !how.scroll, TRL_CAPABILITY_SCROLL)) {
        return TRL_FAILED;
    }
    how.ends = conn->autocommit && trl_conn_granted(conn, TRL_CAPABILITY_FETCH_ENDS);
    if (!send_execute(conn, cursor, params, how)) {
        return TRL_FAILED;
    }
    return read_result(conn, cursor.statement, true, out);
}

trl_status trl_cursor_open(trl_conn *conn, trl_cursor cursor, const trl_params *params, uint32_t rows,
                           trl_result **out) {
    opening how = {rows, false, false};
    return cursor_opened(conn, cursor, params, how, out);
}

trl_status trl_cursor_open_scrollable(trl_conn *conn, trl_cursor cursor, const trl_params *params, uint32_t rows,
                                      trl_result **out) {
    opening how = {rows, false, true};
    return cursor_opened(conn, cursor, params, how, out);
}

trl_status trl_cursor_fetch_scrolled(trl_conn *conn, trl_cursor cursor, trl_move move, uint32_t rows,
                                     trl_result **out) {
    if (!cursor_given(conn, cursor, out) || move.orientation < TRL_FETCH_NEXT ||
        move.orientation > TRL_FETCH_RELATIVE) {
        return TRL_INVALID_ARGUMENT;
    }
    if (!trl_conn_needs(conn, cursor.number == 0U, TRL_CAPABILITY_CURSORS) ||
        !trl_conn_needs(conn, move.orientation == TRL_FETCH_NEXT, TRL_CAPABILITY_SCROLL)) {
        return TRL_FAILED;
    }
    trl_fetch_request fetch = {cursor.statement->number, rows, cursor.number, move.orientation, move.offset};
    trl_codec_error error = {0, "", ""};
    if (!trl_encode_fetch(&conn->out, &fetch, &error)) {
        (void)trl_conn_codec_failed(conn, &error);
        return TRL_FAILED;
    }
    return trl_conn_send(conn) ? read_result(conn, cursor.statement, true, out) : TRL_FAILED;
}

trl_status trl_cursor_fetch(trl_conn *conn, trl_cursor cursor, uint32_t rows, trl_result **out) {
    trl_move next = {TRL_FETCH_NEXT, 0};
    return trl_cursor_fetch_scrolled(conn, cursor, next, rows, out);
}

trl_status trl_cursor_close(trl_conn *conn, trl_cursor cursor) {
    if (conn == NULL || cursor.statement == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    if (!trl_conn_needs(conn, cursor.number == 0U, TRL_CAPABILITY_CURSORS)) {
        return TRL_FAILED;
    }
    trl_codec_error error = {0, "", ""};
    if (!trl_encode_close(&conn->out, cursor.statement->number, cursor.number, &error)) {
        (void)trl_conn_codec_failed(conn, &error);
        return TRL_FAILED;
    }
    return trl_conn_send(conn) && trl_conn_completion(conn) ? TRL_OK : TRL_FAILED;
}

/* Sends Describe of a statement, `what`, or of one of its cursors. */
static bool send_describe(trl_conn *conn, uint8_t what, trl_cursor cursor) {
    if (!trl_conn_needs(conn, false, TRL_CAPABILITY_DESCRIBE)) {
        return false;
    }
    trl_codec_error error = {0, "", ""};
    if (!trl_encode_describe(&conn->out, what, cursor.statement->number, cursor.number, &error)) {
        return trl_conn_codec_failed(conn, &error);
    }
    return trl_conn_send(conn);
}

trl_status trl_describe(trl_conn *conn, const trl_statement *statement, trl_statement **out) {
    if (out != NULL) {
        *out = NULL;
    }
    if (conn == NULL || statement == NULL || out == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    trl_cursor whole = {statement, 0U};
    return send_describe(conn, TRL_DESCRIBE_STATEMENT, whole) && read_prepared(conn, out) ? TRL_OK : TRL_FAILED;
}

/* Reads Description into a new result of its columns and no row. */
static trl_status read_description(trl_conn *conn, trl_result **out) {
    trl_result *result = trl_result_make();
    if (result == NULL) {
        trl_failure_no_memory(&conn->failure);
        return TRL_FAILED;
    }
    conn->keep = &result->arena;
    trl_reply reply;
    /* A Describe of a cursor is answered by its Description alone. */
    bool received = trl_conn_receive_one(conn, &reply);
    conn->keep = NULL;
    bool made = false;
    if (received && reply.kind == TRL_KIND_DESCRIPTION) {
        made = trl_result_take_columns(result, reply.as.description.columns, reply.as.description.count);
        if (!made) {
            trl_failure_no_memory(&conn->failure);
        }
    } else if (received && reply.kind == TRL_KIND_ERROR) {
        trl_conn_failed_by(conn, &reply.as.error);
    } else if (received) {
        trl_conn_lose_by(conn, "the server sent no Description");
    }
    if (!made) {
        trl_result_free(result);
        return TRL_FAILED;
    }
    *out = result;
    return TRL_OK;
}

trl_status trl_describe_cursor(trl_conn *conn, trl_cursor cursor, trl_result **out) {
    if (!cursor_given(conn, cursor, out)) {
        return TRL_INVALID_ARGUMENT;
    }
    return send_describe(conn, TRL_DESCRIBE_CURSOR, cursor) ? read_description(conn, out) : TRL_FAILED;
}

trl_status trl_deallocate(trl_conn *conn, const trl_statement *statement) {
    if (conn == NULL || statement == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    let_go(conn, statement);
    trl_codec_error error = {0, "", ""};
    if (!trl_encode_deallocate(&conn->out, statement->number, &error)) {
        (void)trl_conn_codec_failed(conn, &error);
        return TRL_FAILED;
    }
    return trl_conn_send(conn) && trl_conn_completion(conn) ? TRL_OK : TRL_FAILED;
}

void trl_deallocate_after_run(trl_conn *conn, const trl_statement *statement) {
    if (conn == NULL || statement == NULL || trl_conn_is_lost(conn)) {
        return;
    }
    /* A statement already run keeps its result though it cannot be
       destroyed: the server destroys it with the session. */
    trl_failure kept;
    trl_failure_init(&kept);
    trl_failure_copy(&kept, trl_conn_failure(conn));
    trl_completion_aside aside;
    trl_conn_completion_set_aside(conn, &aside);
    (void)trl_deallocate(conn, statement);
    trl_conn_completion_put_back(conn, &aside);
    trl_failure_copy(&conn->failure, &kept);
    trl_failure_clear(&kept);
}

size_t trl_statement_parameter_count(const trl_statement *statement) {
    return statement == NULL ? 0U : statement->parameter_count;
}

const trl_data_type *trl_statement_parameter_type(const trl_statement *statement, size_t parameter) {
    if (statement == NULL || parameter >= statement->parameter_count) {
        return NULL;
    }
    return &statement->parameters[parameter].type;
}

size_t trl_statement_column_count(const trl_statement *statement) {
    return statement == NULL ? 0U : trl_result_column_count(statement->columns);
}

const char *trl_statement_column_name(const trl_statement *statement, size_t column) {
    return statement == NULL ? NULL : trl_result_column_name(statement->columns, column);
}

const trl_data_type *trl_statement_column_type(const trl_statement *statement, size_t column) {
    return statement == NULL ? NULL : trl_result_column_type(statement->columns, column);
}

const char *trl_statement_column_type_name(const trl_statement *statement, size_t column) {
    return statement == NULL ? NULL : trl_result_column_type_name(statement->columns, column);
}

const char *trl_statement_column_type_written(const trl_statement *statement, size_t column) {
    return statement == NULL ? NULL : trl_result_column_type_written(statement->columns, column);
}

size_t trl_statement_marker_count(const trl_statement *statement) {
    if (statement == NULL) {
        return 0U;
    }
    return statement->markers != NULL ? statement->marker_count : statement->parameter_count;
}

trl_parameter_mode trl_statement_marker_mode(const trl_statement *statement, size_t marker) {
    if (marker >= trl_statement_marker_count(statement)) {
        return TRL_PARAMETER_MODE_NONE;
    }
    return statement->markers != NULL ? (trl_parameter_mode)statement->markers[marker].mode : TRL_PARAMETER_MODE_IN;
}

uint32_t trl_statement_marker_position(const trl_statement *statement, size_t marker) {
    if (marker >= trl_statement_marker_count(statement) || statement->markers == NULL) {
        return 0U;
    }
    return statement->markers[marker].ordinal;
}

const trl_data_type *trl_statement_marker_type(const trl_statement *statement, size_t marker) {
    if (marker >= trl_statement_marker_count(statement)) {
        return NULL;
    }
    return statement->markers != NULL ? &statement->markers[marker].parameter.type
                                      : &statement->parameters[marker].type;
}

bool trl_statement_marker_parameter(const trl_statement *statement, size_t marker, size_t *parameter) {
    trl_parameter_mode mode = trl_statement_marker_mode(statement, marker);
    if (mode == TRL_PARAMETER_MODE_NONE || mode == TRL_PARAMETER_MODE_OUT) {
        return false;
    }
    /* The inputs are the `?`s of IN and INOUT parameters, as written. */
    size_t before = 0U;
    for (size_t i = 0U; statement->markers != NULL && i < marker; ++i) {
        before += statement->markers[i].mode != TRL_PARAMETER_MODE_OUT ? 1U : 0U;
    }
    if (parameter != NULL) {
        *parameter = statement->markers != NULL ? before : marker;
    }
    return true;
}

bool trl_statement_marker_column(const trl_statement *statement, size_t marker, size_t *column) {
    trl_parameter_mode mode = trl_statement_marker_mode(statement, marker);
    if (mode != TRL_PARAMETER_MODE_INOUT && mode != TRL_PARAMETER_MODE_OUT) {
        return false;
    }
    /* The columns are those of OUT and INOUT parameters, in the procedure's
       parameter order [PROTOCOL Prepared 'P']. */
    uint32_t ordinal = statement->markers[marker].ordinal;
    size_t before = 0U;
    for (size_t i = 0U; i < statement->marker_count; ++i) {
        const trl_marker *other = &statement->markers[i];
        before += other->mode != TRL_PARAMETER_MODE_IN && other->ordinal < ordinal ? 1U : 0U;
    }
    if (column != NULL) {
        *column = before;
    }
    return true;
}

const char *trl_statement_procedure_schema(const trl_statement *statement) {
    return statement == NULL ? NULL : statement->procedure_schema;
}

const char *trl_statement_procedure_name(const trl_statement *statement) {
    return statement == NULL ? NULL : statement->procedure_name;
}

bool trl_statement_column_not_null(const trl_statement *statement, size_t column) {
    return statement != NULL && trl_result_column_not_null(statement->columns, column);
}

void trl_statement_free(trl_statement *statement) {
    if (statement == NULL) {
        return;
    }
    if (statement->conn != NULL && !trl_conn_is_lost(statement->conn)) {
        (void)trl_conn_release(statement->conn, statement->number);
    }
    unlisted(statement);
    trl_result_free(statement->columns);
    trl_arena_free(&statement->arena);
    free(statement);
}
