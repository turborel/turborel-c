/**
 * @file cancel_gate.c
 * @brief A Cancel names a session's key alone, and the server cancels the
 * statement that session runs as it arrives [PROTOCOL Cancel 'Z']. So a
 * Cancel sent for a statement that ends before it arrives could stop the
 * next. The gate keeps it from doing so: the connection sends no request
 * while a Cancel of it is in flight, so one arriving late finds the
 * statement it was meant for, or none; and a Cancel of a marked call is
 * sent only while that call runs.
 */
#include "conn/cancel_gate.h"

#include "memory.h"
#include "sync.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/* How long a wait for a Cancel in flight sleeps between looks, in
   milliseconds, the Cancel's own bound ending it. */
#define TRL_GATE_LOOK_MS 1000U

struct trl_cancel_gate {
    trl_lock lock;
    trl_wait settled;
    /* The holds of it: its connection's and its cancellers'. */
    size_t holds;
    /* The last ticket given, and the ticket of the call running, 0 if none. */
    uint64_t tickets;
    uint64_t running;
    /* Whether a Cancel of it is in flight. */
    bool in_flight;
};

trl_cancel_gate *trl_cancel_gate_new(void) {
    trl_cancel_gate *gate = trl_calloc(1U, sizeof *gate);
    if (gate == NULL) {
        return NULL;
    }
    if (!trl_lock_init(&gate->lock)) {
        free(gate);
        return NULL;
    }
    if (!trl_wait_init(&gate->settled)) {
        trl_lock_destroy(&gate->lock);
        free(gate);
        return NULL;
    }
    gate->holds = 1U;
    return gate;
}

void trl_cancel_gate_hold(trl_cancel_gate *gate) {
    trl_lock_take(&gate->lock);
    ++gate->holds;
    trl_lock_give(&gate->lock);
}

void trl_cancel_gate_release(trl_cancel_gate *gate) {
    if (gate == NULL) {
        return;
    }
    trl_lock_take(&gate->lock);
    bool last = --gate->holds == 0U;
    trl_lock_give(&gate->lock);
    if (last) {
        trl_wait_destroy(&gate->settled);
        trl_lock_destroy(&gate->lock);
        free(gate);
    }
}

void trl_cancel_gate_before_send(trl_cancel_gate *gate) {
    trl_lock_take(&gate->lock);
    while (gate->in_flight) {
        (void)trl_wait_for(&gate->settled, &gate->lock, TRL_GATE_LOOK_MS);
    }
    trl_lock_give(&gate->lock);
}

uint64_t trl_cancel_gate_begin(trl_cancel_gate *gate) {
    trl_lock_take(&gate->lock);
    uint64_t ticket = ++gate->tickets;
    gate->running = ticket;
    trl_lock_give(&gate->lock);
    return ticket;
}

void trl_cancel_gate_end(trl_cancel_gate *gate, uint64_t ticket) {
    trl_lock_take(&gate->lock);
    if (gate->running == ticket) {
        gate->running = 0U;
    }
    trl_lock_give(&gate->lock);
}

bool trl_cancel_gate_take(trl_cancel_gate *gate, uint64_t ticket) {
    trl_lock_take(&gate->lock);
    bool taken = !gate->in_flight && (ticket == 0U || (ticket == gate->running));
    gate->in_flight = gate->in_flight || taken;
    trl_lock_give(&gate->lock);
    return taken;
}

void trl_cancel_gate_done(trl_cancel_gate *gate) {
    trl_lock_take(&gate->lock);
    gate->in_flight = false;
    trl_wait_wake(&gate->settled);
    trl_lock_give(&gate->lock);
}
