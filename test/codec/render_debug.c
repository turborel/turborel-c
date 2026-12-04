/**
 * @file render_debug.c
 * @brief The routine debugger's replies written as text, each field they
 * hold, for the sample frames' tests [PROTOCOL Debugged 'V']
 * [PROTOCOL Event 'W'].
 */
#include "codec/buffer.h"
#include "codec/debug.h"
#include "codec/replies.h"
#include "render.h"

#include <stdint.h>

/* A schema and a name, as SQL qualifies the name. */
static void put_qualified(text *t, trl_slice schema, trl_slice name) {
    put_slice(t, schema);
    put(t, ".");
    put_slice(t, name);
}

/* `before`, then `s` in quotes. */
static void put_quoted(text *t, const char *before, trl_slice s) {
    put(t, before);
    put(t, "'");
    put_slice(t, s);
    put(t, "'");
}

/* A breakpoint: its number, routine, line and condition. */
static void put_breakpoint(text *t, const trl_wire_breakpoint *b) {
    put_u64(t, b->number);
    put(t, " ");
    put_qualified(t, b->schema, b->name);
    put(t, " line ");
    put_u64(t, b->line);
    if (b->conditioned) {
        put(t, " if ");
        put_slice(t, b->condition);
    }
}

/* A frame's parameters or variables: each name, type and value. */
static void put_named(text *t, const char *what, const trl_wire_named *named, uint32_t count) {
    put(t, what);
    put(t, " (");
    for (uint32_t i = 0U; i < count; ++i) {
        put(t, i == 0U ? "" : "; ");
        put_slice(t, named[i].name);
        put(t, " ");
        put_slice(t, named[i].type);
        put(t, " ");
        put_value(t, &named[i].value);
    }
    put(t, ")");
}

/* A frame: its origin, visibility, place, line, and what it holds. */
static void put_frame(text *t, const trl_wire_frame *f) {
    static const char *const kinds[] = {"procedure", "function", "trigger"};
    if (f->has_origin) {
        put(t, f->kind < sizeof kinds / sizeof kinds[0] ? kinds[f->kind] : "?");
        put(t, " ");
        put_qualified(t, f->specific_schema, f->specific_name);
        put(t, "/");
        put_qualified(t, f->schema, f->name);
    } else {
        put(t, "direct");
    }
    put(t, f->visible ? " visible" : " hidden");
    if (f->has_place) {
        put(t, " place ");
        put_u64(t, f->place);
    }
    if (f->has_line) {
        put(t, " line ");
        put_u64(t, f->line);
        put(t, ":");
        put_u64(t, f->column);
    }
    put_named(t, " parameters", f->parameters, f->parameter_count);
    put_named(t, " variables", f->variables, f->variable_count);
    put(t, " cursors (");
    for (uint32_t i = 0U; i < f->cursor_count; ++i) {
        put(t, i == 0U ? "" : "; ");
        put_slice(t, f->cursors[i].name);
        put_quoted(t, f->cursors[i].open ? " open " : " closed ", f->cursors[i].query);
    }
    put(t, ")");
}

/* A pause: its number, its reason, its condition's error if it failed, then its frames, the outermost first. */
static void put_pause(text *t, const trl_wire_pause *p) {
    put(t, "pause ");
    put_u64(t, p->number);
    put(t, " ");
    if (p->reason == 0U) {
        put(t, "breakpoint ");
        put_u64(t, p->breakpoint);
    } else {
        put(t, "step");
    }
    if (p->failed) {
        put_quoted(t, " failed ", p->error);
    }
    put(t, " frames (");
    for (uint32_t i = 0U; i < p->frame_count; ++i) {
        put(t, i == 0U ? "" : "; ");
        put_frame(t, &p->frames[i]);
    }
    put(t, ")");
}

void put_debugged(text *t, const trl_reply *r) {
    const trl_debugged *d = &r->as.debugged;
    put(t, "Debugged ");
    if (d->what == TRL_DEBUGGED_CONNECTION) {
        put(t, "connection ");
        put_u64(t, d->connection);
    } else if (d->what == TRL_DEBUGGED_BREAKPOINT) {
        put(t, "breakpoint ");
        put_breakpoint(t, &d->breakpoint);
    } else if (d->what == TRL_DEBUGGED_BREAKPOINTS) {
        put(t, "breakpoints (");
        for (uint32_t i = 0U; i < d->breakpoint_count; ++i) {
            put(t, i == 0U ? "" : "; ");
            put_breakpoint(t, &d->breakpoints[i]);
        }
        put(t, ")");
    } else if (d->what == TRL_DEBUGGED_TEXT) {
        put(t, "text ");
        put_qualified(t, d->text_schema, d->text_name);
        put_quoted(t, " ", d->text);
    } else if (d->paused) {
        put(t, "stack ");
        put_pause(t, &d->pause);
    } else {
        put(t, "running");
    }
}

void put_event(text *t, const trl_reply *r) {
    static const char *const said[] = {"paused ", "timed out", "canceled", "ended"};
    put(t, "Event ");
    put(t, r->as.event.what < sizeof said / sizeof said[0] ? said[r->as.event.what] : "?");
    if (r->as.event.what == TRL_EVENT_PAUSED) {
        put_pause(t, &r->as.event.pause);
    }
}
