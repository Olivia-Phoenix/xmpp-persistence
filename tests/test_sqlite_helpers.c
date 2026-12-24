#include <stdio.h>
#include <string.h>

#include "test_support.h"
#include "xmpp_persistence.h"
#include "xmpp_persistence_sqlite.h"

#ifndef XMP_TEST_HELPER_DIR
#define XMP_TEST_HELPER_DIR "."
#endif

#ifdef _WIN32
#define XMP_EXE_SUFFIX ".exe"
#else
#define XMP_EXE_SUFFIX ""
#endif

static int helper_cmd(char *out, size_t out_size, const char *name,
                      const char *arg)
{
    int n = snprintf(out, out_size, "\"%s/%s%s\" \"%s\"", XMP_TEST_HELPER_DIR,
                     name, XMP_EXE_SUFFIX, arg);
    return n < 0 || (size_t)n >= out_size;
}

static int helper_cmd2(char *out, size_t out_size, const char *name,
                       const char *mode, const char *arg)
{
    int n = snprintf(out, out_size, "\"%s/%s%s\" \"%s\" \"%s\"",
                     XMP_TEST_HELPER_DIR, name, XMP_EXE_SUFFIX, mode, arg);
    return n < 0 || (size_t)n >= out_size;
}

static int test_crash_recovery_preserves_committed_only(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char cmd[2 * XMP_TEST_PATH_MAX + 128];

    XMP_CHECK(xmp_test_db_path(&db, "crash") == 0);
    XMP_CHECK(helper_cmd(cmd, sizeof(cmd), "xmp_crash_writer", db.path) == 0);
    XMP_CHECK(xmp_test_system(cmd) == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);

    xmp_txn *tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = false;
    bool ex = true;
    xmp_archive_page page;
    char u1[XMP_UID_BUF];
    char u2[XMP_UID_BUF];
    char u3[XMP_UID_BUF];
    xmp_test_uid(u1, 1);
    xmp_test_uid(u2, 2);
    xmp_test_uid(u3, 3);

    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK && has);
    XMP_CHECK(strcmp(bd.first_uid, u1) == 0 &&
              strcmp(bd.last_uid, u1) == 0 && bd.first_ts == 1000 &&
              bd.last_ts == 1000);
    XMP_CHECK(xmp_exists(tx, "alice@x", u2, &ex, &e) == XMP_OK && !ex);
    xmp_archive_query q;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&page, 0, sizeof(page));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &page, &e) == XMP_OK);
    XMP_CHECK(page.count == 1 && page.complete &&
              page.items[0].stanza.data != NULL);
    xmp_archive_page_free(&page);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    xmp_new_message m = xmp_test_msg("bob@x", 3000,
                                     "<message>after crash</message>",
                                     "after crash");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", u3, &m, &r, &e) == XMP_OK);
    xmp_test_commit(tx);

    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_process_lock_rejects_second_process(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char cmd[2 * XMP_TEST_PATH_MAX + 128];

    XMP_CHECK(xmp_test_db_path(&db, "proc-lock") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    XMP_CHECK(helper_cmd2(cmd, sizeof(cmd), "xmp_lock_probe", "locked",
                          db.path) == 0);
    XMP_CHECK(xmp_test_system(cmd) == 0);
    xmp_close(p);
    XMP_CHECK(helper_cmd2(cmd, sizeof(cmd), "xmp_lock_probe", "free",
                          db.path) == 0);
    XMP_CHECK(xmp_test_system(cmd) == 0);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_rejects_corrupt_database(void)
{
    xmp_test_db db;
    xmp_persistence *p = (xmp_persistence *)1;
    xmp_error e;

    XMP_CHECK(xmp_test_db_path(&db, "corrupt") == 0);
    FILE *f = fopen(db.path, "wb");
    XMP_CHECK(f != NULL);
    XMP_CHECK(fwrite("not a sqlite database", 1, 21, f) == 21);
    XMP_CHECK(fclose(f) == 0);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_UNAVAILABLE);
    XMP_CHECK(p == NULL);
    /* The failed open must release the process lock so a valid database can
     * be opened at the same path afterwards. */
    XMP_CHECK(remove(db.path) == 0);
    p = NULL;
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_reopen_preserves_rows_and_version(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u1[XMP_UID_BUF];
    char u2[XMP_UID_BUF];
    xmp_test_uid(u1, 1);
    xmp_test_uid(u2, 2);

    XMP_CHECK(xmp_test_db_path(&db, "reopen") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    xmp_txn *tx = xmp_test_write(p);
    xmp_new_message m = xmp_test_msg("bob@x", 1000, "<message>one</message>",
                                     "one");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    xmp_test_commit(tx);
    xmp_close(p);
    p = NULL;

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK && has);
    XMP_CHECK(strcmp(bd.first_uid, u1) == 0 &&
              strcmp(bd.last_uid, u1) == 0 && bd.first_ts == 1000 &&
              bd.last_ts == 1000);
    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && ex);
    XMP_CHECK(xmp_exists(tx, "alice@x", u2, &ex, &e) == XMP_OK && !ex);
    xmp_test_commit(tx);
    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

int main(void)
{
    int failures = 0;
    failures += test_crash_recovery_preserves_committed_only() != 0;
    failures += test_process_lock_rejects_second_process() != 0;
    failures += test_open_rejects_corrupt_database() != 0;
    failures += test_reopen_preserves_rows_and_version() != 0;

    if (failures != 0) {
        fprintf(stderr, "%d sqlite helper test(s) failed\n", failures);
        return 1;
    }
    puts("xmpp sqlite helper tests ok");
    return 0;
}
