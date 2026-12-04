/**
 * @file tls.h
 * @brief The TLS a connection is reached over [CLIENT Connecting]: the
 * certificate authorities trusted, the certificate presented, of files or
 * held in memory, the least version taken and the key exchange groups
 * offered.
 *
 * A program includes turborel/turborel.h, which includes this.
 */
#ifndef TRL_TLS_H
#define TRL_TLS_H

#include "turborel/base.h"
#include "turborel/failure.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief TLS settings: the certificate authorities trusted, and the
 * certificate the client presents, if any.
 *
 * Each target made of them shares them, so they are set before the
 * first target is made; a change after is refused.
 */
typedef struct trl_tls trl_tls;

/**
 * @brief Makes TLS settings that trust no authority yet, of TLS 1.2 and
 * 1.3, checking the server's certificate and its name.
 *
 * @param out Where the settings go. On TRL_FAILED they are made, holding
 * the failure (a library built without TLS); free them either way.
 * @return TRL_OK; TRL_FAILED; TRL_INVALID_ARGUMENT if `out` is null;
 * TRL_NO_MEMORY, with nothing made.
 */
TRL_API trl_status trl_tls_new(trl_tls **out);

/**
 * @brief Trusts the certificate authorities of a PEM file.
 *
 * @param tls The settings.
 * @param path The file.
 * @return TRL_OK; TRL_FAILED if the file cannot be read or holds no
 * certificate (SQLSTATE 08006); TRL_INVALID_ARGUMENT if a pointer is null.
 */
TRL_API trl_status trl_tls_trust_file(trl_tls *tls, const char *path);

/**
 * @brief Trusts the platform's certificate authorities, as turborel-client
 * takes them: its store, on macOS the keychain's trust settings of the
 * user, the administrator and the system; or the files SSL_CERT_FILE and
 * SSL_CERT_DIR name instead, if either is set, SSL_CERT_DIR a list of
 * directories apart by the platform's separator, each regular file of each
 * read, one that cannot be read passed over.
 *
 * @param tls The settings.
 * @return TRL_OK; TRL_FAILED if they cannot be had; TRL_INVALID_ARGUMENT
 * if `tls` is null.
 */
TRL_API trl_status trl_tls_trust_platform(trl_tls *tls);

/**
 * @brief Presents a certificate chain and its private key, of two PEM
 * files, as the mechanism `certificate` needs.
 *
 * @param tls The settings.
 * @param chain The file of the certificate chain, the client's first.
 * @param key The file of its private key.
 * @return TRL_OK; TRL_FAILED if either cannot be read or the key does not
 * fit the certificate; TRL_INVALID_ARGUMENT if a pointer is null.
 */
TRL_API trl_status trl_tls_present(trl_tls *tls, const char *chain, const char *key);

/**
 * @brief Presents a certificate chain and its private key held in memory,
 * as PEM text, never written to a file, as trl_tls_present() presents
 * those of files.
 *
 * @param tls The settings.
 * @param chain The chain's PEM text, the client's certificate first.
 * @param chain_length Its octets.
 * @param key The private key's PEM text.
 * @param key_length Its octets.
 * @return TRL_OK; TRL_FAILED if either cannot be read or the key does not
 * fit the certificate, or of settings a target holds; TRL_INVALID_ARGUMENT
 * if a pointer is null.
 */
TRL_API trl_status trl_tls_present_pem(trl_tls *tls, const char *chain, size_t chain_length, const char *key,
                                       size_t key_length);

/**
 * @brief The least version of TLS the settings take: "1.3", TLS 1.3 alone,
 * as they take unless told, or "1.2", TLS 1.2 too.
 *
 * @param tls The settings.
 * @param version "1.2" or "1.3".
 * @return TRL_OK; TRL_FAILED of another version (SQLSTATE 08001) or of
 * settings a target holds; TRL_INVALID_ARGUMENT if a pointer is null.
 */
TRL_API trl_status trl_tls_least_version(trl_tls *tls, const char *version);

/**
 * @brief The key exchange groups offered, by commas, in the order
 * preferred, of X25519MLKEM768, SECP256R1MLKEM768, MLKEM768, MLKEM1024,
 * X25519, SECP256R1 and SECP384R1; unless told,
 * X25519MLKEM768,X25519,SECP256R1,SECP384R1. A group the TLS library does
 * not have, as one without ML-KEM lacks those, is left out.
 *
 * @param tls The settings.
 * @param list The groups.
 * @return TRL_OK; TRL_FAILED of a name no group has, or of groups the TLS
 * library has none of (SQLSTATE 08001), or of settings a target holds;
 * TRL_INVALID_ARGUMENT if a pointer is null.
 */
TRL_API trl_status trl_tls_key_exchange(trl_tls *tls, const char *list);

/**
 * @brief The settings' last failure.
 *
 * @param tls The settings.
 * @return The failure, owned by the settings; null if `tls` is null.
 */
TRL_API const trl_failure *trl_tls_failure(const trl_tls *tls);

/**
 * @brief Frees the program's hold of the settings; each target made of
 * them keeps its own.
 *
 * @param tls The settings; null does nothing.
 */
TRL_API void trl_tls_free(trl_tls *tls);

#ifdef __cplusplus
}
#endif

#endif
