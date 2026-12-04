/**
 * @file tls_settings.c
 * @brief TLS settings [CLIENT Connecting]: the authorities trusted, of a
 * PEM file, the platform's or both, and the certificate presented, of
 * files or held in memory; TLS 1.3 alone unless 1.2 is allowed, the key
 * exchange groups offered in order, those the TLS library lacks left out;
 * the server's certificate and name checked, as turborel-client's TLS
 * checks them.
 */
#include "codec/error.h"
#include "failure.h"
#include "format.h"
#include "memory.h"
#include "net/tls.h"
#include "net/tls_roots.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The key exchange groups offered unless told [CLIENT Connecting]. */
#define TRL_KEY_EXCHANGE_DEFAULT "X25519MLKEM768,X25519,SECP256R1,SECP384R1"
/* The most groups a list names, and the longest a list of the TLS library's names is. */
#define TRL_GROUPS_MOST 16U
#define TRL_GROUP_LIST_BYTES 256U
#define TRL_GROUP_NAME_BYTES 32U
/* The SQLSTATE of settings no connection can be made by. */
#define TRL_SQLSTATE_UNABLE "08001"

/* Each group the protocol's settings name, and the TLS library's name of it. */
static const struct {
    const char *named;
    const char *library;
} groups[] = {
    {"X25519MLKEM768", "X25519MLKEM768"},
    {"SECP256R1MLKEM768", "SecP256r1MLKEM768"},
    {"MLKEM768", "MLKEM768"},
    {"MLKEM1024", "MLKEM1024"},
    {"X25519", "X25519"},
    {"SECP256R1", "P-256"},
    {"SECP384R1", "P-384"},
};

/* The TLS library's name of the group `named`, of `length` octets; null if no group is so named. */
static const char *group_of(const char *named, size_t length) {
    for (size_t i = 0U; i < sizeof groups / sizeof groups[0]; ++i) {
        if (strlen(groups[i].named) == length && strncmp(groups[i].named, named, length) == 0) {
            return groups[i].library;
        }
    }
    return NULL;
}

bool trl_tls_groups_known(const char *list) {
    size_t count = 0U;
    for (const char *at = list; *at != '\0';) {
        const char *comma = strchr(at, ',');
        size_t length = comma == NULL ? strlen(at) : (size_t)(comma - at);
        if (group_of(at, length) == NULL || ++count > TRL_GROUPS_MOST) {
            return false;
        }
        at += length + (comma == NULL ? 0U : 1U);
    }
    return count > 0U;
}

#ifdef TRL_HAVE_TLS

/* The TLS library's and the platforms' headers declare more than the
   include checker can map to their own names (R-LINT-3). */
// NOLINTBEGIN(misc-include-cleaner)
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>

struct trl_tls {
    SSL_CTX *context;
    trl_failure failure;
    /* Whether any authority is trusted, as a target needs. */
    bool trusts;
    /* Whether a target holds the context, which then changes no more. */
    bool shared;
    /* How the server's certificate is checked. */
    trl_tls_checks checks;
};

/* Says what the TLS library's last error was, its queue then emptied. */
static void library_said(char *out, size_t capacity) {
    unsigned long code = ERR_get_error();
    const char *reason = code == 0U ? NULL : ERR_reason_error_string(code);
    trl_format(out, capacity, "%s", reason == NULL ? "the TLS library gave no reason" : reason);
    ERR_clear_error();
}

/* Fails as turborel-client does: "what path: why", SQLSTATE 08006. */
static trl_status failed(trl_tls *tls, const char *what, const char *path) {
    char why[TRL_FAILURE_MESSAGE_BYTES];
    library_said(why, sizeof why);
    char message[TRL_FAILURE_MESSAGE_BYTES];
    trl_format(message, sizeof message, "%s %s: %s", what, path, why);
    trl_failure_broken(&tls->failure, message);
    return TRL_FAILED;
}

trl_status trl_tls_new(trl_tls **out) {
    if (out == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    *out = NULL;
    trl_tls *tls = trl_calloc(1U, sizeof *tls);
    if (tls == NULL) {
        return TRL_NO_MEMORY;
    }
    trl_failure_init(&tls->failure);
    *out = tls;
    ERR_clear_error();
    tls->context = SSL_CTX_new(TLS_client_method());
    if (tls->context == NULL || SSL_CTX_set_min_proto_version(tls->context, TLS1_3_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(tls->context, TLS1_3_VERSION) != 1) {
        return failed(tls, "cannot make TLS", "settings");
    }
    SSL_CTX_set_verify(tls->context, SSL_VERIFY_PEER, NULL);
    return trl_tls_key_exchange(tls, TRL_KEY_EXCHANGE_DEFAULT);
}

/* Whether the settings may change: made, and held by no target. */
static trl_status changeable(trl_tls *tls) {
    if (tls->context == NULL) {
        return TRL_FAILED;
    }
    if (tls->shared) {
        trl_failure_set(&tls->failure, TRL_SQLCODE_API, TRL_SQLSTATE_API, "TLS settings a target holds change no more");
        return TRL_FAILED;
    }
    return TRL_OK;
}

/* Adds each certificate of a PEM file to the store; how many. */
static size_t add_each(X509_STORE *store, BIO *file) {
    size_t added = 0U;
    X509 *certificate = NULL;
    while ((certificate = PEM_read_bio_X509(file, NULL, NULL, NULL)) != NULL) {
        if (X509_STORE_add_cert(store, certificate) == 1) {
            ++added;
        }
        X509_free(certificate);
    }
    return added;
}

trl_status trl_tls_trust_file(trl_tls *tls, const char *path) {
    if (tls == NULL || path == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    trl_status open = changeable(tls);
    if (open != TRL_OK) {
        return open;
    }
    ERR_clear_error();
    BIO *file = BIO_new_file(path, "r");
    if (file == NULL) {
        return failed(tls, "cannot read", path);
    }
    size_t added = add_each(SSL_CTX_get_cert_store(tls->context), file);
    BIO_free(file);
    ERR_clear_error();
    if (added == 0U) {
        char message[TRL_FAILURE_MESSAGE_BYTES];
        trl_format(message, sizeof message, "%s holds no certificate", path);
        trl_failure_broken(&tls->failure, message);
        return TRL_FAILED;
    }
    tls->trusts = true;
    return TRL_OK;
}

trl_status trl_tls_trust_platform(trl_tls *tls) {
    if (tls == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    trl_status open = changeable(tls);
    if (open != TRL_OK) {
        return open;
    }
    ERR_clear_error();
    char why[TRL_FAILURE_MESSAGE_BYTES];
    size_t added = trl_tls_roots_add(SSL_CTX_get_cert_store(tls->context), why, sizeof why);
    ERR_clear_error();
    if (added == 0U) {
        char message[TRL_FAILURE_MESSAGE_BYTES];
        trl_format(message, sizeof message, "cannot trust the platform's certificate authorities: %s",
                   why[0] != '\0' ? why : "it holds none");
        trl_failure_broken(&tls->failure, message);
        return TRL_FAILED;
    }
    tls->trusts = true;
    return TRL_OK;
}

trl_status trl_tls_present(trl_tls *tls, const char *chain, const char *key) {
    if (tls == NULL || chain == NULL || key == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    trl_status open = changeable(tls);
    if (open != TRL_OK) {
        return open;
    }
    ERR_clear_error();
    if (SSL_CTX_use_certificate_chain_file(tls->context, chain) != 1) {
        return failed(tls, "cannot read", chain);
    }
    if (SSL_CTX_use_PrivateKey_file(tls->context, key, SSL_FILETYPE_PEM) != 1) {
        return failed(tls, "cannot read", key);
    }
    if (SSL_CTX_check_private_key(tls->context) != 1) {
        return failed(tls, "cannot present", chain);
    }
    return TRL_OK;
}

trl_status trl_tls_present_pem(trl_tls *tls, const char *chain, size_t chain_length, const char *key,
                               size_t key_length) {
    if (tls == NULL || chain == NULL || key == NULL || chain_length > INT32_MAX || key_length > INT32_MAX) {
        return TRL_INVALID_ARGUMENT;
    }
    trl_status open = changeable(tls);
    if (open != TRL_OK) {
        return open;
    }
    ERR_clear_error();
    BIO *chain_bio = BIO_new_mem_buf(chain, (int)chain_length);
    BIO *key_bio = BIO_new_mem_buf(key, (int)key_length);
    X509 *leaf = chain_bio == NULL ? NULL : PEM_read_bio_X509(chain_bio, NULL, NULL, NULL);
    EVP_PKEY *private_key = key_bio == NULL ? NULL : PEM_read_bio_PrivateKey(key_bio, NULL, NULL, NULL);
    bool used = leaf != NULL && private_key != NULL && SSL_CTX_use_certificate(tls->context, leaf) == 1 &&
                SSL_CTX_use_PrivateKey(tls->context, private_key) == 1;
    X509 *more = NULL;
    /* The chain's further certificates, after the client's, which the context then owns. */
    while (used && (more = PEM_read_bio_X509(chain_bio, NULL, NULL, NULL)) != NULL) {
        used = SSL_CTX_add_extra_chain_cert(tls->context, more) == 1;
        if (!used) {
            X509_free(more);
        }
    }
    used = used && SSL_CTX_check_private_key(tls->context) == 1;
    X509_free(leaf);
    EVP_PKEY_free(private_key);
    BIO_free(chain_bio);
    BIO_free(key_bio);
    if (!used) {
        return failed(tls, "cannot present", "the certificate held in memory");
    }
    ERR_clear_error();
    return TRL_OK;
}

trl_status trl_tls_least_version(trl_tls *tls, const char *version) {
    if (tls == NULL || version == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    trl_status open = changeable(tls);
    if (open != TRL_OK) {
        return open;
    }
    bool twelve = strcmp(version, "1.2") == 0;
    if (!twelve && strcmp(version, "1.3") != 0) {
        trl_failure_set(&tls->failure, TRL_SQLCODE_CONNECTION, TRL_SQLSTATE_UNABLE,
                        "tls_least_version takes 1.2 or 1.3");
        return TRL_FAILED;
    }
    return SSL_CTX_set_min_proto_version(tls->context, twelve ? TLS1_2_VERSION : TLS1_3_VERSION) == 1
               ? TRL_OK
               : failed(tls, "cannot take TLS", version);
}

/* Appends `name` and a separator to `list`, of `capacity`; whether it fit. */
static bool listed(char *list, size_t capacity, const char *name) {
    size_t used = strlen(list);
    size_t length = strlen(name);
    /* The separator before it and the null after. */
    if (used + 1U + length + 1U > capacity) {
        return false;
    }
    if (used > 0U) {
        list[used++] = ':';
    }
    memcpy(list + used, name, length + 1U);
    return true;
}

trl_status trl_tls_key_exchange(trl_tls *tls, const char *list) {
    if (tls == NULL || list == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    trl_status open = changeable(tls);
    if (open != TRL_OK) {
        return open;
    }
    if (!trl_tls_groups_known(list)) {
        trl_failure_set(&tls->failure, TRL_SQLCODE_CONNECTION, TRL_SQLSTATE_UNABLE,
                        "tls_key_exchange names groups of X25519MLKEM768, SECP256R1MLKEM768, "
                        "MLKEM768, MLKEM1024, X25519, SECP256R1 and SECP384R1, by commas");
        return TRL_FAILED;
    }
    /* Each group the TLS library has, in the order given; one it lacks, as
       a TLS library without ML-KEM lacks those, left out. */
    char offered[TRL_GROUP_LIST_BYTES] = "";
    for (const char *at = list; *at != '\0';) {
        const char *comma = strchr(at, ',');
        size_t length = comma == NULL ? strlen(at) : (size_t)(comma - at);
        char library[TRL_GROUP_NAME_BYTES];
        trl_format(library, sizeof library, "%s", group_of(at, length));
        if (SSL_CTX_set1_groups_list(tls->context, library) == 1) {
            (void)listed(offered, sizeof offered, library);
        }
        at += length + (comma == NULL ? 0U : 1U);
    }
    ERR_clear_error();
    if (offered[0] == '\0' || SSL_CTX_set1_groups_list(tls->context, offered) != 1) {
        ERR_clear_error();
        trl_failure_set(&tls->failure, TRL_SQLCODE_CONNECTION, TRL_SQLSTATE_UNABLE,
                        "the TLS library has none of the key exchange groups tls_key_exchange names");
        return TRL_FAILED;
    }
    return TRL_OK;
}

bool trl_tls_at_most_tls12(trl_tls *tls) {
    return changeable(tls) == TRL_OK && SSL_CTX_set_min_proto_version(tls->context, TLS1_2_VERSION) == 1 &&
           SSL_CTX_set_max_proto_version(tls->context, TLS1_2_VERSION) == 1;
}

/* Takes a certificate whose only fault is its name, as `verify-ca` does. */
static int of_any_name(int verified, X509_STORE_CTX *store) {
    int error = X509_STORE_CTX_get_error(store);
    return verified == 1 || error == X509_V_ERR_HOSTNAME_MISMATCH || error == X509_V_ERR_IP_ADDRESS_MISMATCH ? 1 : 0;
}

void trl_tls_set_checks(trl_tls *tls, trl_tls_checks checks) {
    if (changeable(tls) != TRL_OK) {
        return;
    }
    tls->checks = checks;
    if (checks == TRL_CHECKS_NONE) {
        SSL_CTX_set_verify(tls->context, SSL_VERIFY_NONE, NULL);
    } else {
        SSL_CTX_set_verify(tls->context, SSL_VERIFY_PEER, checks == TRL_CHECKS_AUTHORITY ? of_any_name : NULL);
    }
}

void *trl_tls_hold(trl_tls *tls, trl_failure *failure) {
    if (tls->context == NULL) {
        trl_failure_copy(failure, &tls->failure);
        return NULL;
    }
    if (!tls->trusts && tls->checks != TRL_CHECKS_NONE) {
        trl_failure_broken(failure, "no certificate authority is trusted: name a file of them, or the platform's");
        return NULL;
    }
    if (SSL_CTX_up_ref(tls->context) != 1) {
        trl_failure_no_memory(failure);
        return NULL;
    }
    tls->shared = true;
    return tls->context;
}

void *trl_tls_context_hold(void *context) {
    return SSL_CTX_up_ref((SSL_CTX *)context) == 1 ? context : NULL;
}

void trl_tls_release(void *context) {
    SSL_CTX_free((SSL_CTX *)context);
}

void trl_tls_free(trl_tls *tls) {
    if (tls == NULL) {
        return;
    }
    SSL_CTX_free(tls->context);
    trl_failure_clear(&tls->failure);
    free(tls);
}
// NOLINTEND(misc-include-cleaner)

#else

struct trl_tls {
    trl_failure failure;
};

trl_status trl_tls_new(trl_tls **out) {
    if (out == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    *out = trl_calloc(1U, sizeof **out);
    if (*out == NULL) {
        return TRL_NO_MEMORY;
    }
    trl_failure_init(&(*out)->failure);
    trl_failure_set(&(*out)->failure, TRL_SQLCODE_UNSUPPORTED, TRL_SQLSTATE_UNSUPPORTED,
                    "TLS needs a TLS library, and this library was built without one: build it with one, or choose "
                    "tls_mode disable knowingly");
    return TRL_FAILED;
}

trl_status trl_tls_trust_file(trl_tls *tls, const char *path) {
    return tls == NULL || path == NULL ? TRL_INVALID_ARGUMENT : TRL_FAILED;
}

trl_status trl_tls_trust_platform(trl_tls *tls) {
    return tls == NULL ? TRL_INVALID_ARGUMENT : TRL_FAILED;
}

trl_status trl_tls_present(trl_tls *tls, const char *chain, const char *key) {
    return tls == NULL || chain == NULL || key == NULL ? TRL_INVALID_ARGUMENT : TRL_FAILED;
}

trl_status trl_tls_present_pem(trl_tls *tls, const char *chain, size_t chain_length, const char *key,
                               size_t key_length) {
    (void)chain_length;
    (void)key_length;
    return tls == NULL || chain == NULL || key == NULL ? TRL_INVALID_ARGUMENT : TRL_FAILED;
}

trl_status trl_tls_least_version(trl_tls *tls, const char *version) {
    return tls == NULL || version == NULL ? TRL_INVALID_ARGUMENT : TRL_FAILED;
}

trl_status trl_tls_key_exchange(trl_tls *tls, const char *list) {
    return tls == NULL || list == NULL ? TRL_INVALID_ARGUMENT : TRL_FAILED;
}

bool trl_tls_at_most_tls12(trl_tls *tls) {
    (void)tls;
    return false;
}

void trl_tls_set_checks(trl_tls *tls, trl_tls_checks checks) {
    (void)tls;
    (void)checks;
}

void *trl_tls_hold(trl_tls *tls, trl_failure *failure) {
    trl_failure_copy(failure, &tls->failure);
    return NULL;
}

void *trl_tls_context_hold(void *context) {
    return context;
}

void trl_tls_release(void *context) {
    (void)context;
}

void trl_tls_free(trl_tls *tls) {
    if (tls != NULL) {
        trl_failure_clear(&tls->failure);
        free(tls);
    }
}

#endif

const trl_failure *trl_tls_failure(const trl_tls *tls) {
    return tls == NULL ? NULL : &tls->failure;
}
