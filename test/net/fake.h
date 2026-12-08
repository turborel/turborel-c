/**
 * @file fake.h
 * @brief A server of a test's own over a real socket, on a thread of its
 * own: it answers a login with Ready, or never answers, or closes at
 * once, or answers late, or refuses, and takes a Cancel. It ends each
 * connection as Turborel's server does: its last reply, its side shut
 * down, what the client still sends read for up to 64 KiB or one second,
 * then the close [PROTOCOL The end of a connection].
 */
#ifndef TRL_TEST_NET_FAKE_H
#define TRL_TEST_NET_FAKE_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief The longest path of a fake's Unix socket. */
#define FAKE_PATH_BYTES 104U

/** @brief How long a FAKE_HOLDING_THEN_CLOSE holds a connection before it closes, in milliseconds. */
#define FAKE_HOLD_MS 1500U

/** @brief How late a slow fake answers, in milliseconds. */
#define FAKE_SLOW_MS 300U

/** @brief What a fake does with each connection it takes. */
typedef enum fake_mode {
    /** @brief Reads Hello, sends Ready, reads to the end; a Cancel it reads and closes. */
    FAKE_READY = 0,
    /** @brief As FAKE_READY, but a Cancel is held open, unanswered. */
    FAKE_READY_HOLDING,
    /** @brief Sends nothing, and reads to the end. */
    FAKE_SILENT,
    /** @brief Closes at once. */
    FAKE_CLOSE,
    /** @brief As FAKE_READY, but each Pong, and the close after Terminate, FAKE_SLOW_MS late. */
    FAKE_READY_SLOW,
    /** @brief Reads Hello, refuses it as the database is opened again (SQLSTATE 08004), and closes. */
    FAKE_REFUSING,
    /** @brief Reads Hello, refuses it as the database is held REFUSED (SQLSTATE 08T01), and closes. */
    FAKE_HELD,
    /** @brief Refuses a client in the clear before reading anything, as a server of TLS alone (08004), and closes. */
    FAKE_TLS_ALONE,
    /** @brief As FAKE_READY, but its first Query is answered by an Error that fails the connection (08006), and it
       closes. */
    FAKE_FAILING,
    /** @brief Refuses each login but its last connection's as its database is opened again (08T02), then as FAKE_READY.
     */
    FAKE_REOPENING,
    /** @brief As FAKE_READY, but its first Query is answered by TBS01, its store's directory taken, and it closes. */
    FAKE_FENCED,
    /** @brief As FAKE_READY, but its first Query is answered by TBR04, a member removed from its group, and it closes.
     */
    FAKE_REMOVED,
    /** @brief As FAKE_READY, but its first Query is answered by 25000, SQLCODE -917, as a backup refuses a write, and
       it reads on. */
    FAKE_BACKUP,
    /** @brief Reads Hello, refuses it as its database waits for room under STORAGE.MAX_BYTES (SQLSTATE 53100), and
       closes. */
    FAKE_FULL,
    /** @brief Reads Hello, refuses it as a node of a cluster not writing the range (08T03), its detail the fake's
       `detail`, and closes. */
    FAKE_SENDING,
    /** @brief Reads Hello, refuses it as a node of several ranges and no default range, the connection naming none
       (08T05), and closes. */
    FAKE_UNNAMED,
    /** @brief Takes the connection, answers nothing for FAKE_HOLD_MS, then closes, as a server shutting down does. */
    FAKE_HOLDING_THEN_CLOSE,
    /** @brief Takes the connection and resets it at once. */
    FAKE_RESET,
} fake_mode;

/** @brief A fake server. */
typedef struct fake {
    /** @brief What it does. */
    fake_mode mode;
    /** @brief Its listening socket. */
    int listener;
    /** @brief Its TCP port, or 0 of a Unix socket. */
    uint16_t port;
    /** @brief Its Unix socket's path, if it listens at one. */
    char path[FAKE_PATH_BYTES];
    /** @brief How many connections it takes before it ends. */
    int connections;
    /** @brief The kinds of the first message of each, in order. */
    uint8_t first[8];
    /** @brief The first Hello's body, as much as it holds. */
    uint8_t hello[1024];
    /** @brief Its bytes kept. */
    size_t hello_length;
    /** @brief The TLS library's server context, of a fake over TLS; else null. */
    void *tls;
    /** @brief A pipe whose writing tells the fake to stop waiting. */
    int stop[2];
    /** @brief Its thread. */
    pthread_t thread;
    /** @brief Whether a FAKE_BACKUP refused its first Query yet. */
    bool refused;
    /** @brief A FAKE_SENDING's detail, the address it sends the client on to; "" for none. */
    char detail[64];
} fake;

/** @brief Starts a fake on TCP at an ephemeral port of 127.0.0.1, or at `path` if not null. */
bool fake_start(fake *f, fake_mode mode, int connections, const char *path);

/**
 * @brief Starts a fake over TLS on TCP, presenting `dir`/server.pem and
 * server.key, of TLS 1.2 at most if `tls12`; built with the TLS library alone.
 */
bool fake_start_tls(fake *f, fake_mode mode, int connections, const char *dir, bool tls12);

/**
 * @brief Starts a FAKE_SENDING fake on TCP, its refusal's detail `detail`,
 * or its own address if `detail` is null.
 */
bool fake_start_sending(fake *f, int connections, const char *detail);

/** @brief Waits for the fake's thread to end, and closes it. */
void fake_stop(fake *f);

/** @brief A TCP port nothing listens at. */
uint16_t fake_closed_port(void);

#endif
