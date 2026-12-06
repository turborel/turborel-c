/**
 * @file tls_made.c
 * @brief The TLS a connection of settings is made with: the checks its mode
 * asks, the authorities it trusts, and the certificate it presents
 * [CLIENT TLS by mode].
 */
#include "failure.h"
#include "format.h"
#include "net/tls.h"
#include "settings/settings.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* The certificate checks of a TLS mode. */
static trl_tls_checks checks_of(trl_tls_mode mode) {
    if (mode == TRL_TLS_VERIFY_FULL) {
        return TRL_CHECKS_FULL;
    }
    return mode == TRL_TLS_VERIFY_CA ? TRL_CHECKS_AUTHORITY : TRL_CHECKS_NONE;
}

/* Copies the TLS settings' failure, or memory not had of none made. */
static bool tls_failed(const trl_tls *tls, trl_failure *failure) {
    if (tls == NULL) {
        trl_failure_no_memory(failure);
    } else {
        trl_failure_copy(failure, trl_tls_failure(tls));
    }
    return false;
}

/* Trusts the authorities the settings name, of a mode that checks the
   server's certificate: one at least. */
static bool trusted(const trl_settings *settings, trl_tls *tls, trl_failure *failure) {
    const char *roots = settings->laid[TRL_KEY_TLS_ROOTS];
    if (roots != NULL && trl_tls_trust_file(tls, roots) != TRL_OK) {
        return tls_failed(tls, failure);
    }
    if (settings->system_roots && trl_tls_trust_platform(tls) != TRL_OK) {
        return tls_failed(tls, failure);
    }
    if (roots == NULL && !settings->system_roots) {
        char message[TRL_FAILURE_MESSAGE_BYTES];
        trl_format(message, sizeof message,
                   "no certificate authority is trusted, and tls_mode %s verifies the server's certificate: name "
                   "the PEM file of the authority that signed it by tls_roots, or trust the platform's by "
                   "tls_system_roots, or choose a weaker tls_mode knowingly, as require, which encrypts without "
                   "verifying, or disable, which is plain TCP",
                   settings->tls_mode == TRL_TLS_VERIFY_CA ? "verify-ca" : "verify-full");
        trl_failure_broken(failure, message);
        return false;
    }
    return true;
}

/* Presents the certificate the settings name, if any, with its key. */
static bool presented(const trl_settings *settings, trl_tls *tls, trl_failure *failure) {
    if (settings->chain_pem != NULL) {
        return trl_tls_present_pem(tls, settings->chain_pem, settings->chain_length, settings->key_pem,
                                   settings->key_length) == TRL_OK ||
               tls_failed(tls, failure);
    }
    const char *chain = settings->laid[TRL_KEY_TLS_CERTIFICATE];
    const char *key = settings->laid[TRL_KEY_TLS_KEY];
    if (chain == NULL) {
        return true;
    }
    if (key == NULL) {
        trl_failure_broken(failure, "a client certificate is presented with its key, and none is named");
        return false;
    }
    return trl_tls_present(tls, chain, key) == TRL_OK || tls_failed(tls, failure);
}

/* The TLS the settings' mode makes, if any, trusting and presenting what
   they name; false, with why, if it cannot be made. */
bool trl_settings_tls_made(const trl_settings *settings, trl_tls **out, trl_failure *failure) {
    *out = NULL;
    /* A Unix socket or a named pipe uses no TLS, so settings of local
       hosts alone make none, and need no authority trusted, whatever the
       mode (turborel's RULES.md D3210), unless they name a range, whose
       writer a node may send the connection on to over TCP. */
    bool any_tcp = settings->range != 0U;
    for (size_t i = 0U; i < settings->host_count; ++i) {
        any_tcp = any_tcp || !settings->hosts[i].local;
    }
    if (settings->tls_mode == TRL_TLS_DISABLE || !any_tcp) {
        return true;
    }
#ifndef TRL_HAVE_TLS
    if (settings->tls_mode == TRL_TLS_PREFER) {
        return true;
    }
#endif
    if (trl_tls_new(out) != TRL_OK) {
        return tls_failed(*out, failure);
    }
    const char *version = settings->laid[TRL_KEY_TLS_LEAST_VERSION];
    const char *groups = settings->laid[TRL_KEY_TLS_KEY_EXCHANGE];
    if ((version != NULL && trl_tls_least_version(*out, version) != TRL_OK) ||
        (groups != NULL && trl_tls_key_exchange(*out, groups) != TRL_OK)) {
        return tls_failed(*out, failure);
    }
    bool verifies = settings->tls_mode == TRL_TLS_VERIFY_CA || settings->tls_mode == TRL_TLS_VERIFY_FULL;
    if ((verifies && !trusted(settings, *out, failure)) || !presented(settings, *out, failure)) {
        return false;
    }
    trl_tls_set_checks(*out, checks_of(settings->tls_mode));
    return true;
}
