/**
 * @file session.c
 * @brief What a connection says of its session
 * [CLIENT What a connection asks for] [CLIENT What the server tells], its timeouts changed
 * [CLIENT Timeouts], Ping [PROTOCOL Ping 'G'], and how it ends
 * [PROTOCOL Terminate 'X'].
 */
#include "auth/crypto.h"
#include "codec/arena.h"
#include "codec/buffer.h"
#include "codec/compress.h"
#include "codec/error.h"
#include "codec/frame.h"
#include "codec/kinds.h"
#include "codec/replies.h"
#include "codec/requests.h"
#include "conn/cancel_gate.h"
#include "conn/conn.h"
#include "conn/target.h"
#include "failure.h"
#include "format.h"
#include "net/transport.h"
#include "stmt/stmt.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

const trl_failure *trl_conn_failure(const trl_conn *conn) {
    return conn == NULL ? NULL : &conn->failure;
}

bool trl_conn_is_lost(const trl_conn *conn) {
    return conn == NULL || conn->lost;
}

const char *trl_conn_server(const trl_conn *conn) {
    return conn == NULL || conn->server == NULL ? "" : conn->server;
}

const char *trl_conn_authorization(const trl_conn *conn) {
    return conn == NULL || conn->authorization == NULL ? "" : conn->authorization;
}

bool trl_conn_granted(const trl_conn *conn, const char *capability) {
    if (conn == NULL || capability == NULL) {
        return false;
    }
    for (size_t i = 0U; i < conn->granted_count; ++i) {
        if (strcmp(conn->granted[i], capability) == 0) {
            return true;
        }
    }
    return false;
}

size_t trl_conn_granted_count(const trl_conn *conn) {
    return conn == NULL ? 0U : conn->granted_count;
}

const char *trl_conn_granted_at(const trl_conn *conn, size_t index) {
    return conn == NULL || index >= conn->granted_count ? NULL : conn->granted[index];
}

const char *trl_conn_setting(const trl_conn *conn, const char *name) {
    if (conn == NULL || name == NULL) {
        return NULL;
    }
    for (size_t i = 0U; i < conn->setting_count; ++i) {
        if (strcmp(conn->settings[i].name, name) == 0) {
            return conn->settings[i].value;
        }
    }
    return NULL;
}

size_t trl_conn_setting_count(const trl_conn *conn) {
    return conn == NULL ? 0U : conn->setting_count;
}

bool trl_conn_setting_at(const trl_conn *conn, size_t index, const char **name, const char **value) {
    if (conn == NULL || index >= conn->setting_count) {
        return false;
    }
    if (name != NULL) {
        *name = conn->settings[index].name;
    }
    if (value != NULL) {
        *value = conn->settings[index].value;
    }
    return true;
}

trl_status trl_conn_set_read_timeout(trl_conn *conn, uint32_t read_ms) {
    if (conn == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    if (conn->transport.ops == NULL || conn->transport.ops->bound == NULL) {
        trl_failure_broken(&conn->failure, conn->transport.ops == NULL
                                               ? "the connection is closed"
                                               : "a stream given to open is bounded by its maker");
        return TRL_FAILED;
    }
    if (!conn->transport.ops->bound(&conn->transport, read_ms)) {
        char message[TRL_FAILURE_MESSAGE_BYTES];
        trl_format(message, sizeof message, "cannot bound how long the connection waits: %s",
                   conn->transport.error.text);
        trl_failure_broken(&conn->failure, message);
        return TRL_FAILED;
    }
    conn->read_ms = read_ms;
    return TRL_OK;
}

uint32_t trl_conn_read_timeout(const trl_conn *conn) {
    return conn == NULL ? TRL_NO_LIMIT : conn->read_ms;
}

trl_status trl_conn_set_max_body(trl_conn *conn, uint32_t bytes) {
    if (conn == NULL || bytes == 0U || bytes > TRL_MAX_BODY_BYTES) {
        return TRL_INVALID_ARGUMENT;
    }
    conn->max_body = bytes;
    return TRL_OK;
}

/* Fails as the codec failed. */
static trl_status codec_failed(trl_conn *conn, const trl_codec_error *error) {
    trl_failure_from_codec(&conn->failure, error);
    return TRL_FAILED;
}

trl_status trl_conn_ping(trl_conn *conn) {
    if (conn == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    if (!trl_conn_needs(conn, false, TRL_CAPABILITY_PING)) {
        return TRL_FAILED;
    }
    trl_codec_error error = {0, "", ""};
    if (!trl_encode_bare(&conn->out, TRL_KIND_PING, &error)) {
        return codec_failed(conn, &error);
    }
    trl_reply reply;
    if (!trl_conn_send(conn) || !trl_conn_receive(conn, &reply)) {
        return TRL_FAILED;
    }
    if (reply.kind == TRL_KIND_PONG) {
        return TRL_OK;
    }
    if (reply.kind == TRL_KIND_ERROR) {
        trl_conn_failed_by(conn, &reply.as.error);
        return TRL_FAILED;
    }
    trl_conn_lose_by(conn, "the server sent no Pong");
    return TRL_FAILED;
}

/* Reads what the server sends until it closes, at most `most` bytes, the
   bytes read and not yet taken first. */
static bool read_rest(trl_conn *conn, trl_buffer *rest, size_t most) {
    size_t ready = conn->input_end - conn->input_at;
    trl_put_raw(rest, conn->input + conn->input_at, ready < most ? ready : most);
    conn->input_at = conn->input_end;
    uint8_t chunk[TRL_READ_BUFFER_BYTES];
    while (rest->length < most && rest->state == TRL_BUFFER_OK) {
        size_t wanted = most - rest->length < sizeof chunk ? most - rest->length : sizeof chunk;
        int64_t got = conn->transport.ops->read(&conn->transport, chunk, wanted);
        if (got < 0) {
            trl_io_failed(&conn->failure, "receive", &conn->transport.error);
            return false;
        }
        if (got == 0) {
            break;
        }
        trl_put_raw(rest, chunk, (size_t)got);
    }
    if (rest->state != TRL_BUFFER_OK) {
        trl_failure_no_memory(&conn->failure);
        return false;
    }
    return true;
}

/* What one frame the server sent as it closed says: 1 nothing it need, a
   Notice, a Status or a Pong, read past; 0 an Error, or a reply out of
   turn, which `terminate` gives; -1 a frame not whole, the end. */
static int closing_frame(trl_conn *conn, const uint8_t *at, size_t left, size_t *taken) {
    trl_frame_header header = {0U, 0U};
    trl_frame_result read = trl_frame_header_decode(at, left, conn->max_body, &header);
    if (read == TRL_FRAME_SHORT || (read == TRL_FRAME_OK && left - TRL_FRAME_HEADER_BYTES < header.length)) {
        return -1;
    }
    if (read != TRL_FRAME_OK) {
        trl_failure_broken(&conn->failure, "a message is longer than the bytes taken");
        return 0;
    }
    *taken = TRL_FRAME_HEADER_BYTES + header.length;
    trl_slice body = {at + TRL_FRAME_HEADER_BYTES, header.length};
    trl_codec_error error = {0, "", ""};
    trl_reply reply;
    trl_arena_free(&conn->arena);
    uint8_t kind = header.kind;
    /* A failing commit's long Error may come compressed, as any reply. */
    if (kind == TRL_KIND_COMPRESSED && conn->compressed) {
        trl_buffer_free(&conn->inflated);
        if (!trl_decompress_frame(body, conn->max_body, &kind, &conn->inflated, &error)) {
            trl_failure_from_codec(&conn->failure, &error);
            return 0;
        }
        body.bytes = conn->inflated.data;
        body.length = conn->inflated.length;
    }
    if (!trl_decode_reply(kind, body, &conn->arena, &reply, &error)) {
        trl_failure_from_codec(&conn->failure, &error);
        return 0;
    }
    if (reply.kind == TRL_KIND_ERROR) {
        trl_failure_from_wire(&conn->failure, &reply.as.error);
        return 0;
    }
    if (reply.kind == TRL_KIND_NOTICE || reply.kind == TRL_KIND_STATUS || reply.kind == TRL_KIND_PONG) {
        return 1;
    }
    trl_failure_broken(&conn->failure, "the server answered Terminate");
    return 0;
}

/* What the server said as it closed: an Error, which `terminate` gives,
   past any Notice or Status before it, or nothing it need; a frame it
   broke off fails as the connection's. */
static trl_status closing_said(trl_conn *conn, const trl_buffer *rest) {
    size_t at = 0U;
    for (;;) {
        size_t taken = 0U;
        int said = closing_frame(conn, rest->data + at, rest->length - at, &taken);
        /* Bytes after the last whole frame are a frame the server broke
           off, as turborel-client's reader finds it. */
        if (said < 0 && at < rest->length) {
            trl_failure_broken(&conn->failure, "the server closed the connection within a message");
            return TRL_FAILED;
        }
        if (said < 0) {
            return TRL_OK;
        }
        if (said == 0) {
            return TRL_FAILED;
        }
        at += taken;
    }
}

/* Sends Terminate, and reads what the server sends until it closes. */
static trl_status terminate(trl_conn *conn) {
    trl_codec_error error = {0, "", ""};
    if (!trl_encode_bare(&conn->out, TRL_KIND_TERMINATE, &error)) {
        return codec_failed(conn, &error);
    }
    if (!trl_conn_send(conn)) {
        return TRL_FAILED;
    }
    uint32_t within = conn->read_ms == TRL_NO_LIMIT ? TRL_TERMINATE_WITHIN_MS : conn->read_ms;
    if (conn->transport.ops->bound != NULL && !conn->transport.ops->bound(&conn->transport, within)) {
        char message[TRL_FAILURE_MESSAGE_BYTES];
        trl_format(message, sizeof message, "cannot bound how long the connection waits: %s",
                   conn->transport.error.text);
        trl_failure_broken(&conn->failure, message);
        return TRL_FAILED;
    }
    trl_buffer rest;
    trl_buffer_init(&rest);
    trl_status said = read_rest(conn, &rest, (size_t)conn->max_body + TRL_FRAME_HEADER_BYTES)
                          ? closing_said(conn, &rest)
                          : TRL_FAILED;
    trl_buffer_free(&rest);
    return said;
}

trl_status trl_conn_terminate(trl_conn *conn) {
    if (conn == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    trl_status ended = terminate(conn);
    trl_transport_close(&conn->transport);
    if (!conn->lost) {
        trl_failure_broken(&conn->lost_by, "the connection was terminated");
        conn->lost = true;
    }
    return ended;
}

trl_status trl_conn_close(trl_conn *conn) {
    if (conn == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    if (conn->lost) {
        /* Nothing to end: a session whose connection was lost was rolled
           back by the server. */
        trl_transport_close(&conn->transport);
        return TRL_OK;
    }
    if (conn->active) {
        trl_result *result = NULL;
        bool rolled_back = trl_query(conn, "ROLLBACK", &result) == TRL_OK;
        trl_result_free(result);
        if (!rolled_back) {
            /* Never Terminate with the transaction maybe open, which
               SESSION.COMMIT_AT_END could commit: the connection dropped
               instead, which the server rolls back; one already broken
               the same, its failure no failure of the close. */
            bool broken = conn->lost;
            trl_transport_close(&conn->transport);
            if (!conn->lost) {
                trl_conn_lose(conn, &conn->failure);
            }
            return broken ? TRL_OK : TRL_FAILED;
        }
    }
    return trl_conn_terminate(conn);
}

void trl_conn_free(trl_conn *conn) {
    if (conn == NULL) {
        return;
    }
    trl_transport_close(&conn->transport);
    trl_target_free(conn->reach);
    free(conn->authorization);
    free(conn->server);
    for (size_t i = 0U; i < conn->granted_count; ++i) {
        free(conn->granted[i]);
    }
    free((void *)conn->granted);
    for (size_t i = 0U; i < conn->setting_count; ++i) {
        free(conn->settings[i].name);
        free(conn->settings[i].value);
    }
    free(conn->settings);
    free(conn->input);
    trl_buffer_free(&conn->body);
    trl_buffer_free(&conn->inflated);
    trl_buffer_free(&conn->out);
    trl_buffer_free(&conn->compressed_out);
    trl_arena_free(&conn->arena);
    trl_failure_clear(&conn->failure);
    trl_failure_clear(&conn->lost_by);
    trl_conn_free_told(conn);
    trl_statements_let_go(conn);
    free(conn->released);
    trl_cancel_gate_release(conn->cancel_gate);
    trl_cleanse(conn->key, sizeof conn->key);
    free(conn);
}
