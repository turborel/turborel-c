/**
 * @file render.h
 * @brief What render.c and render_debug.c share of writing a reply as
 * text: the text being written, and the helpers that write it.
 */
#ifndef TRL_TEST_CODEC_RENDER_H
#define TRL_TEST_CODEC_RENDER_H

#include "codec/buffer.h"
#include "codec/replies.h"
#include "codec/values.h"

#include <stddef.h>
#include <stdint.h>

/** @brief Text being written, cut short at its capacity. */
typedef struct text {
    char *out;
    size_t capacity;
    size_t length;
} text;

/** @brief Writes `s`. */
void put(text *t, const char *s);

/** @brief Writes the bytes of `s`. */
void put_slice(text *t, trl_slice s);

/** @brief Writes `n` in decimal. */
void put_u64(text *t, uint64_t n);

/** @brief Writes a value: its tag, its text and the fields its text does not show. */
void put_value(text *t, const trl_value *v);

/** @brief Writes a Debugged reply. */
void put_debugged(text *t, const trl_reply *r);

/** @brief Writes an Event. */
void put_event(text *t, const trl_reply *r);

#endif
