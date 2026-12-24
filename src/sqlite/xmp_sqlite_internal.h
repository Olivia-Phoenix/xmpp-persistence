#ifndef XMP_SQLITE_INTERNAL_H
#define XMP_SQLITE_INTERNAL_H

#include "xmp_internal.h"
#include "xmp_platform.h"

#include <sqlite3.h>

typedef struct {
    const char *name;
    const char *sql;
} xmp_sqlite_migration;

#define XMP_SQLITE_ORDER_INTEGER 0
#define XMP_SQLITE_ORDER_TEXT 1

typedef struct {
    char *path;
#ifdef _WIN32
    HANDLE lock_handle;
#else
    int lock_fd;
#endif
    sqlite3 *write_db;
    xmp_mutex mutex;
    int order_kind;
    sqlite3_stmt *stmt_ts_max;
    sqlite3_stmt *stmt_insert_message;
    sqlite3_stmt *stmt_uid_lookup;
    sqlite3_stmt *stmt_select_seq;
    sqlite3_stmt *stmt_exists;
    sqlite3_stmt *stmt_bounds_first;
    sqlite3_stmt *stmt_bounds_last;
    sqlite3_stmt *stmt_page_asc;
    sqlite3_stmt *stmt_page_desc;
    sqlite3_stmt *stmt_redact;
    sqlite3_stmt *stmt_trim_boundary;
    sqlite3_stmt *stmt_trim_prefix;
    sqlite3_stmt *stmt_delete_archive;
} xmp_sqlite_impl;

typedef struct {
    xmp_persistence *owner;
    sqlite3 *db;
    bool is_write;
} xmp_sqlite_txn;

xmp_sqlite_txn *xmp_sqlite_tx(xmp_txn *tx);
xmp_status xmp_sqlite_map_rc(xmp_error *err, int rc);
xmp_status xmp_sqlite_exec(sqlite3 *db, const char *sql, xmp_error *err);
xmp_status xmp_sqlite_fail(xmp_sqlite_impl *impl, xmp_error *err,
                           xmp_status code);
xmp_status xmp_sqlite_require_write(xmp_txn *tx, xmp_sqlite_txn **state,
                                    xmp_error *err);
int xmp_bind_text(sqlite3_stmt *stmt, int idx, const char *s);
int xmp_bind_blob(sqlite3_stmt *stmt, int idx, const void *data, size_t len);
void xmp_stmt_reset(sqlite3_stmt *stmt);

xmp_status xmp_sqlite_prepare_archive(xmp_sqlite_impl *impl, xmp_error *err);
void xmp_sqlite_finalize_archive(xmp_sqlite_impl *impl);

xmp_status xmp_sqlite_new_uid(xmp_persistence *p, char out[XMP_UID_BUF],
                              xmp_error *err);
xmp_status xmp_sqlite_append(xmp_txn *tx, const char *archive, const char *uid,
                             const xmp_new_message *entry,
                             xmp_append_result *out, xmp_error *err);
xmp_status xmp_sqlite_page(xmp_txn *tx, const char *archive,
                           const xmp_archive_query *q, xmp_archive_page *out,
                           xmp_error *err);
xmp_status xmp_sqlite_bounds(xmp_txn *tx, const char *archive,
                             xmp_archive_bounds *out, bool *has_bounds,
                             xmp_error *err);
xmp_status xmp_sqlite_exists(xmp_txn *tx, const char *archive, const char *uid,
                             bool *exists, xmp_error *err);
xmp_status xmp_sqlite_redact(xmp_txn *tx, const char *archive, const char *uid,
                             bool *redacted, xmp_error *err);
xmp_status xmp_sqlite_trim(xmp_txn *tx, const char *archive,
                           int64_t keep_since, int64_t *deleted,
                           xmp_error *err);
xmp_status xmp_sqlite_purge_archive(xmp_txn *tx, const char *archive,
                                    int64_t *deleted, xmp_error *err);

#endif
