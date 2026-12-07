/**
 * @file released.c
 * @brief The statements a program lets go of, by trl_statement_free(),
 * their cursors left open closed and then deallocated on the server
 * before the connection's next request, so a
 * connection preparing for each request never holds more than its
 * server's SERVER.MAX_STATEMENTS [PROTOCOL Deallocate 'D'].
 */
#include "codec/buffer.h"
#include "codec/error.h"
#include "codec/replies.h"
#include "codec/requests.h"
#include "conn/conn.h"
#include "memory.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/* The room of the first list of numbers let go of, and how much each
   room grows on the one before. */
#define TRL_RELEASED_FIRST 8U
#define TRL_RELEASED_GROWTH 2U

bool trl_conn_release(trl_conn *conn, trl_release release) {
    if (conn->released_count == conn->released_room) {
        size_t room = conn->released_room == 0U ? TRL_RELEASED_FIRST : conn->released_room * TRL_RELEASED_GROWTH;
        trl_release *grown = trl_realloc(conn->released, room * sizeof *grown);
        if (grown == NULL) {
            return false;
        }
        conn->released = grown;
        conn->released_room = room;
    }
    conn->released[conn->released_count++] = release;
    return true;
}

size_t trl_conn_released_put(trl_conn *conn, trl_buffer *frames) {
    if (conn->copying || conn->released_count == 0U) {
        return 0U;
    }
    size_t count = conn->released_count;
    trl_codec_error error = {0, "", ""};
    for (size_t i = 0U; i < count; ++i) {
        const trl_release *r = &conn->released[i];
        bool put = r->close ? trl_encode_close(frames, r->statement, r->cursor, &error)
                            : trl_encode_deallocate(frames, r->statement, &error);
        if (!put) {
            return 0U;
        }
    }
    conn->released_count = 0U;
    return count;
}

bool trl_conn_released_read(trl_conn *conn, size_t count) {
    for (size_t i = 0U; i < count; ++i) {
        /* Its Complete, or an Error of a cursor or a statement the server
           let go of already, as with its transaction or its session:
           neither is the program's. */
        trl_reply reply;
        if (!trl_conn_receive(conn, &reply)) {
            return false;
        }
    }
    return true;
}
