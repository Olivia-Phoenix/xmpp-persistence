#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "test_support.h"
#include "xmp_internal.h"
#include "sqlite/xmp_sqlite_internal.h"

static int test_format_archive(void)
{
    xmp_error e;
    char *archive = NULL;

    xmp_error_clear(&e);
    XMP_CHECK(xmp_format_archive("r@muc", 1, &archive, &e) == XMP_OK);
    XMP_CHECK(archive != NULL && strcmp(archive, "r@muc#1") == 0);
    free(archive);
    archive = NULL;

    xmp_error_clear(&e);
    XMP_CHECK(xmp_format_archive("harfleur@chat.shakespeare.lit", 12,
                                 &archive, &e) == XMP_OK);
    XMP_CHECK(archive != NULL &&
              strcmp(archive, "harfleur@chat.shakespeare.lit#12") == 0);
    free(archive);
    archive = NULL;

    xmp_error_clear(&e);
    XMP_CHECK(xmp_format_archive("r@muc", INT64_MAX, &archive, &e) == XMP_OK);
    XMP_CHECK(archive != NULL &&
              strcmp(archive, "r@muc#9223372036854775807") == 0);
    free(archive);
    return 0;
}

static int test_grow_array(void)
{
    int *items = NULL;
    int *before;
    size_t cap = 0;
    size_t cap_before;

    XMP_CHECK(xmp_grow_array(NULL, &cap, 1, sizeof(int), 8) == false);
    XMP_CHECK(xmp_grow_array((void **)&items, NULL, 1, sizeof(int), 8) == false);
    XMP_CHECK(xmp_grow_array((void **)&items, &cap, 1, 0, 8) == false);
    XMP_CHECK(xmp_grow_array((void **)&items, &cap, 1, sizeof(int), 0) == false);
    XMP_CHECK(items == NULL && cap == 0);
    XMP_CHECK(xmp_grow_array((void **)&items, &cap, 0, sizeof(int), 8) == true);
    XMP_CHECK(items == NULL && cap == 0);

    XMP_CHECK(xmp_grow_array((void **)&items, &cap, 1, sizeof(int), 4) == true);
    XMP_CHECK(items != NULL && cap == 4);
    for (size_t i = 0; i < cap; i++) items[i] = (int)(i + 1);

    before = items;
    cap_before = cap;
    XMP_CHECK(xmp_grow_array((void **)&items, &cap, 4, sizeof(int), 4) == true);
    XMP_CHECK(items == before && cap == cap_before);

    XMP_CHECK(xmp_grow_array((void **)&items, &cap, 5, sizeof(int), 4) == true);
    XMP_CHECK(items != NULL && cap == 8);
    XMP_CHECK(items[0] == 1 && items[3] == 4);

    XMP_CHECK(xmp_grow_array((void **)&items, &cap, 33, sizeof(int), 8) == true);
    XMP_CHECK(items != NULL && cap == 64);
    XMP_CHECK(items[0] == 1 && items[3] == 4);

    before = items;
    cap_before = cap;
    XMP_CHECK(xmp_grow_array((void **)&items, &cap, SIZE_MAX, 1, 8) == false);
    XMP_CHECK(items == before && cap == cap_before);
    free(items);

    items = NULL;
    cap = 0;
    XMP_CHECK(xmp_grow_array((void **)&items, &cap, 1, SIZE_MAX, 8) == false);
    XMP_CHECK(items == NULL && cap == 0);
    return 0;
}

static int test_bind_wrappers(void)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *stmt = NULL;
    xmp_error e;
    const unsigned char blob[3] = {1, 2, 3};

    XMP_CHECK(sqlite3_open(":memory:", &db) == SQLITE_OK);
    XMP_CHECK(sqlite3_prepare_v2(db, "SELECT ?1, ?2, ?3, ?4", -1, &stmt,
                                 NULL) == SQLITE_OK);

    xmp_error_clear(&e);
    XMP_CHECK(xmp_sqlite_bind_text(stmt, 1, "abc", &e) == XMP_OK);
    XMP_CHECK(xmp_sqlite_bind_int64(stmt, 2, -7, &e) == XMP_OK);
    XMP_CHECK(xmp_sqlite_bind_null(stmt, 3, &e) == XMP_OK);
    XMP_CHECK(xmp_sqlite_bind_blob(stmt, 4, blob, sizeof blob, &e) == XMP_OK);
    XMP_CHECK(sqlite3_step(stmt) == SQLITE_ROW);
    XMP_CHECK(sqlite3_column_type(stmt, 0) == SQLITE_TEXT &&
              strcmp((const char *)sqlite3_column_text(stmt, 0), "abc") == 0);
    XMP_CHECK(sqlite3_column_int64(stmt, 1) == -7);
    XMP_CHECK(sqlite3_column_type(stmt, 2) == SQLITE_NULL);
    XMP_CHECK(sqlite3_column_bytes(stmt, 3) == 3 &&
              memcmp(sqlite3_column_blob(stmt, 3), blob, 3) == 0);

    /* Failure resets and clears bindings: after an out-of-range bind fails
     * with XMP_UNAVAILABLE, the next step sees all-NULL parameters. */
    xmp_stmt_reset(stmt);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_sqlite_bind_text(stmt, 1, "abc", &e) == XMP_OK);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_sqlite_bind_text(stmt, 9, "x", &e) == XMP_UNAVAILABLE);
    XMP_CHECK(e.code == XMP_UNAVAILABLE);
    XMP_CHECK(sqlite3_step(stmt) == SQLITE_ROW);
    XMP_CHECK(sqlite3_column_type(stmt, 0) == SQLITE_NULL);
    XMP_CHECK(sqlite3_column_type(stmt, 3) == SQLITE_NULL);

    /* NULL text binds SQL NULL. */
    xmp_stmt_reset(stmt);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_sqlite_bind_text(stmt, 1, NULL, &e) == XMP_OK);
    XMP_CHECK(sqlite3_step(stmt) == SQLITE_ROW);
    XMP_CHECK(sqlite3_column_type(stmt, 0) == SQLITE_NULL);

    /* NULL statement maps to XMP_INVALID_ARGUMENT. */
    xmp_error_clear(&e);
    XMP_CHECK(xmp_sqlite_bind_text(NULL, 1, "x", &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);

    (void)sqlite3_finalize(stmt);
    XMP_CHECK(sqlite3_close(db) == SQLITE_OK);
    return 0;
}

int main(void)
{
    if (test_format_archive() != 0) return 1;
    if (test_grow_array() != 0) return 1;
    if (test_bind_wrappers() != 0) return 1;
    return 0;
}
