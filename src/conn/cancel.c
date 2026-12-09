/**
 * @file cancel.c
 * @brief Cancel [PROTOCOL Cancel 'Z'] [CLIENT Running statements]: the
 * key a connection's Ready gave, sent alone over a connection of its own
 * to the same target, which the server closes with no reply.
 */
#include "auth/crypto.h"
#include "codec/buffer.h"
#include "codec/error.h"
#include "codec/requests.h"
#include "conn/cancel_gate.h"
#include "conn/conn.h"
#include "conn/target.h"
#include "failure.h"
#include "format.h"
#include "memory.h"
#include "net/tls.h"
#include "net/transport.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct trl_canceller {
    trl_target *target;
    uint8_t key[TRL_CANCEL_KEY_BYTES];
    trl_failure failure;
    /* The gate it shares with its connection, held. */
    trl_cancel_gate *gate;
};

/* The connection's gate, made on its thread if it has none; null if it
   cannot be made. */
static trl_cancel_gate *gate_of(trl_conn *conn) {
    if (conn->cancel_gate == NULL) {
        conn->cancel_gate = trl_cancel_gate_new();
    }
    return conn->cancel_gate;
}

trl_status trl_conn_call_begin(trl_conn *conn, uint64_t *ticket) {
    if (ticket != NULL) {
        *ticket = 0U;
    }
    if (conn == NULL || ticket == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    trl_cancel_gate *gate = gate_of(conn);
    if (gate == NULL) {
        return TRL_NO_MEMORY;
    }
    *ticket = trl_cancel_gate_begin(gate);
    return TRL_OK;
}

void trl_conn_call_end(trl_conn *conn, uint64_t ticket) {
    if (conn != NULL && conn->cancel_gate != NULL) {
        trl_cancel_gate_end(conn->cancel_gate, ticket);
    }
}

trl_status trl_canceller_new(trl_conn *conn, trl_canceller **out) {
    if (out == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (conn == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    if (conn->reach == NULL || !conn->has_key) {
        trl_failure_set(&conn->failure, TRL_SQLCODE_API, TRL_SQLSTATE_API,
                        conn->reach == NULL ? "a connection over the program's own stream has no canceller"
                                            : "a connection that never logged in has no canceller");
        return TRL_FAILED;
    }
    trl_cancel_gate *gate = gate_of(conn);
    trl_canceller *canceller = gate == NULL ? NULL : trl_calloc(1U, sizeof *canceller);
    if (canceller == NULL) {
        return TRL_NO_MEMORY;
    }
    canceller->target = trl_target_clone(conn->reach);
    if (canceller->target == NULL) {
        free(canceller);
        return TRL_NO_MEMORY;
    }
    memcpy(canceller->key, conn->key, sizeof canceller->key);
    trl_failure_init(&canceller->failure);
    trl_cancel_gate_hold(gate);
    canceller->gate = gate;
    *out = canceller;
    return TRL_OK;
}

/* Says why a send or receive failed, as turborel-client's canceller says
   it: what the system said, a wait run out not told apart. */
static void plain_failure(trl_failure *failure, const char *what, const trl_io_error *error) {
    char message[TRL_FAILURE_MESSAGE_BYTES];
    trl_format(message, sizeof message, "cannot %s: %s", what, error->text);
    trl_failure_broken(failure, message);
}

/* Sends the Cancel over a connection of its own, and waits for the server
   to close it, as the server does once the statement running is marked
   canceled. */
static trl_status sent(trl_canceller *canceller, uint32_t within_ms) {
    trl_transport transport;
    trl_tls_channel channel;
    if (!trl_target_open(canceller->target, within_ms, &transport, &channel, &canceller->failure)) {
        return TRL_FAILED;
    }
    trl_tls_channel_free(&channel);
    trl_buffer request;
    trl_buffer_init(&request);
    trl_codec_error error = {0, "", ""};
    trl_slice key = {canceller->key, sizeof canceller->key};
    bool sent =
        trl_encode_cancel(&request, key, &error) && trl_transport_write_all(&transport, request.data, request.length);
    trl_cleanse(request.data, request.length);
    trl_buffer_free(&request);
    if (!sent) {
        if (error.sqlcode != 0) {
            trl_failure_from_codec(&canceller->failure, &error);
        } else {
            plain_failure(&canceller->failure, "send", &transport.error);
        }
        trl_transport_close(&transport);
        return TRL_FAILED;
    }
    uint8_t rest[TRL_CANCEL_KEY_BYTES];
    int64_t got = 0;
    do {
        got = transport.ops->read(&transport, rest, sizeof rest);
    } while (got > 0);
    if (got < 0) {
        plain_failure(&canceller->failure, "receive", &transport.error);
    }
    trl_transport_close(&transport);
    return got < 0 ? TRL_FAILED : TRL_OK;
}

/* Cancels the call of `ticket` while it runs, or whatever runs of
   `ticket` 0, the connection sending nothing more until the server has it;
   TRL_OK, sending nothing, if that call has ended or another Cancel is in
   flight. */
static trl_status gated(trl_canceller *canceller, uint64_t ticket, uint32_t within_ms) {
    if (!trl_cancel_gate_take(canceller->gate, ticket)) {
        return TRL_OK;
    }
    trl_status cancelled = sent(canceller, within_ms);
    trl_cancel_gate_done(canceller->gate);
    return cancelled;
}

trl_status trl_cancel_within(trl_canceller *canceller, uint32_t within_ms) {
    return canceller == NULL ? TRL_INVALID_ARGUMENT : gated(canceller, 0U, within_ms);
}

trl_status trl_cancel_call(trl_canceller *canceller, uint64_t ticket) {
    if (canceller == NULL || ticket == 0U) {
        return TRL_INVALID_ARGUMENT;
    }
    return gated(canceller, ticket, TRL_CANCEL_WITHIN_MS);
}

trl_status trl_cancel(trl_canceller *canceller) {
    return trl_cancel_within(canceller, TRL_CANCEL_WITHIN_MS);
}

const trl_failure *trl_canceller_failure(const trl_canceller *canceller) {
    return canceller == NULL ? NULL : &canceller->failure;
}

void trl_canceller_free(trl_canceller *canceller) {
    if (canceller == NULL) {
        return;
    }
    trl_target_free(canceller->target);
    trl_failure_clear(&canceller->failure);
    trl_cancel_gate_release(canceller->gate);
    trl_cleanse(canceller, sizeof *canceller);
    free(canceller);
}
