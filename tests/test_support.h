#ifndef XMP_TEST_SUPPORT_H
#define XMP_TEST_SUPPORT_H

#include <stddef.h>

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

#include <stdio.h>
#include <stdlib.h>

#define XMP_TEST_PATH_MAX 1024

typedef struct {
    char path[XMP_TEST_PATH_MAX];
} xmp_test_db;

/* Fill db with a fresh path under XMP_TEST_TMP_DIR. Returns 0 on success. */
int xmp_test_db_path(xmp_test_db *db, const char *label);

/* Remove the database file and its -wal, -shm, and .lock companions. */
void xmp_test_db_cleanup(xmp_test_db *db);

/* Run a shell command, returning a normalized exit status. */
int xmp_test_system(const char *command);

#endif
