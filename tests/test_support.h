#ifndef XMP_TEST_SUPPORT_H
#define XMP_TEST_SUPPORT_H

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include "xmpp_persistence.h"

/* Check macros for assert-style tests without a framework.
 * XMP_CHECK returns 1 from the enclosing int-returning test function.
 * XMP_REQUIRE aborts the process when continuing would be unsafe. */
#define XMP_CHECK(cond)                                                        \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: XMP_CHECK failed: %s\n", __FILE__,         \
                    __LINE__, #cond);                                          \
            return 1;                                                          \
        }                                                                      \
    } while (0)

#define XMP_REQUIRE(cond)                                                      \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: XMP_REQUIRE failed: %s\n", __FILE__,       \
                    __LINE__, #cond);                                          \
            exit(1);                                                           \
        }                                                                      \
    } while (0)

#define XMP_TEST_PATH_MAX 1024

typedef struct {
    char path[XMP_TEST_PATH_MAX];
} xmp_test_db;

typedef struct {
    const char *name;
    xmp_status (*open)(const char *path, xmp_persistence **out,
                       xmp_error *err);
} xmp_test_backend;

/* Fill db with a fresh path under XMP_TEST_TMP_DIR. Returns 0 on success. */
int xmp_test_db_path(xmp_test_db *db, const char *label);

/* Remove the database file and its -wal, -shm, and .lock companions. */
void xmp_test_db_cleanup(xmp_test_db *db);

/* Run a shell command, returning a normalized exit status. */
int xmp_test_system(const char *command);

/* Open a fresh temp database through backend b. Returns XMP_OK on success. */
int xmp_test_open(const xmp_test_backend *b, const char *label,
                  xmp_test_db *db, xmp_persistence **out);
/* Close p and remove the temp database named by db. Returns XMP_OK. */
int xmp_test_close(xmp_persistence *p, const xmp_test_db *db);

/* Deterministic canonical uid: 00000000-0000-4000-8000-%012u */
void xmp_test_uid(char out[XMP_UID_BUF], unsigned n);
xmp_new_message xmp_test_msg(const char *with_jid, int64_t ts,
                             const char *stanza, const char *body);
xmp_txn *xmp_test_write(xmp_persistence *p); /* aborts on begin failure */
xmp_txn *xmp_test_read(xmp_persistence *p);
void xmp_test_commit(xmp_txn *tx); /* aborts on failure */
void xmp_test_rollback(xmp_txn *tx);

typedef void (*xmp_test_thread_fn)(void *arg);

/* Start a and b at a shared barrier and join both. Returns 0 only if both
 * threads were created and joined. */
int xmp_test_run_two_threads(xmp_test_thread_fn a, void *a_arg,
                             xmp_test_thread_fn b, void *b_arg);

/* Start count threads all running fn(arg[i]) at a shared barrier and join
 * all. Returns 0 only if every thread was created and joined. */
int xmp_test_run_threads(size_t count, xmp_test_thread_fn fn,
                         void *const *args);

#endif
