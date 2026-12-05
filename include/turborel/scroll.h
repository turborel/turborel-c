/**
 * @file scroll.h
 * @brief Scrollable cursors, with `scroll` *(extension)*: a prepared
 * query's cursor opened scrollable, and moved by any orientation before it
 * sends rows [PROTOCOL Execute 'E'] [PROTOCOL Fetch 'F']. A program
 * includes turborel/turborel.h, which includes this.
 */
#ifndef TURBOREL_SCROLL_H
#define TURBOREL_SCROLL_H

#include "turborel/base.h"
#include "turborel/connection.h"
#include "turborel/statements.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The orientation a scrollable cursor moves by before it sends rows [PROTOCOL Fetch 'F']. */
typedef enum trl_orientation {
    /** @brief The next row, as every Fetch of a cursor not scrollable moves. */
    TRL_FETCH_NEXT = 0,
    /** @brief The row before. */
    TRL_FETCH_PRIOR = 1,
    /** @brief The first row. */
    TRL_FETCH_FIRST = 2,
    /** @brief The last row. */
    TRL_FETCH_LAST = 3,
    /** @brief The Jth row, from the last if J is negative. */
    TRL_FETCH_ABSOLUTE = 4,
    /** @brief J rows on, or back if J is negative. */
    TRL_FETCH_RELATIVE = 5,
} trl_orientation;

/** @brief A scrollable cursor's move: its orientation, and J of TRL_FETCH_ABSOLUTE and TRL_FETCH_RELATIVE. */
typedef struct trl_move {
    /** @brief The orientation. */
    trl_orientation orientation;
    /** @brief J; left aside by the other orientations. */
    int64_t offset;
} trl_move;

/**
 * @brief Opens a scrollable cursor of a query's statement, with `scroll`,
 * and takes its first rows, at most `rows` [PROTOCOL Execute 'E'].
 *
 * The cursor is read-only, and stays open past its last row until it is
 * closed or its transaction ends. Opened in autocommit with `fetch-ends`,
 * its transaction ends as it is closed.
 *
 * @param conn The connection.
 * @param cursor The cursor.
 * @param params Its parameters' values; null for none.
 * @param rows The most rows of the first batch.
 * @param out Where the batch goes, the caller's to free.
 * @return As trl_cursor_open() returns; TRL_FAILED, sending nothing, when
 * `scroll` is not granted.
 */
TRL_API trl_status trl_cursor_open_scrollable(trl_conn *conn, trl_cursor cursor, const trl_params *params,
                                              uint32_t rows, trl_result **out);

/**
 * @brief Moves a scrollable cursor by `move`, then fetches at most `rows`
 * from the row it moved to, that row first [PROTOCOL Fetch 'F'].
 *
 * A move before the first row or after the last finds none, and leaves the
 * cursor there and open: the batch has no row, its completion SQLSTATE
 * 02000. trl_result_more() says whether the last move found a row. A move
 * that fails leaves the cursor where it was.
 *
 * @param conn The connection.
 * @param cursor The cursor.
 * @param move The move; TRL_FETCH_NEXT fetches as trl_cursor_fetch().
 * @param rows The most rows.
 * @param out Where the batch goes, the caller's to free.
 * @return As trl_cursor_open() returns; TRL_FAILED, sending nothing, of a
 * move other than TRL_FETCH_NEXT when `scroll` is not granted, and with
 * the server's SQLSTATE 42000 of a cursor not scrollable, the cursor left
 * open; TRL_INVALID_ARGUMENT of an orientation not one of these.
 */
TRL_API trl_status trl_cursor_fetch_scrolled(trl_conn *conn, trl_cursor cursor, trl_move move, uint32_t rows,
                                             trl_result **out);

#ifdef __cplusplus
}
#endif

#endif
