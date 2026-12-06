/**
 * @file range.c
 * @brief The range of a cluster a connection names, a whole number from
 * 1, and where a node of the cluster sends a connection on to: a refusal
 * of SQLSTATE 08T03 whose detail is the host and port of the node that
 * writes the range [CLIENT Several servers] (Turborel's RULES.md D3610,
 * D3619).
 */
#include "failure.h"
#include "format.h"
#include "settings/settings.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The SQLSTATE of a connection sent on to the node that writes its range. */
#define TRL_SQLSTATE_SENT_ON "08T03"
/* The brackets about an IPv6 address. */
#define TRL_BRACKETS 2U
/* The base of a port's digits. */
#define TRL_DECIMAL 10U

/* A port of `length` decimal digits at `digits` into `out`; false of none
   or past 65535. */
static bool port_of(const char *digits, size_t length, uint16_t *out) {
    if (length == 0U) {
        return false;
    }
    uint32_t value = 0U;
    for (size_t i = 0U; i < length; ++i) {
        if (digits[i] < '0' || digits[i] > '9') {
            return false;
        }
        value = (value * TRL_DECIMAL) + (uint32_t)(digits[i] - '0');
        if (value > UINT16_MAX) {
            return false;
        }
    }
    *out = (uint16_t)value;
    return true;
}

bool trl_sent_on(const trl_failure *failure, char *name, size_t room, uint16_t *port) {
    if (failure == NULL || strcmp(trl_failure_sqlstate(failure), TRL_SQLSTATE_SENT_ON) != 0) {
        return false;
    }
    const char *address = trl_failure_diagnostic(failure, TRL_DIAGNOSTIC_DETAIL);
    const char *colon = address != NULL ? strrchr(address, ':') : NULL;
    if (colon == NULL || !port_of(colon + 1, strlen(colon + 1), port)) {
        return false;
    }
    const char *start = address;
    size_t length = (size_t)(colon - address);
    /* An IPv6 address is written in brackets, as [::1]:7500. */
    if (length >= TRL_BRACKETS && start[0] == '[' && start[length - 1U] == ']') {
        ++start;
        length -= TRL_BRACKETS;
    }
    if (length == 0U || length >= room) {
        return false;
    }
    memcpy(name, start, length);
    name[length] = '\0';
    return true;
}

/* The base of a range's digits. */
#define TRL_DECIMAL_BASE 10U

/* The range `text` names, a whole number from 1 about which white space
   is passed over, into `settings`; else why, SQLSTATE 08001, before any
   host is tried (Turborel's RULES.md D3619). */
bool trl_settings_range_of(trl_settings *settings, const char *text) {
    settings->range = 0U;
    if (text == NULL) {
        return true;
    }
    const char *at = text;
    while (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r') {
        ++at;
    }
    at += *at == '+' ? 1 : 0;
    uint64_t value = 0U;
    bool digits = *at >= '0' && *at <= '9';
    for (; *at >= '0' && *at <= '9'; ++at) {
        uint64_t digit = (uint64_t)(*at - '0');
        digits = digits && value <= (UINT64_MAX - digit) / TRL_DECIMAL_BASE;
        value = (value * TRL_DECIMAL_BASE) + digit;
    }
    while (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r') {
        ++at;
    }
    if (!digits || *at != '\0' || value == 0U) {
        char message[TRL_FAILURE_MESSAGE_BYTES];
        trl_format(message, sizeof message, "range is %s, not a range: a whole number from 1", text);
        trl_settings_unable(&settings->failure, message);
        return false;
    }
    settings->range = value;
    return true;
}
