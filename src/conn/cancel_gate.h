/**
 * @file cancel_gate.h
 * @brief What keeps a Cancel to the statement it was meant for: a
 * connection sends no request while a Cancel of it is in flight, and a
 * Cancel of a call the program marked is sent only while that call runs
 * [PROTOCOL Cancel 'Z'].
 */
#ifndef TRL_CONN_CANCEL_GATE_H
#define TRL_CONN_CANCEL_GATE_H

#include <stdbool.h>
#include <stdint.h>

/** @brief The gate a connection and its cancellers share. */
typedef struct trl_cancel_gate trl_cancel_gate;

/** @brief A new gate, held once; null if it cannot be made. */
trl_cancel_gate *trl_cancel_gate_new(void);

/** @brief Holds the gate once more, as a canceller made of its connection does. */
void trl_cancel_gate_hold(trl_cancel_gate *gate);

/** @brief Lets go of one hold of the gate, freeing it with the last; null does nothing. */
void trl_cancel_gate_release(trl_cancel_gate *gate);

/** @brief Waits, on the connection's thread, until no Cancel of it is in flight, before it sends a request. */
void trl_cancel_gate_before_send(trl_cancel_gate *gate);

/** @brief Marks a call begun: the ticket a Cancel of it names. */
uint64_t trl_cancel_gate_begin(trl_cancel_gate *gate);

/** @brief Marks the call of `ticket` ended: a Cancel naming it sends nothing from now on. */
void trl_cancel_gate_end(trl_cancel_gate *gate, uint64_t ticket);

/**
 * @brief Whether a Cancel may be sent now, of the call of `ticket` while it
 * runs, or, of `ticket` 0, of whatever runs; if so, it is in flight until
 * trl_cancel_gate_done().
 */
bool trl_cancel_gate_take(trl_cancel_gate *gate, uint64_t ticket);

/** @brief Marks the Cancel in flight ended, the server having closed its connection or the send failed. */
void trl_cancel_gate_done(trl_cancel_gate *gate);

#endif
