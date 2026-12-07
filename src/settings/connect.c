/**
 * @file connect.c
 * @brief Connecting as settings say, to one of several servers [CLIENT
 * Several servers]: each host tried in the order given, or in an order
 * drawn at random for each connection, and each address a host's name
 * resolves to in turn, every step within the connect timeout. A server
 * reached, logged in to and of the role asked is kept; another is left
 * and the next tried. No server kept, the failure says why each was not.
 * TLS is used as the settings' mode says [CLIENT TLS by mode].
 */
#include "auth/crypto.h"
#include "codec/buffer.h"
#include "codec/error.h"
#include "conn/conn.h"
#include "conn/target.h"
#include "failure.h"
#include "format.h"
#include "memory.h"
#include "net/tls.h"
#include "net/transport.h"
#include "settings/settings.h"
#include "sync.h"
#include "turborel/turborel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The multiplier and increment of the generator that orders hosts at
   random (Knuth's MMIX linear congruential generator), and the high bits
   of its state taken for each draw, the low bits being the weakest. */
#define TRL_MULTIPLIER 6364136223846793005ULL
#define TRL_INCREMENT 1442695040888963407ULL
#define TRL_DRAW_SHIFT 33U
/* The connection attributes a program's name and its range are given as,
   and room for a range's digits. */
#define TRL_APPLICATION "application"
#define TRL_RANGE "range"
#define TRL_RANGE_BYTES 24U
/* How many times in a row a refusal of 08T03 is followed to the node it
   names (Turborel's RULES.md D3610). */
#define TRL_SENDS 3U
/* The SQLSTATEs of a refusal that no later round makes again: a range
   that keeps bounds not asked for, and a database waiting for room. */
#define TRL_SQLSTATE_BOUNDS_UNASKED "08T04"
#define TRL_SQLSTATE_WAITING_ROOM "53100"
/* The octets of an SQLSTATE's class. */
#define TRL_CLASS_BYTES 2U
/* The SQLSTATE of a refusal not to be retried [PROTOCOL A refusal not to be retried],
   and of one while the database is opened again, to be made again once it is open. */
#define TRL_SQLSTATE_HELD "08T01"
#define TRL_SQLSTATE_REOPENING "08T02"
/* How much each wait before a round made again grows on the one before. */
#define TRL_WAIT_GROWTH 2U

void trl_shuffle(size_t *order, size_t count, uint64_t seed) {
    uint64_t state = seed;
    for (size_t i = count; i > 1U; --i) {
        state = (state * TRL_MULTIPLIER) + TRL_INCREMENT;
        size_t drawn = (size_t)((state >> TRL_DRAW_SHIFT) % (uint64_t)i);
        size_t swapped = order[i - 1U];
        order[i - 1U] = order[drawn];
        order[drawn] = swapped;
    }
}

/* A seed of the system's randomness; of a library without one, of the
   time and the stack's place. */
static uint64_t seed(void) {
    uint64_t drawn = 0U;
    if (trl_random((uint8_t *)&drawn, sizeof drawn)) {
        return drawn;
    }
    uintptr_t place = (uintptr_t)&drawn;
    return ((uint64_t)time(NULL) << TRL_DRAW_SHIFT) ^ (uint64_t)clock() ^ (uint64_t)place;
}

/* Why each server was not kept: the reasons, the last failure, and the
   one failure of a connection that tried one server; and whether a
   refusal not to be retried ended the trying. */
typedef struct tried {
    trl_buffer reasons;
    size_t count;
    size_t last_at;
    trl_failure last;
    bool held;
    bool reopening;
} tried;

/* Notes that the server at `at` was not kept, and why. */
static void note(tried *t, const char *at, const trl_failure *failure) {
    t->last_at = t->reasons.length;
    if (t->count > 0U) {
        trl_put_text(&t->reasons, "; ");
    }
    trl_put_text(&t->reasons, at);
    trl_put_text(&t->reasons, ": ");
    trl_put_text(&t->reasons, trl_failure_message(failure));
    trl_failure_copy(&t->last, failure);
    ++t->count;
    /* 08T01 is given as the server told it, and no other server tried. */
    t->held = strcmp(trl_failure_sqlstate(failure), TRL_SQLSTATE_HELD) == 0;
    t->reopening = t->reopening || strcmp(trl_failure_sqlstate(failure), TRL_SQLSTATE_REOPENING) == 0;
}

/* Forgets a round's reasons, as the next round begins. */
static void tried_again(tried *t) {
    t->reasons.length = 0U;
    t->count = 0U;
    t->held = false;
    t->reopening = false;
}

/* The failure of a connection none tried gave, into `out`. */
static void none_kept(tried *t, trl_failure *out) {
    if (t->count == 1U || t->held) {
        trl_failure_copy(out, &t->last);
        return;
    }
    bool refused = t->count > 0U && strncmp(trl_failure_sqlstate(&t->last), "28", TRL_CLASS_BYTES) == 0;
    trl_put_u8(&t->reasons, 0U);
    char message[TRL_FAILURE_MESSAGE_BYTES];
    if (t->count == 0U) {
        trl_format(message, sizeof message, "no server is named");
    } else {
        trl_format(message, sizeof message, "no server was kept: %s",
                   t->reasons.state == TRL_BUFFER_OK ? (const char *)t->reasons.data : "");
    }
    if (refused) {
        trl_failure_set(out, TRL_SQLCODE_CONNECTION, TRL_SQLSTATE_INVALID_AUTHORIZATION, message);
    } else {
        trl_settings_unable(out, message);
    }
}

/* A connection under way: the settings, what it asks, its TLS. */
typedef struct attempt {
    const trl_settings *settings;
    const bool *passed;
    bool *not_again;
    trl_conn_options *options;
    trl_tls *tls;
    tried tried;
} attempt;

/* The password of host `host`, whole however long, as turborel-client
   keeps it, into `*out`, the caller's to cleanse and free, and its length;
   `*given` whether one is; false if memory cannot be had. */
static bool password_of(const trl_settings *settings, size_t host, char **out, size_t *length, bool *given) {
    *given = trl_settings_password_for(settings, host, NULL, 0U, length);
    if (!*given) {
        return true;
    }
    *out = trl_malloc(*length + 1U);
    if (*out == NULL || !trl_settings_password_for(settings, host, *out, *length + 1U, NULL)) {
        free(*out);
        *out = NULL;
        return false;
    }
    return true;
}

/* What proves the user at host `host`, over TLS if `secured`: SCRAM of a
   password, else the certificate named or held in memory, else trust; null, with why, of a
   channel binding required that cannot bind (SQLSTATE 28000). */
static trl_mechanism *proof(const attempt *a, size_t host, bool secured, trl_failure *failure) {
    const trl_settings *settings = a->settings;
    size_t length = 0U;
    char *password = NULL;
    bool given = false;
    if (!password_of(settings, host, &password, &length, &given)) {
        trl_failure_no_memory(failure);
        return NULL;
    }
    trl_mechanism *mechanism = NULL;
    bool binds = false;
    trl_status made = TRL_OK;
#ifdef TRL_HAVE_TLS
    if (given) {
        made = trl_mechanism_scram(password, &mechanism);
        made = made == TRL_OK
                   ? trl_mechanism_scram_channel_binding(mechanism, trl_settings_binding_for(settings, true, secured))
                   : made;
        made = made == TRL_OK ? trl_mechanism_scram_key_cache(mechanism, settings->key_cache) : made;
        binds = true;
    }
#else
    if (given) {
        made = trl_mechanism_password(password, &mechanism);
    }
#endif
    if (password != NULL) {
        trl_cleanse((uint8_t *)password, length + 1U);
        free(password);
    }
    if (!given) {
        bool presents = settings->laid[TRL_KEY_TLS_CERTIFICATE] != NULL || settings->chain_pem != NULL;
        made = presents ? trl_mechanism_certificate(&mechanism) : trl_mechanism_trust(&mechanism);
    }
    if (made != TRL_OK) {
        trl_mechanism_free(mechanism);
        trl_failure_no_memory(failure);
        return NULL;
    }
    if (trl_settings_binding_for(settings, binds, secured) == TRL_CHANNEL_BINDING_REQUIRE && !(binds && secured)) {
        trl_mechanism_free(mechanism);
        trl_failure_set(failure, TRL_SQLCODE_CONNECTION, TRL_SQLSTATE_INVALID_AUTHORIZATION,
                        "channel binding is required, and this connection is not bound: SCRAM over TLS alone binds "
                        "one, and channel_binding prefer takes it unbound, chosen knowingly");
        return NULL;
    }
    return mechanism;
}

/* Whether the server is of the role the settings ask; else the connection
   is refused, saying why (SQLSTATE 08001). */
static bool of_role(const trl_settings *settings, trl_conn *conn, trl_failure *failure) {
    if (settings->target == TRL_TARGET_ANY) {
        return true;
    }
    trl_server_role wanted = settings->target == TRL_TARGET_READ_WRITE ? TRL_SERVER_READ_WRITE : TRL_SERVER_READ_ONLY;
    trl_server_role found = TRL_SERVER_UNKNOWN;
    if (trl_conn_role(conn, &found) != TRL_OK) {
        trl_failure_copy(failure, trl_conn_failure(conn));
        return false;
    }
    if (found == wanted) {
        return true;
    }
    static const char *const described[] = {"read-write", "read-only", "of a role this session cannot see"};
    char message[TRL_FAILURE_MESSAGE_BYTES];
    trl_format(message, sizeof message, "the server is %s, and %s is asked", described[found], described[wanted]);
    trl_settings_unable(failure, message);
    return false;
}

/* A connection over `target`, or `plain` if TLS cannot be begun under
   `prefer`, logged in and of the role asked; null, the reason noted, if
   it was not kept. */
static trl_conn *attempted(attempt *a, size_t host, const char *at, const trl_target *target, const trl_target *plain) {
    trl_tls_channel channel;
    bool opened_now = false;
    trl_conn *conn = trl_conn_open(target, plain, a->settings->connect_ms, &channel, &opened_now);
    if (conn == NULL) {
        trl_failure no_memory;
        trl_failure_init(&no_memory);
        trl_failure_no_memory(&no_memory);
        note(&a->tried, at, &no_memory);
        trl_failure_clear(&no_memory);
        return NULL;
    }
    trl_failure why;
    trl_failure_init(&why);
    trl_mechanism *mechanism = opened_now ? proof(a, host, trl_conn_over_tls(conn), &why) : NULL;
    bool kept = mechanism != NULL &&
                trl_conn_log_in(conn, a->settings->laid[TRL_KEY_USER], mechanism, a->options, &channel) == TRL_OK;
    if (mechanism != NULL && !kept) {
        trl_failure_copy(&why, trl_conn_failure(conn));
    }
    kept = kept && of_role(a->settings, conn, &why);
    trl_tls_channel_free(&channel);
    trl_mechanism_free(mechanism);
    if (!kept) {
        note(&a->tried, at, opened_now ? &why : trl_conn_failure(conn));
        trl_failure_clear(&why);
        trl_conn_free(conn);
        return NULL;
    }
    trl_failure_clear(&why);
    return conn;
}

/* A server by its name and port: a host of the settings, or a node a
   refusal sends the connection on to. */
typedef struct named {
    const char *name;
    uint16_t port;
} named;

/* A connection to the address `address` of `to`, of the host at `host`,
   as the settings' TLS mode says, its certificate verified for `to`'s
   name. */
static trl_conn *at_address(attempt *a, size_t host, named to, const trl_address *address) {
    char at[TRL_FAILURE_MESSAGE_BYTES];
    trl_format(at, sizeof at, "%s (%s)", to.name, address->shown);
    const char *server_name = a->settings->laid[TRL_KEY_SERVER_NAME];
    trl_target *plain = NULL;
    trl_target *secured = NULL;
    trl_status made = trl_target_tcp(address->host, to.port, &plain);
    if (made == TRL_OK && a->tls != NULL) {
        made = trl_target_tls(address->host, to.port, server_name != NULL ? server_name : to.name, a->tls, &secured);
    }
    trl_conn *conn = NULL;
    if (made == TRL_OK) {
        bool prefer = a->settings->tls_mode == TRL_TLS_PREFER;
        conn = secured == NULL ? attempted(a, host, at, plain, NULL)
                               : attempted(a, host, at, secured, prefer ? plain : NULL);
    } else {
        const trl_target *failed = secured != NULL ? secured : plain;
        trl_failure no_memory;
        trl_failure_init(&no_memory);
        trl_failure_no_memory(&no_memory);
        note(&a->tried, at, failed != NULL ? trl_target_failure(failed) : &no_memory);
        trl_failure_clear(&no_memory);
    }
    trl_target_free(plain);
    trl_target_free(secured);
    return conn;
}

/* A connection to `to`, of the host at `host`: each address its name
   resolves to in turn. */
static trl_conn *at_named(attempt *a, size_t host, named to) {
    trl_address *addresses = NULL;
    size_t count = 0U;
    trl_io_error error;
    memset(&error, 0, sizeof error);
    if (!trl_tcp_resolve(to.name, to.port, &addresses, &count, &error)) {
        char at[TRL_FAILURE_MESSAGE_BYTES];
        trl_format(at, sizeof at, "%s:%u", to.name, (unsigned int)to.port);
        trl_failure why;
        trl_failure_init(&why);
        trl_io_failed(&why, "resolve the name", &error);
        note(&a->tried, at, &why);
        trl_failure_clear(&why);
        return NULL;
    }
    trl_conn *conn = NULL;
    for (size_t i = 0U; conn == NULL && !a->tried.held && i < count; ++i) {
        conn = at_address(a, host, to, &addresses[i]);
    }
    free(addresses);
    return conn;
}

/* A connection to the host at `host`: its local socket, or each address
   its name resolves to in turn. */
static trl_conn *at_host(attempt *a, size_t host) {
    const trl_host *h = &a->settings->hosts[host];
    if (h->local) {
        trl_target *local = NULL;
        trl_conn *conn = NULL;
        if (trl_target_local(h->name, &local) == TRL_OK) {
            conn = attempted(a, host, h->name, local, NULL);
        } else {
            trl_failure no_memory;
            trl_failure_init(&no_memory);
            trl_failure_no_memory(&no_memory);
            note(&a->tried, h->name, local != NULL ? trl_target_failure(local) : &no_memory);
            trl_failure_clear(&no_memory);
        }
        trl_target_free(local);
        return conn;
    }
    named to = {h->name, h->port};
    return at_named(a, host, to);
}

/* What a connection of the settings asks for as it opens: every
   capability but compression, its program's name as the attribute
   `application`, the database and the role it signs in to, and the
   connect timeout. */
static trl_status options_of(const trl_settings *settings, trl_conn_options **out) {
    trl_status made = trl_conn_options_new(out);
    const char *name = settings->laid[TRL_KEY_APPLICATION_NAME];
    if (made == TRL_OK && name != NULL) {
        made = trl_conn_options_attribute(*out, TRL_APPLICATION, name);
    }
    made = made == TRL_OK ? trl_conn_options_database(*out, settings->laid[TRL_KEY_DATABASE]) : made;
    made = made == TRL_OK ? trl_conn_options_role(*out, settings->laid[TRL_KEY_ROLE]) : made;
    if (made == TRL_OK && settings->range != 0U) {
        /* [EXTENSION] The range of a cluster, which a node that does not
           write it sends on (Turborel's RULES.md D3610, D3619). */
        char range[TRL_RANGE_BYTES];
        trl_format(range, sizeof range, "%llu", (unsigned long long)settings->range);
        made = trl_conn_options_attribute(*out, TRL_RANGE, range);
    }
    return made == TRL_OK ? trl_conn_options_timeouts(*out, settings->connect_ms, 0U) : made;
}

/* Notes a host passed over, as its server answered TBS01 or TBR04 before. */
static void passed_over(attempt *a, size_t host) {
    trl_failure gone;
    trl_failure_init(&gone);
    trl_settings_unable(&gone, "passed over: its server answered TBS01 or TBR04, and serves nothing more");
    note(&a->tried, a->settings->hosts[host].name, &gone);
    trl_failure_clear(&gone);
}

/* A connection to the node each refusal of 08T03 names, the last as
   `a->tried` holds it, followed at once as far as TRL_SENDS times in a
   row, each of the host at `host`; null if none is kept. */
static trl_conn *followed(attempt *a, size_t host) {
    trl_conn *conn = NULL;
    for (unsigned int hop = 0U; conn == NULL && !a->tried.held && hop < TRL_SENDS; ++hop) {
        char name[TRL_FAILURE_MESSAGE_BYTES];
        named to = {name, 0U};
        if (!trl_sent_on(&a->tried.last, name, sizeof name, &to.port)) {
            break;
        }
        /* The refusal that sent it on is the host's no more: the node it
           names answers for it. */
        a->tried.reasons.length = a->tried.last_at;
        --a->tried.count;
        conn = at_named(a, host, to);
    }
    return conn;
}

/* Whether a refusal is of a host no later round makes again: 08T04, a
   range that keeps bounds, or 53100, a database waiting for room. */
static bool not_made_again(const trl_failure *failure) {
    const char *sqlstate = trl_failure_sqlstate(failure);
    return strcmp(sqlstate, TRL_SQLSTATE_BOUNDS_UNASKED) == 0 || strcmp(sqlstate, TRL_SQLSTATE_WAITING_ROOM) == 0;
}

/* The connection of the host at `host`, followed where its refusal sends
   it on; its refusal kept from a later round if not to be made again. */
static trl_conn *of_host(attempt *a, size_t host) {
    trl_conn *conn = at_host(a, host);
    if (conn == NULL && !a->tried.held) {
        conn = followed(a, host);
    }
    if (conn == NULL && not_made_again(&a->tried.last)) {
        a->not_again[host] = true;
    }
    return conn;
}

/* Tries each host in the settings' order, passing over those passed and
   those a round before refused not to be made again; the connection kept,
   or null. */
static trl_conn *each_host(attempt *a, size_t *order) {
    size_t count = a->settings->host_count;
    for (size_t i = 0U; i < count; ++i) {
        order[i] = i;
    }
    if (a->settings->load_balance == TRL_LOAD_BALANCE_RANDOM) {
        trl_shuffle(order, count, seed());
    }
    trl_conn *conn = NULL;
    for (size_t i = 0U; conn == NULL && !a->tried.held && i < count; ++i) {
        if (a->passed != NULL && a->passed[order[i]]) {
            passed_over(a, order[i]);
            continue;
        }
        if (a->not_again[order[i]]) {
            continue;
        }
        conn = of_host(a, order[i]);
        if (conn != NULL) {
            conn->host = order[i];
        }
    }
    return conn;
}

/* The wait after a round that took `took` milliseconds and a wait of
   `before`: the longer of twice the one before and the round's time, a
   millisecond at least, as a round may take less on this clock. */
static uint64_t next_wait(uint64_t before, uint64_t took) {
    uint64_t doubled = before * TRL_WAIT_GROWTH;
    uint64_t longer = doubled > took ? doubled : took;
    return longer > 0U ? longer : 1U;
}

/* Rounds of the hosts in the settings' order, each as each_host() makes
   one: a round that kept none, one of its hosts refusing as its database
   is opened again, or a replica's made anew awaits its group's state
   (08T02), is made again after a wait, each the longer of twice the one
   before and the time the round took, while it ends within the connect
   timeout from the first round's start, as turborel-client's
   failover/again.rs does; with no connect timeout, none is made again
   [CLIENT Several servers]. */
static trl_conn *rounds(attempt *a, size_t *order) {
    uint64_t began = trl_now_ms();
    uint64_t wait = 0U;
    uint64_t limit = a->settings->connect_ms;
    for (;;) {
        uint64_t round = trl_now_ms();
        tried_again(&a->tried);
        trl_conn *conn = each_host(a, order);
        if (conn != NULL || a->tried.held || !a->tried.reopening || limit == 0U) {
            return conn;
        }
        uint64_t took = trl_now_ms() - round;
        wait = next_wait(wait, took);
        if ((trl_now_ms() - began) + wait >= limit) {
            return NULL;
        }
        trl_sleep_ms(wait);
    }
}

trl_status trl_settings_connect(const trl_settings *settings, trl_conn **out) {
    return trl_settings_connect_passing(settings, NULL, out);
}

trl_status trl_settings_connect_passing(const trl_settings *settings, const bool *passed, trl_conn **out) {
    if (out != NULL) {
        *out = NULL;
    }
    if (settings == NULL || out == NULL || settings->laid[TRL_KEY_USER] == NULL) {
        return TRL_INVALID_ARGUMENT;
    }
    attempt a;
    memset(&a, 0, sizeof a);
    a.settings = settings;
    a.passed = passed;
    trl_buffer_init(&a.tried.reasons);
    trl_failure_init(&a.tried.last);
    size_t hosts = settings->host_count == 0U ? 1U : settings->host_count;
    size_t *order = trl_calloc(hosts, sizeof *order);
    a.not_again = trl_calloc(hosts, sizeof *a.not_again);
    trl_failure why;
    trl_failure_init(&why);
    trl_conn *conn = NULL;
    if (order == NULL || a.not_again == NULL || options_of(settings, &a.options) != TRL_OK) {
        trl_failure_no_memory(&why);
    } else if (trl_settings_tls_made(settings, &a.tls, &why)) {
        conn = rounds(&a, order);
        if (conn == NULL) {
            none_kept(&a.tried, &why);
        }
    }
    free(order);
    free(a.not_again);
    trl_conn_options_free(a.options);
    trl_tls_free(a.tls);
    trl_buffer_free(&a.tried.reasons);
    trl_failure_clear(&a.tried.last);
    if (conn != NULL) {
        trl_failure_clear(&why);
        *out = conn;
        return TRL_OK;
    }
    trl_status status = trl_failure_short_of_memory(&why) ? TRL_NO_MEMORY : TRL_FAILED;
    *out = status == TRL_FAILED ? trl_conn_failed_with(&why) : NULL;
    trl_failure_clear(&why);
    return *out == NULL && status == TRL_FAILED ? TRL_NO_MEMORY : status;
}
