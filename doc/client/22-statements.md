# Statements and Cursors

[Contents](README.md)

This page describes how the driver gives turborel-client's statements:
running a statement and its rows, a batch at a time or all at once;
preparing and executing; cursors, numbered cursors and scrollable
cursors; describe and
deallocate; several statements in one request; what a completion tells;
notices and conditions; and the session's control, autocommit, reset,
change-user and query attributes. The User's Guide's
[Running Queries](../user/03-queries.md),
[Prepared Statements](../user/04-prepared-statements.md),
[Transactions](../user/05-transactions.md) and
[Errors and Diagnostics](../user/10-errors.md) show them at work.

## Results

### NAME

`trl_query`, `trl_query_params`, `trl_query_values`, `trl_query_batches`,
`trl_result_has_rows`, `trl_result_column_count`, `trl_result_column_name`,
`trl_result_column_not_null`,
`trl_result_column_type`, `trl_result_column_type_name`,
`trl_result_column_type_written`, `trl_result_row_count`, `trl_result_value`,
`trl_result_text`, `trl_result_more`, `trl_result_sqlcode`, `trl_result_sqlstate`,
`trl_result_free`: a statement run, and what it gave.

### SYNOPSIS

```c
#include <turborel/turborel.h>

typedef void (*trl_batch_handler)(void *context, const trl_result *batch);

trl_status trl_query(trl_conn *conn, const char *sql, trl_result **out);
trl_status trl_query_params(trl_conn *conn, const char *sql, size_t count, const char *const *values,
                            trl_result **out);
trl_status trl_query_values(trl_conn *conn, const char *sql, const trl_params *params, trl_result **out);
trl_status trl_query_batches(trl_conn *conn, const char *sql, trl_batch_handler handler, void *context,
                             trl_result **out);
bool trl_result_has_rows(const trl_result *result);
size_t trl_result_column_count(const trl_result *result);
const char *trl_result_column_name(const trl_result *result, size_t column);
bool trl_result_column_not_null(const trl_result *result, size_t column);
const trl_data_type *trl_result_column_type(const trl_result *result, size_t column);
const char *trl_result_column_type_name(const trl_result *result, size_t column);
const char *trl_result_column_type_written(const trl_result *result, size_t column);
size_t trl_result_row_count(const trl_result *result);
const trl_value *trl_result_value(const trl_result *result, size_t row, size_t column);
const char *trl_result_text(trl_result *result, size_t row, size_t column);
bool trl_result_more(const trl_result *result);
int32_t trl_result_sqlcode(const trl_result *result);
const char *trl_result_sqlstate(const trl_result *result);
void trl_result_free(trl_result *result);
```

### DESCRIPTION

`trl_query` sends Query, its `ends` set under autocommit, and reads the
replies to the statement's end: a query's Description, its Rows and its
Complete, or another statement's Complete [PROTOCOL Query 'Q']. The
result holds the columns, every row, and the completion's SQLCODE and
SQLSTATE, a query of no rows SQLCODE 100 and SQLSTATE 02000. It is the
caller's, and lasts until `trl_result_free`, its values with it, whatever
the connection does after. EXPLAIN and EXPLAIN ANALYZE, of a query or a
data change, are direct SQL alone: `trl_query` runs them, giving the
plan's rows, and the server refuses one prepared (SQLSTATE 42000)
[CLIENT Running statements].

`trl_query_params` runs a statement with its `?` parameters given as
text: each value a null-ended UTF-8
string, or a null pointer for the null value. The statement is
prepared, executed with each value as a character string, which the
server assigns to the parameter's type, and destroyed; its result is as
`trl_query`'s, and what the connection tells of the last completion,
the rows it changed, the identity values it generated, its warning and
its conditions, is the statement's own, not its destruction's. With no
parameter it is `trl_query`.

`trl_query_values` runs a statement once with its `?` parameters given
as typed values, a list `trl_params_new` makes ([Values](23-values.md)),
as `trl_query_params` runs one with text: prepared, executed with the
list as `trl_execute` sends it, and destroyed, its result and the
completion the connection tells as `trl_query_params`'s. Each value is
assigned to its parameter's type as it is, so octets that are not
UTF-8, a JSON value's numbers and kinds, arrays, rows and multisets
arrive as they were added, where text would be cast. The list is the
caller's still, to run again or free. With a null or empty list it is
`trl_query`.

`trl_query_batches` gives each Rows reply to `handler` as it comes, a
batch whose rows and values last only until the handler returns, the
columns the query's; its result has the columns and the completion, and
no rows [CLIENT Running statements].

`trl_result_has_rows` says whether the statement was a query.
`trl_result_column_name` gives a column's name, or null of one the query
did not name; `trl_result_column_not_null` whether the server described it
NOT NULL. `trl_result_column_type` gives a column's type, by which
its values are read. With `declared-types` granted, which a connection
asks for, the server tells the type each column was declared with
[PROTOCOL Declared types]: `trl_result_column_type_name` gives its name
as the Information Schema's DATA_TYPE gives it, as INTEGER, FLOAT or
USER-DEFINED, null where the server did not tell it;
`trl_result_column_type_written` gives the type as SQL writes it, as
declared where told, as INTEGER or ANN.MONEY, else as the type's tag and
sizes say, as `trl_type_to_text` writes it, so INTEGER is NUMERIC(10,0)
[CLIENT Prepared statements]. Rows and columns are counted from 0; a
place past the last gives null. `trl_result_text` gives a value's text,
as `trl_value_to_text` writes it, made once and kept by the result until
it is freed; null of the null value, of a place past the last, or if
memory cannot be had. `trl_result_more` says whether a cursor's batch
left rows to fetch.

### ERRORS

`TRL_INVALID_ARGUMENT` for a null pointer, or parameters counted but
not given, nothing sent. `TRL_FAILED`, `*out` null, with the
connection's failure: the statement's Error, of `trl_query_params` and
`trl_query_values` its preparing's or its execution's,
the connection kept unless it is of class 08; or the driver's own,
SQLSTATE 08006 of a connection lost, a reply out of turn ("the server
sent no result", "the server broke off its rows") or a malformed one.

### EXAMPLES

[Running Queries](../user/03-queries.md) runs each.

## Prepared statements

### NAME

`trl_prepare`, `trl_statement_parameter_count`,
`trl_statement_parameter_type`, `trl_statement_column_count`,
`trl_statement_column_name`, `trl_statement_column_type`,
`trl_statement_column_type_name`, `trl_statement_column_type_written`,
`trl_statement_column_not_null`, `trl_execute`, `trl_describe`, `trl_deallocate`, `trl_statement_free`:
a statement prepared once and run many times.

### SYNOPSIS

```c
trl_status trl_prepare(trl_conn *conn, const char *sql, trl_statement **out);
size_t trl_statement_parameter_count(const trl_statement *statement);
const trl_data_type *trl_statement_parameter_type(const trl_statement *statement, size_t parameter);
size_t trl_statement_column_count(const trl_statement *statement);
const char *trl_statement_column_name(const trl_statement *statement, size_t column);
const trl_data_type *trl_statement_column_type(const trl_statement *statement, size_t column);
const char *trl_statement_column_type_name(const trl_statement *statement, size_t column);
const char *trl_statement_column_type_written(const trl_statement *statement, size_t column);
bool trl_statement_column_not_null(const trl_statement *statement, size_t column);
trl_status trl_execute(trl_conn *conn, const trl_statement *statement, const trl_params *params,
                       trl_result **out);
trl_status trl_describe(trl_conn *conn, const trl_statement *statement, trl_statement **out);
trl_status trl_deallocate(trl_conn *conn, const trl_statement *statement);
void trl_statement_free(trl_statement *statement);
```

### DESCRIPTION

`trl_prepare` sends Prepare under a number of the connection's own, each
statement prepared taking the next, so no statement of the session is
replaced, nor one whose cursor is open; Prepared gives its parameters,
a statement's inputs alone, and its columns
[PROTOCOL Prepare 'P'] [PROTOCOL Prepared 'P']. A CALL's columns are one
for each `?` of an OUT or INOUT parameter, in the procedure's parameter
order, named and typed as each; an INOUT `?` is both a parameter and a
column. `trl_statement_column_type_name` and
`trl_statement_column_type_written` give a column's declared type, and
`trl_statement_column_not_null` whether it is NOT NULL, as their
`trl_result_` likes do.

`trl_execute` sends Execute, cursor 0, with `params`, null for none, its
`ends` set under autocommit, and reads its replies as `trl_query` does,
every row kept: a query's Rows with no Description, its columns those
Prepared gave; a CALL's one row of its OUT and INOUT parameters' values;
another statement's Complete [PROTOCOL Execute 'E']. A statement is
valid across transactions, until it is deallocated or the session reset.

`trl_describe` sends Describe of the statement, answered by Prepared,
and gives a new statement of the same number [PROTOCOL Describe 'Y'];
it needs `describe`. `trl_deallocate` sends Deallocate
[PROTOCOL Deallocate 'D'] at once. `trl_statement_free` frees the
handle and lets go of the statement: one `trl_prepare` made and not
deallocated has each cursor it opened and did not close closed, then is
deallocated, before the connection's next request, its Close and
Deallocate written ahead of that request and their replies read before
the request's, whatever they say. A handle `trl_describe` gave is freed alone.

So a statement's place on the server is released as the program lets go
of it, or with its session: as the connection closes, or as a reset or a
ChangeUser renews the session, after which freeing its handle sends
nothing. A server keeps at most SERVER.MAX_STATEMENTS of a connection's
statements, 1024 unless set, and refuses the next Prepare with SQLSTATE
TB918, which a program preparing for each request on a long-lived
connection never meets as long as it frees each statement it is done
with, its cursors open or not. The statements the library prepares
itself, for `trl_query_params`, `trl_query_values` and an import, it
deallocates itself, as a pool's reset releases a connection's.

### ERRORS

As `trl_query`'s; and "the server sent no Prepared". SQLSTATE 26000 of
a statement deallocated or unknown to the server, 24000 of one whose
cursor is open deallocated. `trl_describe` without `describe` gives
SQLSTATE 08006, sending nothing, the connection kept.

### EXAMPLES

[Prepared Statements](../user/04-prepared-statements.md) runs each.

## Parameter modes

### NAME

`trl_parameter_mode`, `trl_statement_marker_count`,
`trl_statement_marker_mode`, `trl_statement_marker_position`,
`trl_statement_marker_type`, `trl_statement_marker_parameter`,
`trl_statement_marker_column`, `trl_statement_procedure_schema`,
`trl_statement_procedure_name`: each `?` of a prepared CALL, with the
mode of the parameter it is the argument of.

### SYNOPSIS

```c
typedef enum trl_parameter_mode {
    TRL_PARAMETER_MODE_NONE = 0,
    TRL_PARAMETER_MODE_IN = 1,
    TRL_PARAMETER_MODE_INOUT = 2,
    TRL_PARAMETER_MODE_OUT = 4,
} trl_parameter_mode;

size_t trl_statement_marker_count(const trl_statement *statement);
trl_parameter_mode trl_statement_marker_mode(const trl_statement *statement, size_t marker);
uint32_t trl_statement_marker_position(const trl_statement *statement, size_t marker);
const trl_data_type *trl_statement_marker_type(const trl_statement *statement, size_t marker);
bool trl_statement_marker_parameter(const trl_statement *statement, size_t marker, size_t *parameter);
bool trl_statement_marker_column(const trl_statement *statement, size_t marker, size_t *column);
const char *trl_statement_procedure_schema(const trl_statement *statement);
const char *trl_statement_procedure_name(const trl_statement *statement);
```

### DESCRIPTION

A connection asks for `parameter-modes`, as it asks for every capability
but compression. Granted it, the server ends the Prepared of a CALL of
an SQL-invoked procedure with tail 20: the procedure's specific schema
and name, then every `?` in the order written, its OUT ones too, each
with the mode of the procedure parameter whose argument holds it, that
parameter's ordinal position from 1, and its type
[PROTOCOL Parameter modes]. A `?` of an IN parameter is an input; of an
OUT one, a column of the CALL's row; of an INOUT one, both.

`trl_statement_marker_count` counts the `?`s, OUT ones too, numbered from
0 in the order written; `trl_statement_marker_mode`,
`trl_statement_marker_position` and `trl_statement_marker_type` give
each one's mode, position and type. `trl_statement_marker_parameter`
gives an IN or INOUT `?`'s place among the values `trl_execute` takes,
the inputs in the order of their `?`s; `trl_statement_marker_column`
gives an OUT or INOUT `?`'s column of the CALL's row, as the columns are
in the order of the procedure's parameters. `trl_statement_procedure_schema`
and `trl_statement_procedure_name` name the procedure.

A statement other than a CALL, a CALL of a procedure written in Rust,
and every statement of a connection not granted `parameter-modes` have
no tail 20: their `?`s are their parameters, each IN, of position 0, and
no procedure is named.

### ERRORS

None of their own: a `?` past the last gives TRL_PARAMETER_MODE_NONE,
position 0, no type and no place or column. A Prepared whose tail 20
gives a mode of another code than 1, 2 or 4, or a position of 0, loses
the connection, SQLCODE -919, SQLSTATE 08006.

### EXAMPLES

A CALL whose OUT parameter's `?` comes first, its value read from the
column its `?` names:

```c
trl_result *result = NULL;
trl_query(conn, "CREATE PROCEDURE SPLIT (OUT HALF INTEGER, IN WHOLE INTEGER) MODIFIES SQL DATA "
                "SET HALF = WHOLE / 2", &result);
trl_result_free(result);
trl_statement *call = NULL;
if (trl_prepare(conn, "CALL SPLIT(?, ?)", &call) == TRL_OK) {
    static const char *const modes[] = {"none", "IN", "INOUT", "", "OUT"};
    for (size_t i = 0; i < trl_statement_marker_count(call); ++i) {
        printf("? %zu: %s of parameter %u\n", i + 1, modes[trl_statement_marker_mode(call, i)],
               (unsigned)trl_statement_marker_position(call, i));
    }
    trl_params *params = NULL;
    trl_params_new(&params);
    trl_params_add_decimal(params, (trl_decimal){{9, 0}, 0});
    size_t column = 0;
    if (trl_execute(conn, call, params, &result) == TRL_OK && trl_statement_marker_column(call, 0, &column)) {
        printf("HALF %s\n", trl_result_text(result, 0, column));
    }
    trl_result_free(result);
    trl_params_free(params);
    trl_deallocate(conn, call);
    trl_statement_free(call);
}
```

```
? 1: OUT of parameter 1
? 2: IN of parameter 2
HALF 4
```

## Cursors

### NAME

`trl_cursor`, `trl_cursor_open`, `trl_cursor_fetch`, `trl_cursor_close`,
`trl_describe_cursor`: a query's rows read in parts.

### SYNOPSIS

```c
typedef struct trl_cursor {
    const trl_statement *statement;
    uint32_t number;
} trl_cursor;

trl_status trl_cursor_open(trl_conn *conn, trl_cursor cursor, const trl_params *params, uint32_t rows,
                           trl_result **out);
trl_status trl_cursor_fetch(trl_conn *conn, trl_cursor cursor, uint32_t rows, trl_result **out);
trl_status trl_cursor_close(trl_conn *conn, trl_cursor cursor);
trl_status trl_describe_cursor(trl_conn *conn, trl_cursor cursor, trl_result **out);
```

### DESCRIPTION

A cursor is a prepared statement and a number, 0 unless the server
granted `cursors`, with which a statement has several open at once.
`trl_cursor_open` sends Execute of at most `rows` rows, tail 3 naming
the cursor if it is not 0; its batch's `trl_result_more` says whether
Suspended left the cursor open with more, else Complete closed it
[PROTOCOL Execute 'E']. `trl_cursor_fetch` sends Fetch of the next
batch [PROTOCOL Fetch 'F'], and `trl_cursor_close` sends Close
[PROTOCOL Close 'C']. `trl_describe_cursor` sends Describe of an open
cursor, answered by Description, and gives a result of its columns and
no rows [PROTOCOL Describe 'Y'].

A cursor left open keeps its transaction. Under autocommit with
`fetch-ends`, Execute and Fetch end the transaction as the cursor ends:
the fetch of the last row commits, a failure rolls back, and Close
commits [CLIENT What the server tells]. A transaction's end, however it
ends, closes every cursor opened in it, scrollable or not: a Fetch of it
then fails with SQLSTATE 24000, as does `trl_cursor_close`, and its
statement's Execute opens it anew [PROTOCOL Execute 'E'].

### ERRORS

As `trl_execute`'s. SQLSTATE 24000 of a cursor opened that is open, or
fetched or closed that is not. A cursor numbered other than 0 without
`cursors`, or a cursor described without `describe`, gives SQLSTATE
08006, sending nothing, the connection kept.

### EXAMPLES

[Prepared Statements](../user/04-prepared-statements.md) and
[Transactions](../user/05-transactions.md) run each.

## Scrollable cursors

### NAME

`trl_orientation`, `trl_move`, `trl_cursor_open_scrollable`,
`trl_cursor_fetch_scrolled`: a cursor moved by any orientation
*(extension)*.

### SYNOPSIS

```c
typedef enum trl_orientation {
    TRL_FETCH_NEXT = 0,
    TRL_FETCH_PRIOR = 1,
    TRL_FETCH_FIRST = 2,
    TRL_FETCH_LAST = 3,
    TRL_FETCH_ABSOLUTE = 4,
    TRL_FETCH_RELATIVE = 5,
} trl_orientation;

typedef struct trl_move {
    trl_orientation orientation;
    int64_t offset;
} trl_move;

trl_status trl_cursor_open_scrollable(trl_conn *conn, trl_cursor cursor, const trl_params *params,
                                      uint32_t rows, trl_result **out);
trl_status trl_cursor_fetch_scrolled(trl_conn *conn, trl_cursor cursor, trl_move move, uint32_t rows,
                                     trl_result **out);
```

### DESCRIPTION

A connection asks for `scroll` unless the program's own offer leaves it
out. `trl_cursor_open_scrollable` sends Execute with tail 23, which opens
the query's cursor scrollable and read-only, its first rows sent as
`trl_cursor_open`'s are [PROTOCOL Execute 'E']. The cursor stays open
past its last row until `trl_cursor_close` or its transaction's end.
Under autocommit with `fetch-ends`, its transaction ends at its Close
alone.

`trl_cursor_fetch_scrolled` sends Fetch with tail 24, the orientation
and, of `TRL_FETCH_ABSOLUTE` and `TRL_FETCH_RELATIVE`, `offset` as J
[PROTOCOL Fetch 'F']. The cursor moves first, and the row it moves to is
the batch's first, each after it the next, at most `rows`. ABSOLUTE J
counts from the last row if J is negative, and RELATIVE J moves back if
it is. `TRL_FETCH_NEXT` sends no tail 24 and is `trl_cursor_fetch`, of
any cursor. `trl_result_more` says whether the last move found a row. A
move before the first row or after the last finds none and leaves the
cursor there, open: the batch has no row and SQLSTATE 02000.

A scrollable cursor whose transaction ended is closed, as any cursor is:
its Fetch fails with SQLSTATE 24000, and it opens again.

### ERRORS

As `trl_cursor_open`'s. Without `scroll`, the open and a move other
than `TRL_FETCH_NEXT` give SQLSTATE 08006, sending nothing, the
connection kept. A move of a cursor not scrollable fails with the
server's SQLSTATE 42000, the cursor left open where it was, as is a
cursor after any Fetch that fails. An orientation not one of these gives
`TRL_INVALID_ARGUMENT`, sending nothing.

### EXAMPLES

```c
trl_cursor cursor = {statement, 0U};
trl_result *rows = NULL;
if (trl_cursor_open_scrollable(conn, cursor, NULL, 10U, &rows) == TRL_OK) {
    trl_result_free(rows);
    trl_move last = {TRL_FETCH_LAST, 0};
    if (trl_cursor_fetch_scrolled(conn, cursor, last, 1U, &rows) == TRL_OK) {
        trl_result_free(rows);
    }
    (void)trl_cursor_close(conn, cursor);
}
```

## Several statements

### NAME

`trl_query_many`, `trl_ran_count`, `trl_ran_result`, `trl_ran_failure`,
`trl_ran_free`: several statements as one request.

### SYNOPSIS

```c
trl_status trl_query_many(trl_conn *conn, const char *sql, trl_ran **out);
size_t trl_ran_count(const trl_ran *ran);
const trl_result *trl_ran_result(const trl_ran *ran, size_t index);
const trl_failure *trl_ran_failure(const trl_ran *ran);
void trl_ran_free(trl_ran *ran);
```

### DESCRIPTION

`trl_query_many` sends Query with tail 2, `multi`: the statements run
one by one, `ends` applying to each, each Complete but the last marked
by tail 5, and the first failure's Error ends the replies
[PROTOCOL Query 'Q']. It gives each outcome before the failure, in
order, and the failure, or null if every statement succeeded
[CLIENT Controlling the session].

### ERRORS

`TRL_FAILED` without `multi-statement`, sending nothing, SQLSTATE 08006,
the connection kept; and as `trl_query`'s of a connection lost. A
statement's failure is not the call's: `trl_ran_failure` gives it.

### EXAMPLES

[Running Queries](../user/03-queries.md) runs it.

## What a completion tells

### NAME

`trl_conn_autocommit`, `trl_conn_set_autocommit`,
`trl_conn_in_transaction`, `trl_conn_warning`, `trl_conn_rows_affected`,
`trl_conn_generated_count`, `trl_conn_generated_at`,
`trl_conn_server_time`, `trl_conn_commit_position`,
`trl_conn_condition_count`, `trl_conn_condition_at`,
`trl_conn_clear_conditions`: the session's transaction, and what the
last statement's completion told.

### SYNOPSIS

```c
typedef struct trl_timing {
    uint64_t total;
    uint64_t queued;
    uint64_t locks;
} trl_timing;

trl_status trl_conn_set_autocommit(trl_conn *conn, bool on);
bool trl_conn_autocommit(const trl_conn *conn);
bool trl_conn_in_transaction(const trl_conn *conn);
const char *trl_conn_warning(const trl_conn *conn);
bool trl_conn_rows_affected(const trl_conn *conn, uint64_t *rows);
size_t trl_conn_generated_count(const trl_conn *conn);
const char *trl_conn_generated_at(const trl_conn *conn, size_t index);
bool trl_conn_server_time(const trl_conn *conn, trl_timing *timing);
bool trl_conn_commit_position(const trl_conn *conn, uint64_t *position);
size_t trl_conn_condition_count(const trl_conn *conn);
const trl_failure *trl_conn_condition_at(const trl_conn *conn, size_t index);
void trl_conn_clear_conditions(trl_conn *conn);
```

### DESCRIPTION

Under autocommit each statement is sent with `ends`, committed as it
succeeds and rolled back as it fails [CLIENT Running statements].
`trl_conn_in_transaction` gives whether the session's transaction is
active, as the last reply that told it said.

Each Complete replaces what the last told [PROTOCOL Complete 'K']. With
`row-counts`, tag 6 is the rows a statement changed, or a query's rows
in all, and tag 18 the server's time in microseconds, in all, queued and
waiting for locks; with `generated-values`, tag 16 is each identity
value an INSERT generated, as SQL writes it, in the order of its rows;
with `conditions`, tag 17 is each condition the statement raised;
`trl_conn_clear_conditions` drops them, as turborel-client's
`take_conditions` takes them, so a program that tells them after each
statement tells each once. `trl_conn_commit_position` gives tag 4, the
log position of the last commit, with `commit-position`, kept until a
later commit tells another. `trl_conn_warning` gives the completion's
SQLSTATE if it is of class 01, else null. Each function that gives a
`bool` gives whether it was told.

### ERRORS

`trl_conn_set_autocommit` gives `TRL_INVALID_ARGUMENT` of a null
connection; the rest give 0, false or null of one, and
`trl_conn_clear_conditions` does nothing.

### EXAMPLES

[Running Queries](../user/03-queries.md) and
[Transactions](../user/05-transactions.md) run each.

## Notices

### NAME

`trl_notice_handler`, `trl_conn_set_notice_handler`,
`trl_conn_notice_count`, `trl_conn_notice_at`, `trl_conn_clear_notices`:
the notices the server sends.

### SYNOPSIS

```c
typedef void (*trl_notice_handler)(void *context, const trl_failure *notice);

trl_status trl_conn_set_notice_handler(trl_conn *conn, trl_notice_handler handler, void *context);
size_t trl_conn_notice_count(const trl_conn *conn);
const trl_failure *trl_conn_notice_at(const trl_conn *conn, size_t index);
void trl_conn_clear_notices(trl_conn *conn);
```

### DESCRIPTION

A Notice is given to the handler as it is read, within the call that
read it, the failure valid until the handler returns; with no handler,
the last 64 are kept, the oldest dropped first, until cleared
[CLIENT What the server tells]. A statement's conditions come as
Notices where `conditions` was not granted, and a failing statement's
always; the server's own notices, as 01T01 of a transaction Reset or
ChangeUser rolled back, always [PROTOCOL Errors and notices]. A null
handler keeps notices again.

### ERRORS

`TRL_INVALID_ARGUMENT` of a null connection.

### EXAMPLES

[Errors and Diagnostics](../user/10-errors.md) runs each.

## The session's control

### NAME

`trl_conn_reset`, `trl_conn_change_user`, `trl_conn_change_user_role`,
`trl_conn_set_query_attributes`: a session renewed, made another
user's, or its statements given attributes.

### SYNOPSIS

```c
trl_status trl_conn_reset(trl_conn *conn);
trl_status trl_conn_change_user(trl_conn *conn, const char *user, trl_mechanism *mechanism);
trl_status trl_conn_change_user_role(trl_conn *conn, const char *user, trl_mechanism *mechanism,
                                     const char *role);
trl_status trl_conn_set_query_attributes(trl_conn *conn, const char *const *names, const char *const *values,
                                         size_t count);
```

### DESCRIPTION

`trl_conn_reset` sends Reset: the transaction rolled back, told by a
Notice 01T01 if one was active; the prepared statements, cursors, a
copy, temporary tables and settings gone, a Status of each setting
told; the authentication and the cancel key kept; then a Complete
saying no transaction is active [PROTOCOL Reset 'W']. It needs `reset`.
A role the session signed in with, granted no more, refuses the Reset
(SQLSTATE 0P000), and the connection is lost as the server closes it.

`trl_conn_change_user` sends ChangeUser with the mechanism's first
bytes, then answers each Challenge as a login does. Accepted, the
session is renewed as by Reset, under a new cancel key, and Ready tells
the new authorization; refused, the connection fails
[PROTOCOL ChangeUser 'U']. It needs `change-user`. The mechanism serves
one exchange at a time, as at login. The new session begins with the
new user's default role, not the role the connection signed in with;
`trl_conn_change_user_role` names a role for it, set as SET ROLE of it
would, in tail 22, with `role` granted too *(extension)*, and a Reset
after sets that role again. A Reset or a ChangeUser that passes over the
user's default role, granted no more, tells it by a Notice of 01T03.

`trl_conn_set_query_attributes` sets the attributes every later Query
and Execute carries in tail 1, with `query-attributes`, until it is
called again; a count of 0 clears them, needing nothing granted
[CLIENT Controlling the session]. Names and values are copied.

### ERRORS

`TRL_INVALID_ARGUMENT` of a null pointer. `TRL_FAILED` with SQLSTATE
08006, sending nothing, the connection kept, without the capability, or
of attributes past their bounds: more than 32, a name empty or longer
than 64 bytes, a value longer than 1024, or either not UTF-8
[PROTOCOL The tail]. ChangeUser refused fails with the server's Error,
of class 28, or 0P000 of a role that is none or not granted, and loses
the connection.

### EXAMPLES

[Transactions](../user/05-transactions.md) runs each.

### STANDARD

[CLIENT Running statements], [CLIENT Prepared statements],
[CLIENT What the server tells], [CLIENT Controlling the session], and
the sections of [PROTOCOL Conversations] each section names.

### SEE ALSO

[Values](23-values.md), [Errors](30-errors.md),
[Connections](21-connections.md)
