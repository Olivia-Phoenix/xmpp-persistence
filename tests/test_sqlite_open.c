#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xmpp_sqlite.h"
#include "test_support.h"
#include "xmpp_persistence.h"
#include "xmpp_persistence_sqlite.h"
#include "xmp_internal.h"
#include "sqlite/xmp_sqlite_internal.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

static int raw_exec(sqlite3 *db, const char *sql)
{
    return sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK ? 0 : 1;
}

static int raw_make_db_with_user_version(const char *path, int version)
{
    sqlite3 *db = NULL;
    char sql[64];
    int rc = sqlite3_open_v2(path, &db,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                             NULL);
    if (rc != SQLITE_OK) {
        if (db) {
            sqlite3_close(db);
        }
        return 1;
    }
    snprintf(sql, sizeof(sql), "PRAGMA user_version = %d;", version);
    int failed = raw_exec(db, sql);
    sqlite3_close(db);
    return failed;
}

static int raw_pragma_int(sqlite3 *db, const char *sql, int *value)
{
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return 1;
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return 1;
    }
    *value = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return 0;
}

static int raw_pragma_text(sqlite3 *db, const char *sql, char *out,
                           size_t out_size)
{
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return 1;
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return 1;
    }
    const unsigned char *text = sqlite3_column_text(stmt, 0);
    if (!text) {
        sqlite3_finalize(stmt);
        return 1;
    }
    int n = snprintf(out, out_size, "%s", (const char *)text);
    sqlite3_finalize(stmt);
    if (n < 0 || (size_t)n >= out_size) {
        return 1;
    }
    return 0;
}

static int raw_count_objects(sqlite3 *db, const char *type)
{
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT COUNT(*) FROM sqlite_master WHERE type = ?1;";
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return -1;
    }
    sqlite3_bind_text(stmt, 1, type, -1, SQLITE_STATIC);
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return -1;
    }
    int count = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return count;
}

static int raw_has_column(sqlite3 *db, const char *table, const char *column)
{
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT COUNT(*) FROM pragma_table_info(?1) WHERE name = ?2;";
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return 0;
    }
    sqlite3_bind_text(stmt, 1, table, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, column, -1, SQLITE_STATIC);
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return 0;
    }
    int count = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return count > 0;
}

static int raw_column_default_is(sqlite3 *db, const char *table,
                                 const char *column, const char *expected)
{
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT dflt_value FROM pragma_table_info(?1) WHERE name = ?2;";
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return 0;
    }
    sqlite3_bind_text(stmt, 1, table, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, column, -1, SQLITE_STATIC);
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return 0;
    }
    const unsigned char *text = sqlite3_column_text(stmt, 0);
    int ok = text != NULL && strcmp((const char *)text, expected) == 0;
    sqlite3_finalize(stmt);
    return ok;
}

static int raw_has_named_object(sqlite3 *db, const char *type,
                                const char *name)
{
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT COUNT(*) FROM sqlite_master WHERE type = ?1 AND name = ?2;";
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return 0;
    }
    sqlite3_bind_text(stmt, 1, type, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, name, -1, SQLITE_STATIC);
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return 0;
    }
    int count = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return count > 0;
}

static int raw_check_tables(sqlite3 *db)
{
    static const char *const expected[] = {
        "mam_pref_jids",    "mam_prefs",         "messages",
        "room_affiliations", "room_config",      "room_generations",
        "room_roles",       "rooms",             "roster_groups",
        "roster_items",     "roster_pending_in",
    };
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT name FROM sqlite_master "
        "WHERE type = 'table' AND name NOT LIKE 'sqlite_%' ORDER BY name;";
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return 1;
    }
    size_t index = 0;
    int failed = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const unsigned char *name = sqlite3_column_text(stmt, 0);
        if (!name || index >= sizeof(expected) / sizeof(expected[0]) ||
            strcmp((const char *)name, expected[index]) != 0) {
            failed = 1;
            break;
        }
        index++;
    }
    if (rc != SQLITE_DONE) {
        failed = 1;
    }
    sqlite3_finalize(stmt);
    if (index != sizeof(expected) / sizeof(expected[0])) {
        failed = 1;
    }
    return failed;
}

static int raw_open_and_check_schema(const char *path)
{
    sqlite3 *db = NULL;
    int failed = 0;
    int value = 0;
    char mode[32];

    int rc = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL);
    if (rc != SQLITE_OK) {
        if (db) {
            sqlite3_close(db);
        }
        return 1;
    }

    if (raw_pragma_int(db, "PRAGMA user_version;", &value) != 0 || value != 5) {
        failed = 1;
    }
    if (!failed && !raw_has_column(db, "messages", "offline")) {
        failed = 1;
    }
    if (!failed && !raw_has_column(db, "messages", "hidden")) {
        failed = 1;
    }
    if (!failed &&
        !raw_column_default_is(db, "messages", "hidden", "0")) {
        failed = 1;
    }
    if (!failed &&
        (raw_pragma_text(db, "PRAGMA journal_mode;", mode, sizeof(mode)) != 0 ||
         strcmp(mode, "wal") != 0)) {
        failed = 1;
    }
    if (!failed && raw_check_tables(db) != 0) {
        failed = 1;
    }
    if (!failed && raw_count_objects(db, "trigger") != 1) {
        failed = 1;
    }
    if (!failed &&
        !raw_has_named_object(db, "trigger", "trg_messages_ts_monotonic")) {
        failed = 1;
    }
    if (!failed &&
        !raw_has_named_object(db, "index", "ix_messages_offline")) {
        failed = 1;
    }
    sqlite3_close(db);
    return failed;
}

static int utf8_path_exists(const char *path)
{
#ifdef _WIN32
    wchar_t wide[XMP_TEST_PATH_MAX + 32];
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1,
                                wide,
                                (int)(sizeof(wide) / sizeof(wide[0])));
    if (n <= 0) {
        return 0;
    }
    return GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES;
#else
    return access(path, F_OK) == 0;
#endif
}

static void utf8_path_remove(const char *path)
{
#ifdef _WIN32
    wchar_t wide[XMP_TEST_PATH_MAX + 32];
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1,
                                wide,
                                (int)(sizeof(wide) / sizeof(wide[0])));
    if (n > 0) {
        (void)DeleteFileW(wide);
    }
#else
    (void)remove(path);
#endif
}

static int test_open_creates_schema_v1(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    XMP_CHECK(xmp_test_db_path(&db, "open-schema") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
    XMP_CHECK(impl->stmt_page_asc != NULL && impl->stmt_page_desc != NULL);
    xmp_close(p);
    XMP_CHECK(raw_open_and_check_schema(db.path) == 0);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_sync_modes(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    int value = -1;

    XMP_CHECK(xmp_test_db_path(&db, "open-sync") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
    XMP_CHECK(raw_pragma_int(impl->write_db, "PRAGMA synchronous;", &value) ==
              0);
    XMP_CHECK(value == 2);
    xmp_close(p);
    p = NULL;

    XMP_CHECK(xmp_sqlite_open_with_sync(db.path, XMP_SQLITE_SYNC_NORMAL, &p,
                                        &e) == XMP_OK &&
              p != NULL);
    impl = (xmp_sqlite_impl *)p->impl;
    value = -1;
    XMP_CHECK(raw_pragma_int(impl->write_db, "PRAGMA synchronous;", &value) ==
              0);
    XMP_CHECK(value == 1);
    xmp_close(p);
    p = (xmp_persistence *)1;
    XMP_CHECK(xmp_sqlite_open_with_sync(db.path, (xmp_sqlite_sync_mode)2, &p,
                                        &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(p == NULL);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_refuses_newer_schema(void)
{
    xmp_test_db db;
    xmp_persistence *p = (xmp_persistence *)1;
    xmp_error e;
    XMP_CHECK(xmp_test_db_path(&db, "open-newer") == 0);
    XMP_CHECK(raw_make_db_with_user_version(db.path, 6) == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_UNAVAILABLE);
    XMP_CHECK(p == NULL);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_rejects_second_handle(void)
{
    xmp_test_db db;
    xmp_persistence *p1 = NULL, *p2 = NULL, *p3 = NULL;
    xmp_error e;
    XMP_CHECK(xmp_test_db_path(&db, "open-lock") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p1, &e) == XMP_OK);
    XMP_CHECK(xmp_sqlite_open(db.path, &p2, &e) == XMP_UNAVAILABLE &&
              p2 == NULL);
    xmp_close(p1);
    XMP_CHECK(xmp_sqlite_open(db.path, &p3, &e) == XMP_OK);
    xmp_close(p3);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_transaction_lifecycle(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_txn *tx = NULL;
    xmp_error e;

    XMP_CHECK(xmp_test_db_path(&db, "txn") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);

    XMP_CHECK(xmp_write_begin(p, &tx, &e) == XMP_OK && tx != NULL);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);
    tx = NULL;

    XMP_CHECK(xmp_read_begin(p, &tx, &e) == XMP_OK && tx != NULL);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);
    tx = NULL;

    XMP_CHECK(xmp_write_begin(p, &tx, &e) == XMP_OK && tx != NULL);
    xmp_rollback(tx);
    tx = NULL;

    XMP_CHECK(xmp_write_begin(NULL, &tx, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(tx == NULL);
    XMP_CHECK(xmp_read_begin(NULL, &tx, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(tx == NULL);

    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_invalid_path(void)
{
    xmp_test_db db;
    xmp_persistence *p;
    xmp_error e;
    char missing[XMP_TEST_PATH_MAX + 64];

    p = (xmp_persistence *)1;
    XMP_CHECK(xmp_sqlite_open(NULL, &p, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(p == NULL && e.code == XMP_INVALID_ARGUMENT);

    p = (xmp_persistence *)1;
    XMP_CHECK(xmp_sqlite_open("", &p, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(p == NULL && e.code == XMP_INVALID_ARGUMENT);

    p = (xmp_persistence *)1;
    XMP_CHECK(xmp_sqlite_open(":memory:", &p, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(p == NULL && e.code == XMP_INVALID_ARGUMENT);

    p = (xmp_persistence *)1;
    XMP_CHECK(xmp_sqlite_open("some.db", NULL, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);

    XMP_CHECK(xmp_test_db_path(&db, "open-missing-dir") == 0);
    snprintf(missing, sizeof(missing), "%s/no/such/parent/db.sqlite3",
             db.path);
    p = (xmp_persistence *)1;
    XMP_CHECK(xmp_sqlite_open(missing, &p, &e) == XMP_UNAVAILABLE);
    XMP_CHECK(p == NULL);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_unicode_path(void)
{
    static const char label[] = "unicode-\xC3\xA9" "-lock";
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_txn *tx = NULL;
    char lock_path[XMP_TEST_PATH_MAX + 16];
    char path[XMP_TEST_PATH_MAX + 16];
    char u1[XMP_UID_BUF];

    xmp_test_uid(u1, 900);
    XMP_CHECK(xmp_test_db_path(&db, label) == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);

    int n = snprintf(lock_path, sizeof(lock_path), "%s.lock", db.path);
    XMP_CHECK(n > 0 && (size_t)n < sizeof(lock_path));
    XMP_CHECK(utf8_path_exists(lock_path));

    XMP_CHECK(xmp_write_begin(p, &tx, &e) == XMP_OK && tx != NULL);
    xmp_new_message m =
        xmp_test_msg("bob@x", 1234, "<message>u</message>", "u");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored && r.ts == 1234);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);
    tx = NULL;
    xmp_close(p);
    p = NULL;

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    tx = xmp_test_read(p);
    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && ex);
    xmp_test_commit(tx);
    xmp_close(p);
    p = NULL;

    static const char *const suffixes[] = {"", "-wal", "-shm", ".lock"};
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
        n = snprintf(path, sizeof(path), "%s%s", db.path, suffixes[i]);
        if (n > 0 && (size_t)n < sizeof(path)) {
            utf8_path_remove(path);
        }
    }
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_close_with_open_read_txn(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_persistence *probe = NULL;
    xmp_error e;
    xmp_txn *tx = NULL;
    char uid[XMP_UID_BUF];
    xmp_test_uid(uid, 910);

    XMP_CHECK(xmp_test_db_path(&db, "close-read-tx") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    tx = xmp_test_write(p);
    xmp_new_message m = xmp_test_msg("bob@x", 123, "<message>x</message>", "x");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", uid, &m, &r, &e) == XMP_OK);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_close(p);
    p = NULL;

    /* The open read transaction keeps impl and the process lock alive. */
    XMP_CHECK(xmp_sqlite_open(db.path, &probe, &e) == XMP_UNAVAILABLE && probe == NULL);

    bool exists = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &e) == XMP_OK && exists);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_close_with_open_write_txn(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_persistence *probe = NULL;
    xmp_error e;
    xmp_txn *tx = NULL;
    char uid[XMP_UID_BUF];
    xmp_test_uid(uid, 911);

    XMP_CHECK(xmp_test_db_path(&db, "close-write-tx") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    tx = xmp_test_write(p);
    xmp_new_message m = xmp_test_msg("bob@x", 123, "<message>x</message>", "x");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", uid, &m, &r, &e) == XMP_OK);

    xmp_close(p);
    p = NULL;

    XMP_CHECK(xmp_sqlite_open(db.path, &probe, &e) == XMP_UNAVAILABLE && probe == NULL);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    tx = xmp_test_read(p);
    bool exists = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &e) == XMP_OK && exists);
    xmp_test_commit(tx);
    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_commit_failure_consumes_tx_and_unlocks(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_txn *tx = NULL;
    char uid[XMP_UID_BUF];

    XMP_CHECK(xmp_test_db_path(&db, "commit-fail") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    XMP_CHECK(xmp_write_begin(p, &tx, &e) == XMP_OK);

    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
    XMP_REQUIRE(sqlite3_exec(
                    impl->write_db,
                    "PRAGMA defer_foreign_keys=ON;"
                    "INSERT INTO room_config (room, var, value) "
                    "VALUES ('missing@muc', 'k', 'v');",
                    NULL, NULL, NULL) == SQLITE_OK);

    XMP_CHECK(xmp_commit(tx, &e) == XMP_UNAVAILABLE);
    /* xmp_commit consumed tx on failure; never call xmp_rollback(tx). */
    tx = NULL;

    /* The mutex was released and the same handle is usable again. */
    XMP_CHECK(xmp_write_begin(p, &tx, &e) == XMP_OK);
    xmp_test_uid(uid, 912);
    xmp_new_message m = xmp_test_msg("bob@x", 456, "<message>ok</message>", "ok");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", uid, &m, &r, &e) == XMP_OK && r.stored);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);

    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

#ifndef _WIN32
static int test_open_rejects_symlink_alias(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_persistence *p2 = NULL;
    xmp_error e;
    char target[XMP_TEST_PATH_MAX];
    char alias_path[XMP_TEST_PATH_MAX + 64];

    XMP_CHECK(xmp_test_db_path(&db, "open-symlink") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    XMP_REQUIRE(realpath(db.path, target) != NULL);
    int n = snprintf(alias_path, sizeof(alias_path), "%s.alias.sqlite3",
                     db.path);
    XMP_CHECK(n > 0 && (size_t)n < sizeof(alias_path));
    (void)remove(alias_path);
    XMP_CHECK(symlink(target, alias_path) == 0);

    XMP_CHECK(xmp_sqlite_open(alias_path, &p2, &e) == XMP_UNAVAILABLE &&
              p2 == NULL);

    xmp_close(p);
    XMP_CHECK(xmp_sqlite_open(alias_path, &p2, &e) == XMP_UNAVAILABLE &&
              p2 == NULL);
    XMP_CHECK(xmp_sqlite_open(db.path, &p2, &e) == XMP_OK);
    xmp_close(p2);
    (void)remove(alias_path);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_rejects_dangling_symlink_alias(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char alias_path[XMP_TEST_PATH_MAX + 64];
    char alias_lock[XMP_TEST_PATH_MAX + 80];

    XMP_CHECK(xmp_test_db_path(&db, "open-dangling-symlink") == 0);
    const char *base = strrchr(db.path, '/');
    base = base ? base + 1 : db.path;
    int n = snprintf(alias_path, sizeof(alias_path), "%s.alias.sqlite3",
                     db.path);
    XMP_CHECK(n > 0 && (size_t)n < sizeof(alias_path));
    n = snprintf(alias_lock, sizeof(alias_lock), "%s.lock", alias_path);
    XMP_CHECK(n > 0 && (size_t)n < sizeof(alias_lock));
    (void)remove(alias_path);
    (void)remove(alias_lock);
    XMP_CHECK(symlink(base, alias_path) == 0);

    XMP_CHECK(xmp_sqlite_open(alias_path, &p, &e) == XMP_UNAVAILABLE &&
              p == NULL);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_close(p);
    (void)remove(alias_path);
    (void)remove(alias_lock);
    xmp_test_db_cleanup(&db);
    return 0;
}
#endif

static int test_read_connection_pool_reuses_connection(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char uid1[XMP_UID_BUF], uid2[XMP_UID_BUF];
    xmp_test_uid(uid1, 920);
    xmp_test_uid(uid2, 921);

    XMP_CHECK(xmp_test_db_path(&db, "read-pool-reuse") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
    size_t idle = 1;
    uint64_t opened = 1;
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(idle == 0 && opened == 0);

    xmp_txn *tx = xmp_test_write(p);
    xmp_new_message m1 = xmp_test_msg("bob@x", 100, "<message>1</message>", "1");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", uid1, &m1, &r, &e) == XMP_OK);
    xmp_test_commit(tx);

    xmp_txn *rtx = xmp_test_read(p);
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(opened == 1 && idle == 0);
    bool exists = false;
    XMP_CHECK(xmp_exists(rtx, "alice@x", uid1, &exists, &e) == XMP_OK &&
              exists);
    xmp_test_commit(rtx);
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(opened == 1 && idle == 1);

    rtx = xmp_test_read(p);
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(opened == 1 && idle == 0);
    exists = false;
    XMP_CHECK(xmp_exists(rtx, "alice@x", uid1, &exists, &e) == XMP_OK &&
              exists);
    xmp_test_rollback(rtx);
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(idle == 1);

    tx = xmp_test_write(p);
    xmp_new_message m2 = xmp_test_msg("bob@x", 200, "<message>2</message>", "2");
    XMP_CHECK(xmp_append(tx, "alice@x", uid2, &m2, &r, &e) == XMP_OK);
    xmp_test_commit(tx);

    rtx = xmp_test_read(p);
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(opened == 1 && idle == 0);
    exists = false;
    XMP_CHECK(xmp_exists(rtx, "alice@x", uid2, &exists, &e) == XMP_OK &&
              exists);
    xmp_test_commit(rtx);
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(idle == 1);

    xmp_close(p);
    p = NULL;
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_read_connection_pool_caps_idle_connections(void)
{
    enum { POOL_TXNS = XS_READ_POOL_MAX + 1 };
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_txn *txns[POOL_TXNS];
    size_t idle = 0;
    uint64_t opened = 0;

    XMP_CHECK(xmp_test_db_path(&db, "read-pool-cap") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;

    for (size_t i = 0; i < POOL_TXNS; i++) {
        txns[i] = xmp_test_read(p);
    }
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(opened == (uint64_t)POOL_TXNS && idle == 0);
    for (size_t i = 0; i < POOL_TXNS; i++) {
        xmp_test_commit(txns[i]);
    }
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(idle == XS_READ_POOL_MAX);

    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int raw_exec_migration_file(sqlite3 *db, const char *name)
{
    char path[XMP_TEST_PATH_MAX + 256];
    int n = snprintf(path, sizeof(path), "%s/%s",
                     XMP_TEST_MIGRATIONS_DIR, name);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return 1;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 1;
    }
    long size = ftell(f);
    if (size < 0) {
        fclose(f);
        return 1;
    }
    rewind(f);
    char *sql = malloc((size_t)size + 1);
    if (!sql) {
        fclose(f);
        return 1;
    }
    size_t got = fread(sql, 1, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) {
        free(sql);
        return 1;
    }
    sql[size] = '\0';
    int rc = sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK ? 0 : 1;
    free(sql);
    return rc;
}

static int test_upgrade_v1_generation_ledger(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_orphan_list list;
    xmp_room room;
    xmp_archive_bounds bounds;
    bool created = false;
    bool has_bounds = true;
    bool prefs_found = false;
    int64_t deleted = -1;
    char *prefs_always[] = {"a@x"};
    xmp_mam_prefs prefs_in;
    xmp_mam_prefs prefs_out;

    XMP_CHECK(xmp_test_db_path(&db, "upgrade-v1-ledger") == 0);
    sqlite3 *raw = NULL;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw,
                              SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                              NULL) == SQLITE_OK);
    XMP_CHECK(raw_exec_migration_file(raw, "0001_init.sql") == 0);
    XMP_CHECK(raw_exec(raw,
                       "PRAGMA user_version=1;"
                       "INSERT INTO room_generations (jid, generation) "
                       "VALUES ('r@muc', 3);"
                       "INSERT INTO messages (uid, archive, ts, with_jid, kind, "
                       "body, stanza) VALUES ("
                       "'00000000-0000-4000-8000-000000000001',"
                       "'r@muc#2',100,'sender@x','groupchat','hi',X'01');") == 0);
    sqlite3_close(raw);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    memset(&list, 0, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL);
    XMP_CHECK(list.items[0].generation == 2 &&
              strcmp(list.items[0].archive, "r@muc#2") == 0 &&
              list.items[0].messages == 1 &&
              list.items[0].first_ts == 100 &&
              list.items[0].last_ts == 100);
    xmp_orphan_list_free(&list);

    XMP_CHECK(xmp_orphan_delete(tx, "r@muc", 4, &deleted, &e) == XMP_NOT_FOUND);
    XMP_CHECK(xmp_orphan_delete(tx, "r@muc", 2, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 1);
    XMP_CHECK(xmp_bounds(tx, "r@muc#2", &bounds, &has_bounds, &e) == XMP_OK);
    XMP_CHECK(!has_bounds && bounds.first_uid[0] == '\0');
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 200, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#4") == 0);
    xmp_room_free(&room);
    xmp_roster_item roster_item;
    memset(&roster_item, 0, sizeof(roster_item));
    XMP_CHECK(xmp_roster_set(tx, "owner@x", "contact@x", "Friend", NULL, 0,
                             &roster_item, &e) == XMP_OK);
    XMP_CHECK(roster_item.jid != NULL &&
              strcmp(roster_item.jid, "contact@x") == 0 &&
              roster_item.name != NULL &&
              strcmp(roster_item.name, "Friend") == 0);
    xmp_roster_item_free(&roster_item);
    memset(&prefs_in, 0, sizeof(prefs_in));
    prefs_in.default_pref = XMP_MAM_DEFAULT_ROSTER;
    prefs_in.always.items = prefs_always;
    prefs_in.always.count = 1;
    XMP_CHECK(xmp_mam_prefs_set(tx, "owner@x", &prefs_in, &e) == XMP_OK);
    xmp_test_commit(tx);

    xmp_txn *rtx = xmp_test_read(p);
    bool roster_found = false;
    memset(&roster_item, 0xAB, sizeof(roster_item));
    XMP_CHECK(xmp_roster_get(rtx, "owner@x", "contact@x", &roster_item,
                             &roster_found, &e) == XMP_OK);
    XMP_CHECK(roster_found && roster_item.jid != NULL &&
              strcmp(roster_item.jid, "contact@x") == 0 &&
              roster_item.name != NULL &&
              strcmp(roster_item.name, "Friend") == 0);
    xmp_roster_item_free(&roster_item);
    memset(&prefs_out, 0xAB, sizeof(prefs_out));
    XMP_CHECK(xmp_mam_prefs_get(rtx, "owner@x", &prefs_out, &prefs_found, &e) ==
              XMP_OK);
    XMP_CHECK(prefs_found &&
              prefs_out.default_pref == XMP_MAM_DEFAULT_ROSTER);
    XMP_CHECK(prefs_out.always.count == 1 && prefs_out.always.items != NULL &&
              strcmp(prefs_out.always.items[0], "a@x") == 0);
    XMP_CHECK(prefs_out.never.count == 0 && prefs_out.never.items == NULL);
    xmp_mam_prefs_free(&prefs_out);
    xmp_test_commit(rtx);
    xmp_close(p);

    int version = 0;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw, SQLITE_OPEN_READONLY, NULL) ==
              SQLITE_OK);
    XMP_CHECK(raw_pragma_int(raw, "PRAGMA user_version;", &version) == 0 &&
              version == 5);
    sqlite3_stmt *stmt = NULL;
    XMP_CHECK(sqlite3_prepare_v2(
                  raw,
                  "SELECT COUNT(*) FROM room_generations WHERE jid='r@muc';",
                  -1, &stmt, NULL) == SQLITE_OK);
    XMP_CHECK(sqlite3_step(stmt) == SQLITE_ROW &&
              sqlite3_column_int(stmt, 0) == 4);
    sqlite3_finalize(stmt);
    sqlite3_close(raw);

    xmp_test_db_cleanup(&db);
    return 0;
}

static int raw_read_offline(sqlite3 *db, const char *uid, int *value)
{
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(
        db, "SELECT offline FROM messages WHERE uid = ?1;", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return 1;
    }
    sqlite3_bind_text(stmt, 1, uid, -1, SQLITE_STATIC);
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return 1;
    }
    *value = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return 0;
}

static int raw_read_hidden(sqlite3 *db, const char *uid, int *value);

static int test_upgrade_v3_offline_flag(void)
{
    static const char pre_uid[] =
        "00000000-0000-4000-8000-000000000901";
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char uid_a[XMP_UID_BUF];
    char uid_b[XMP_UID_BUF];

    xmp_test_uid(uid_a, 931);
    xmp_test_uid(uid_b, 932);
    XMP_CHECK(xmp_test_db_path(&db, "upgrade-v3-offline") == 0);
    sqlite3 *raw = NULL;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw,
                              SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                              NULL) == SQLITE_OK);
    XMP_CHECK(raw_exec_migration_file(raw, "0001_init.sql") == 0);
    XMP_CHECK(raw_exec_migration_file(raw, "0002_generation_ledger.sql") == 0);
    XMP_CHECK(raw_exec_migration_file(raw, "0003_roster.sql") == 0);
    XMP_CHECK(raw_exec(raw,
                       "PRAGMA user_version=3;"
                       "INSERT INTO messages (uid, archive, ts, with_jid, kind, "
                       "body, stanza) VALUES ("
                       "'00000000-0000-4000-8000-000000000901',"
                       "'legacy@x',100,'sender@x','chat','old',X'01');") == 0);
    sqlite3_close(raw);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    xmp_new_message ma =
        xmp_test_msg("bob@x", 200, "<message>a</message>", "a");
    ma.offline = true;
    xmp_new_message mb =
        xmp_test_msg("bob@x", 300, "<message>b</message>", "b");
    mb.offline = false;
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", uid_a, &ma, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored);
    XMP_CHECK(xmp_append(tx, "alice@x", uid_b, &mb, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored);
    xmp_test_commit(tx);
    xmp_close(p);
    p = NULL;

    int version = 0;
    int offline = -1;
    int hidden = -1;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw, SQLITE_OPEN_READONLY, NULL) ==
              SQLITE_OK);
    XMP_CHECK(raw_pragma_int(raw, "PRAGMA user_version;", &version) == 0 &&
              version == 5);
    XMP_CHECK(raw_read_offline(raw, pre_uid, &offline) == 0 && offline == 0);
    XMP_CHECK(raw_read_offline(raw, uid_a, &offline) == 0 && offline == 1);
    XMP_CHECK(raw_read_offline(raw, uid_b, &offline) == 0 && offline == 0);
    XMP_CHECK(raw_read_hidden(raw, pre_uid, &hidden) == 0 && hidden == 0);
    XMP_CHECK(raw_read_hidden(raw, uid_a, &hidden) == 0 && hidden == 0);
    XMP_CHECK(raw_read_hidden(raw, uid_b, &hidden) == 0 && hidden == 0);
    XMP_CHECK(raw_has_column(raw, "messages", "offline"));
    XMP_CHECK(raw_has_column(raw, "messages", "hidden"));
    XMP_CHECK(raw_column_default_is(raw, "messages", "hidden", "0"));
    XMP_CHECK(raw_has_named_object(raw, "index", "ix_messages_offline"));
    sqlite3_close(raw);

    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_upgrade_v2_offline_flag(void)
{
    static const char pre_uid[] =
        "00000000-0000-4000-8000-000000000902";
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char uid_a[XMP_UID_BUF];

    xmp_test_uid(uid_a, 941);
    XMP_CHECK(xmp_test_db_path(&db, "upgrade-v2-offline") == 0);
    sqlite3 *raw = NULL;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw,
                              SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                              NULL) == SQLITE_OK);
    XMP_CHECK(raw_exec_migration_file(raw, "0001_init.sql") == 0);
    XMP_CHECK(raw_exec_migration_file(raw, "0002_generation_ledger.sql") == 0);
    XMP_CHECK(raw_exec(raw,
                       "PRAGMA user_version=2;"
                       "INSERT INTO messages (uid, archive, ts, with_jid, kind, "
                       "body, stanza) VALUES ("
                       "'00000000-0000-4000-8000-000000000902',"
                       "'legacy@x',100,'sender@x','chat','old',X'01');") == 0);
    sqlite3_close(raw);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "legacy@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, pre_uid) == 0);
    XMP_CHECK(pg.items[0].ts == 100);
    XMP_CHECK(pg.items[0].with_jid != NULL &&
              strcmp(pg.items[0].with_jid, "sender@x") == 0);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    xmp_new_message ma =
        xmp_test_msg("bob@x", 200, "<message>a</message>", "a");
    ma.offline = true;
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "legacy@x", uid_a, &ma, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored);
    xmp_test_commit(tx);
    xmp_close(p);
    p = NULL;

    int version = 0;
    int offline = -1;
    int hidden = -1;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw, SQLITE_OPEN_READONLY, NULL) ==
              SQLITE_OK);
    XMP_CHECK(raw_pragma_int(raw, "PRAGMA user_version;", &version) == 0 &&
              version == 5);
    XMP_CHECK(raw_read_offline(raw, pre_uid, &offline) == 0 && offline == 0);
    XMP_CHECK(raw_read_offline(raw, uid_a, &offline) == 0 && offline == 1);
    XMP_CHECK(raw_read_hidden(raw, pre_uid, &hidden) == 0 && hidden == 0);
    XMP_CHECK(raw_read_hidden(raw, uid_a, &hidden) == 0 && hidden == 0);
    XMP_CHECK(raw_has_column(raw, "messages", "offline"));
    XMP_CHECK(raw_has_column(raw, "messages", "hidden"));
    XMP_CHECK(raw_column_default_is(raw, "messages", "hidden", "0"));
    XMP_CHECK(raw_has_named_object(raw, "index", "ix_messages_offline"));
    XMP_CHECK(raw_has_named_object(raw, "table", "roster_items"));
    XMP_CHECK(raw_has_named_object(raw, "table", "roster_groups"));
    XMP_CHECK(raw_has_named_object(raw, "table", "roster_pending_in"));
    sqlite3_close(raw);

    xmp_test_db_cleanup(&db);
    return 0;
}

static int raw_read_hidden(sqlite3 *db, const char *uid, int *value)
{
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(
        db, "SELECT hidden FROM messages WHERE uid = ?1;", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return 1;
    }
    sqlite3_bind_text(stmt, 1, uid, -1, SQLITE_STATIC);
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return 1;
    }
    *value = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return 0;
}

static int test_upgrade_v4_to_v5(void)
{
    static const char pre_uid[] =
        "00000000-0000-4000-8000-000000000903";
    static const char *const expected_always[] = {"a@x", "z@x"};
    static const char *const expected_never[] = {"n@x"};
    char *always_items[] = {"z@x", "a@x"};
    char *never_items[] = {"n@x"};
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_mam_prefs in;
    xmp_mam_prefs out;
    xmp_archive_query q;
    xmp_archive_page pg;
    xmp_room_fields fields;
    bool found = false;

    XMP_CHECK(xmp_test_db_path(&db, "upgrade-v4-prefs") == 0);
    sqlite3 *raw = NULL;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw,
                              SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                              NULL) == SQLITE_OK);
    XMP_CHECK(raw_exec_migration_file(raw, "0001_init.sql") == 0);
    XMP_CHECK(raw_exec_migration_file(raw, "0002_generation_ledger.sql") == 0);
    XMP_CHECK(raw_exec_migration_file(raw, "0003_roster.sql") == 0);
    XMP_CHECK(raw_exec_migration_file(raw, "0004_offline.sql") == 0);
    XMP_CHECK(raw_exec(raw,
                       "PRAGMA user_version=4;"
                       "INSERT INTO messages (uid, archive, ts, with_jid, kind, "
                       "body, stanza, offline) VALUES ("
                       "'00000000-0000-4000-8000-000000000903',"
                       "'legacy@x',100,'sender@x','chat','old',X'01',1);"
                       "INSERT INTO room_generations (jid, generation) "
                       "VALUES ('r@muc', 1);"
                       "INSERT INTO rooms (jid, generation, state, created_ts) "
                       "VALUES ('r@muc', 1, 'active', 50);"
                       "INSERT INTO room_config (room, var, value) "
                       "VALUES ('r@muc', 'muc#roomconfig_roomname', 'Lobby');") ==
              0);
    sqlite3_close(raw);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);

    xmp_txn *tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "legacy@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, pre_uid) == 0);
    XMP_CHECK(pg.items[0].ts == 100);
    xmp_archive_page_free(&pg);

    memset(&fields, 0, sizeof(fields));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &fields, &e) == XMP_OK);
    XMP_CHECK(fields.count == 1 && fields.items != NULL);
    XMP_CHECK(fields.items[0].var != NULL &&
              strcmp(fields.items[0].var, "muc#roomconfig_roomname") == 0);
    XMP_CHECK(fields.items[0].value != NULL &&
              strcmp(fields.items[0].value, "Lobby") == 0);
    xmp_room_fields_free(&fields);

    memset(&out, 0xAB, sizeof(out));
    found = true;
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@x", &out, &found, &e) == XMP_OK);
    XMP_CHECK(!found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_ALWAYS);
    XMP_CHECK(out.always.count == 0 && out.always.items == NULL);
    XMP_CHECK(out.never.count == 0 && out.never.items == NULL);
    xmp_mam_prefs_free(&out);
    xmp_test_commit(tx);

    memset(&in, 0, sizeof(in));
    in.default_pref = XMP_MAM_DEFAULT_ROSTER;
    in.always.items = always_items;
    in.always.count = 2;
    in.never.items = never_items;
    in.never.count = 1;
    tx = xmp_test_write(p);
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@x", &in, &e) == XMP_OK);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@x", &out, &found, &e) == XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_ROSTER);
    XMP_CHECK(out.always.count == 2 && out.always.items != NULL);
    XMP_CHECK(strcmp(out.always.items[0], expected_always[0]) == 0);
    XMP_CHECK(strcmp(out.always.items[1], expected_always[1]) == 0);
    XMP_CHECK(out.never.count == 1 && out.never.items != NULL);
    XMP_CHECK(strcmp(out.never.items[0], expected_never[0]) == 0);
    xmp_mam_prefs_free(&out);
    xmp_test_commit(tx);
    xmp_close(p);
    p = NULL;

    int version = 0;
    int hidden = -1;
    int offline = -1;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw, SQLITE_OPEN_READONLY, NULL) ==
              SQLITE_OK);
    XMP_CHECK(raw_pragma_int(raw, "PRAGMA user_version;", &version) == 0 &&
              version == 5);
    XMP_CHECK(raw_read_hidden(raw, pre_uid, &hidden) == 0 && hidden == 0);
    XMP_CHECK(raw_read_offline(raw, pre_uid, &offline) == 0 && offline == 1);
    XMP_CHECK(raw_has_named_object(raw, "table", "mam_prefs"));
    XMP_CHECK(raw_has_named_object(raw, "table", "mam_pref_jids"));
    XMP_CHECK(raw_has_column(raw, "messages", "hidden"));
    XMP_CHECK(raw_column_default_is(raw, "messages", "hidden", "0"));
    sqlite3_close(raw);

    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_refuses_negative_schema_version(void)
{
    xmp_test_db db;
    xmp_persistence *p = (xmp_persistence *)1;
    xmp_error e;

    XMP_CHECK(xmp_test_db_path(&db, "open-negative-version") == 0);
    sqlite3 *raw = NULL;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw,
                              SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                              NULL) == SQLITE_OK);
    XMP_CHECK(raw_exec_migration_file(raw, "0001_init.sql") == 0);
    XMP_CHECK(raw_exec(raw, "PRAGMA user_version=-1;") == 0);
    sqlite3_close(raw);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_UNAVAILABLE);
    XMP_CHECK(p == NULL && e.code == XMP_UNAVAILABLE);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_free_helpers_zero_safe(void)
{
    xmp_archive_page page;
    xmp_room room;
    xmp_room_list rooms;
    xmp_room_fields fields;
    xmp_string_list strings;
    xmp_affiliation_list affiliations;
    xmp_role_list roles;
    xmp_orphan_list orphans;
    xmp_graft_result graft;
    xmp_roster_item roster_item;
    xmp_roster_items roster_items;
    xmp_mam_prefs mam_prefs;
    xmp_error e;

    memset(&page, 0, sizeof(page));
    memset(&room, 0, sizeof(room));
    memset(&rooms, 0, sizeof(rooms));
    memset(&fields, 0, sizeof(fields));
    memset(&strings, 0, sizeof(strings));
    memset(&affiliations, 0, sizeof(affiliations));
    memset(&roles, 0, sizeof(roles));
    memset(&orphans, 0, sizeof(orphans));
    memset(&graft, 0, sizeof(graft));
    memset(&roster_item, 0, sizeof(roster_item));
    memset(&roster_items, 0, sizeof(roster_items));
    memset(&mam_prefs, 0, sizeof(mam_prefs));

    xmp_archive_page_free(&page);
    xmp_archive_page_free(NULL);
    xmp_room_free(&room);
    xmp_room_free(NULL);
    xmp_room_list_free(&rooms);
    xmp_room_list_free(NULL);
    xmp_room_fields_free(&fields);
    xmp_room_fields_free(NULL);
    xmp_string_list_free(&strings);
    xmp_string_list_free(NULL);
    xmp_affiliation_list_free(&affiliations);
    xmp_affiliation_list_free(NULL);
    xmp_role_list_free(&roles);
    xmp_role_list_free(NULL);
    xmp_orphan_list_free(&orphans);
    xmp_orphan_list_free(NULL);
    xmp_graft_result_free(&graft);
    xmp_graft_result_free(NULL);
    xmp_roster_item_free(&roster_item);
    xmp_roster_item_free(NULL);
    xmp_roster_items_free(&roster_items);
    xmp_roster_items_free(NULL);
    xmp_mam_prefs_free(&mam_prefs);
    xmp_mam_prefs_free(NULL);

    memset(&e, 0xAB, sizeof(e));
    xmp_error_clear(&e);
    XMP_CHECK(e.code == XMP_OK && e.kind == XMP_NF_NONE && e.id[0] == '\0');
    xmp_error_clear(NULL);
    xmp_close(NULL);
    return 0;
}

int main(void)
{
    int failures = 0;
    failures += test_open_creates_schema_v1() != 0;
    failures += test_open_sync_modes() != 0;
    failures += test_open_refuses_newer_schema() != 0;
    failures += test_upgrade_v1_generation_ledger() != 0;
    failures += test_upgrade_v2_offline_flag() != 0;
    failures += test_upgrade_v3_offline_flag() != 0;
    failures += test_upgrade_v4_to_v5() != 0;
    failures += test_open_refuses_negative_schema_version() != 0;
    failures += test_open_rejects_second_handle() != 0;
    failures += test_transaction_lifecycle() != 0;
    failures += test_open_invalid_path() != 0;
    failures += test_open_unicode_path() != 0;
    failures += test_close_with_open_read_txn() != 0;
    failures += test_close_with_open_write_txn() != 0;
    failures += test_commit_failure_consumes_tx_and_unlocks() != 0;
    failures += test_read_connection_pool_reuses_connection() != 0;
    failures += test_read_connection_pool_caps_idle_connections() != 0;
#ifndef _WIN32
    failures += test_open_rejects_symlink_alias() != 0;
    failures += test_open_rejects_dangling_symlink_alias() != 0;
#endif
    failures += test_free_helpers_zero_safe() != 0;

    if (failures != 0) {
        fprintf(stderr, "%d sqlite open test(s) failed\n", failures);
        return 1;
    }
    puts("xmpp sqlite open tests ok");
    return 0;
}
