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

#endif
