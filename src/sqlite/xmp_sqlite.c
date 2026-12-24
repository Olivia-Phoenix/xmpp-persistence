#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif

#include "xmpp_persistence_sqlite.h"

#include "xmp_sqlite_internal.h"
#include "xmp_migrations_generated.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define XMP_SQLITE_SCHEMA_VERSION 2

xmp_sqlite_txn *xmp_sqlite_tx(xmp_txn *tx)
{
    if (!tx) {
        return NULL;
    }
    return (xmp_sqlite_txn *)tx->impl;
}

xmp_status xmp_sqlite_map_rc(xmp_error *err, int rc)
{
    if (rc == SQLITE_OK) {
        return XMP_OK;
    }
    if (rc == SQLITE_NOMEM) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    xmp_err_set(err, XMP_UNAVAILABLE);
    return XMP_UNAVAILABLE;
}

xmp_status xmp_sqlite_exec(sqlite3 *db, const char *sql, xmp_error *err)
{
    int rc = sqlite3_exec(db, sql, NULL, NULL, NULL);
    return xmp_sqlite_map_rc(err, rc);
}

xmp_status xmp_sqlite_fail(xmp_error *err, xmp_status code)
{
    xmp_err_set(err, code);
    return code;
}

xmp_status xmp_sqlite_sp_begin(sqlite3 *db, xmp_error *err)
{
    if (!db) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    return xmp_sqlite_exec(db, "SAVEPOINT xmp_op;", err);
}

xmp_status xmp_sqlite_sp_commit(sqlite3 *db, xmp_error *err)
{
    if (!db) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    return xmp_sqlite_exec(db, "RELEASE SAVEPOINT xmp_op;", err);
}

void xmp_sqlite_sp_rollback(sqlite3 *db)
{
    if (!db) {
        return;
    }
    (void)sqlite3_exec(db,
                       "ROLLBACK TO SAVEPOINT xmp_op; "
                       "RELEASE SAVEPOINT xmp_op;",
                       NULL, NULL, NULL);
}

xmp_status xmp_sqlite_require_write(xmp_txn *tx, xmp_sqlite_txn **state,
                                    xmp_error *err)
{
    if (state) {
        *state = NULL;
    }
    if (!tx || !tx->impl || !tx->is_write) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_txn *s = xmp_sqlite_tx(tx);
    if (!s || !s->is_write || !s->db || !s->impl) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (state) {
        *state = s;
    }
    return XMP_OK;
}

int xmp_bind_text(sqlite3_stmt *stmt, int idx, const char *s)
{
    if (!stmt) {
        return SQLITE_MISUSE;
    }
    if (!s) {
        return sqlite3_bind_null(stmt, idx);
    }
    return sqlite3_bind_text(stmt, idx, s, -1, SQLITE_TRANSIENT);
}

int xmp_bind_blob(sqlite3_stmt *stmt, int idx, const void *data, size_t len)
{
    if (!stmt) {
        return SQLITE_MISUSE;
    }
    if (!data && len == 0) {
        return sqlite3_bind_null(stmt, idx);
    }
    if (!data || len > (size_t)INT_MAX) {
        return SQLITE_TOOBIG;
    }
    return sqlite3_bind_blob(stmt, idx, data, (int)len, SQLITE_TRANSIENT);
}

void xmp_stmt_reset(sqlite3_stmt *stmt)
{
    if (!stmt) {
        return;
    }
    (void)sqlite3_reset(stmt);
    (void)sqlite3_clear_bindings(stmt);
}

xmp_status xmp_sqlite_bind_rc(sqlite3_stmt *stmt, int rc, xmp_error *err)
{
    if (rc == SQLITE_OK) {
        return XMP_OK;
    }
    xmp_stmt_reset(stmt);
    return xmp_sqlite_map_rc(err, rc);
}

xmp_status xmp_sqlite_prepare_one(sqlite3 *db, const char *sql,
                                  sqlite3_stmt **out, xmp_error *err)
{
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        *out = NULL;
        return xmp_sqlite_map_rc(err, rc);
    }
    *out = stmt;
    return XMP_OK;
}

xmp_status xmp_sqlite_acquire_stmt(xmp_sqlite_txn *state,
                                   sqlite3_stmt *write_stmt, const char *sql,
                                   sqlite3_stmt **out, bool *owned,
                                   xmp_error *err)
{
    *out = NULL;
    *owned = false;
    if (state->is_write) {
        if (!write_stmt) {
            return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        }
        xmp_stmt_reset(write_stmt);
        *out = write_stmt;
        return XMP_OK;
    }
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(state->db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    *out = stmt;
    *owned = true;
    return XMP_OK;
}

void xmp_sqlite_release_stmt(sqlite3_stmt *stmt, bool owned)
{
    if (!stmt) {
        return;
    }
    if (owned) {
        sqlite3_finalize(stmt);
    } else {
        xmp_stmt_reset(stmt);
    }
}

xmp_status xmp_sqlite_dup_text_column(sqlite3_stmt *stmt, int col,
                                      bool required, char **out,
                                      xmp_error *err)
{
    *out = NULL;
    if (sqlite3_column_type(stmt, col) == SQLITE_NULL) {
        if (required) {
            return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        }
        return XMP_OK;
    }
    const unsigned char *text = sqlite3_column_text(stmt, col);
    int bytes = sqlite3_column_bytes(stmt, col);
    if (!text || bytes < 0) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    size_t len = (size_t)bytes;
    char *copy = malloc(len + 1);
    if (!copy) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    if (len != 0) {
        memcpy(copy, text, len);
    }
    copy[len] = '\0';
    *out = copy;
    return XMP_OK;
}

int xmp_sqlite_bind_order(sqlite3_stmt *st, int idx,
                          const xmp_order_key *key,
                          xmp_sqlite_order_kind kind)
{
    if (!st || !key) {
        return SQLITE_MISUSE;
    }
    if (kind == XMP_SQLITE_ORDER_TEXT) {
        return xmp_bind_text(st, idx, key->text);
    }
    return sqlite3_bind_int64(st, idx, key->integer);
}

void xmp_sqlite_column_order(sqlite3_stmt *st, int col,
                             xmp_sqlite_order_kind kind, xmp_order_key *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (!st) {
        return;
    }
    if (kind == XMP_SQLITE_ORDER_TEXT) {
        const unsigned char *text = sqlite3_column_text(st, col);
        int bytes = sqlite3_column_bytes(st, col);
        if (text && bytes > 0) {
            size_t len = (size_t)bytes;
            if (len > sizeof(out->text) - 1) {
                len = sizeof(out->text) - 1;
            }
            memcpy(out->text, text, len);
            out->text[len] = '\0';
        }
    } else {
        out->integer = sqlite3_column_int64(st, col);
    }
}

xmp_status xmp_sqlite_alloc_order(xmp_sqlite_impl *impl, xmp_order_key *out,
                                  xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!impl || !out || !impl->write_db) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (impl->order_kind == XMP_SQLITE_ORDER_INT) {
        return XMP_OK;
    }
    if (impl->order_kind != XMP_SQLITE_ORDER_TEXT) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(
        impl->write_db, "SELECT next_seq FROM order_clock WHERE id = 1;",
        -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return xmp_sqlite_map_rc(err, rc == SQLITE_DONE ? SQLITE_ERROR : rc);
    }
    int64_t next_seq = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    int written = snprintf(out->text, sizeof(out->text), "%020lld",
                           (long long)next_seq);
    if (written < 0 || (size_t)written >= sizeof(out->text)) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    return xmp_sqlite_exec(
        impl->write_db,
        "UPDATE order_clock SET next_seq = next_seq + 1 WHERE id = 1;", err);
}

static void sqlite_release_lock(xmp_sqlite_impl *impl)
{
    if (!impl) {
        return;
    }
#ifdef _WIN32
    if (impl->lock_handle != INVALID_HANDLE_VALUE &&
        impl->lock_handle != NULL) {
        CloseHandle(impl->lock_handle);
        impl->lock_handle = INVALID_HANDLE_VALUE;
    }
#else
    if (impl->lock_fd >= 0) {
        close(impl->lock_fd);
        impl->lock_fd = -1;
    }
#endif
}

#ifdef _WIN32
static xmp_status sqlite_wide_from_utf8(const char *s, wchar_t **out,
                                        xmp_error *err)
{
    *out = NULL;
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (len <= 0) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    wchar_t *wide = malloc((size_t)len * sizeof(*wide));
    if (!wide) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, wide, len) <=
        0) {
        free(wide);
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    *out = wide;
    return XMP_OK;
}

static xmp_status sqlite_utf8_from_wide(const wchar_t *wide, char **out,
                                        xmp_error *err)
{
    *out = NULL;
    int len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    if (len <= 0) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    char *utf8 = malloc((size_t)len);
    if (!utf8) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, len, NULL, NULL) <= 0) {
        free(utf8);
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    *out = utf8;
    return XMP_OK;
}

static xmp_status sqlite_final_path_wide(HANDLE handle, wchar_t **out,
                                         xmp_error *err)
{
    *out = NULL;
    DWORD needed = GetFinalPathNameByHandleW(
        handle, NULL, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (needed == 0) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    DWORD cap = needed + 1;
    wchar_t *buf = malloc((size_t)cap * sizeof(*buf));
    if (!buf) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    DWORD written = GetFinalPathNameByHandleW(
        handle, buf, cap, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (written == 0 || written >= cap) {
        free(buf);
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    *out = buf;
    return XMP_OK;
}

static xmp_status sqlite_full_path_wide(const wchar_t *path, wchar_t **out,
                                        xmp_error *err)
{
    *out = NULL;
    DWORD needed = GetFullPathNameW(path, 0, NULL, NULL);
    if (needed == 0) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    DWORD cap = needed + 1;
    wchar_t *buf = malloc((size_t)cap * sizeof(*buf));
    if (!buf) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    DWORD written = GetFullPathNameW(path, cap, buf, NULL);
    if (written == 0 || written >= cap) {
        free(buf);
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    *out = buf;
    return XMP_OK;
}
#endif

static xmp_status sqlite_canonical_lock_path(const char *path, char **out,
                                             xmp_error *err)
{
    *out = NULL;
#ifdef _WIN32
    wchar_t *wide_path = NULL;
    xmp_status status = sqlite_wide_from_utf8(path, &wide_path, err);
    if (status != XMP_OK) {
        return status;
    }
    wchar_t *canonical = NULL;
    HANDLE handle = CreateFileW(
        wide_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (handle != INVALID_HANDLE_VALUE) {
        status = sqlite_final_path_wide(handle, &canonical, err);
        CloseHandle(handle);
        if (status != XMP_OK) {
            free(wide_path);
            return status;
        }
    } else {
        HANDLE reparse = CreateFileW(
            wide_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            NULL, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (reparse != INVALID_HANDLE_VALUE) {
            CloseHandle(reparse);
            free(wide_path);
            return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        }
        wchar_t *full = NULL;
        status = sqlite_full_path_wide(wide_path, &full, err);
        free(wide_path);
        if (status != XMP_OK) {
            return status;
        }
        wchar_t *slash = wcsrchr(full, L'\\');
        if (!slash) {
            slash = wcsrchr(full, L'/');
        }
        if (!slash || slash[1] == L'\0') {
            free(full);
            return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        }
        size_t parent_len = (size_t)(slash - full);
        if (parent_len == 0) {
            parent_len = 1;
        }
        wchar_t *parent = malloc((parent_len + 2) * sizeof(*parent));
        if (!parent) {
            free(full);
            xmp_err_no_memory(err);
            return XMP_NO_MEMORY;
        }
        memcpy(parent, full, parent_len * sizeof(*parent));
        parent[parent_len] = L'\0';
        if (parent_len == 2 && parent[1] == L':') {
            parent[2] = L'\\';
            parent[3] = L'\0';
        }
        const wchar_t *base = slash + 1;
        HANDLE dir = CreateFileW(
            parent, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        free(parent);
        if (dir == INVALID_HANDLE_VALUE) {
            free(full);
            return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        }
        wchar_t *parent_canon = NULL;
        status = sqlite_final_path_wide(dir, &parent_canon, err);
        CloseHandle(dir);
        if (status != XMP_OK) {
            free(full);
            return status;
        }
        size_t p_len = wcslen(parent_canon);
        size_t b_len = wcslen(base);
        bool need_sep = p_len > 0 && parent_canon[p_len - 1] != L'\\' &&
                        parent_canon[p_len - 1] != L'/';
        size_t total = p_len + (need_sep ? 1 : 0) + b_len;
        canonical = malloc((total + 1) * sizeof(*canonical));
        if (!canonical) {
            free(parent_canon);
            free(full);
            xmp_err_no_memory(err);
            return XMP_NO_MEMORY;
        }
        memcpy(canonical, parent_canon, p_len * sizeof(*canonical));
        size_t pos = p_len;
        if (need_sep) {
            canonical[pos++] = L'\\';
        }
        memcpy(canonical + pos, base, b_len * sizeof(*canonical));
        canonical[pos + b_len] = L'\0';
        free(parent_canon);
        free(full);
    }
    size_t clen = wcslen(canonical);
    wchar_t *lock_wide = malloc((clen + 6) * sizeof(*lock_wide));
    if (!lock_wide) {
        free(canonical);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    memcpy(lock_wide, canonical, clen * sizeof(*lock_wide));
    memcpy(lock_wide + clen, L".lock", 6 * sizeof(*lock_wide));
    free(canonical);
    status = sqlite_utf8_from_wide(lock_wide, out, err);
    free(lock_wide);
    return status;
#else
    char *canonical = realpath(path, NULL);
    if (canonical) {
        size_t clen = strlen(canonical);
        char *lock = malloc(clen + 6);
        if (!lock) {
            free(canonical);
            xmp_err_no_memory(err);
            return XMP_NO_MEMORY;
        }
        memcpy(lock, canonical, clen);
        memcpy(lock + clen, ".lock", 6);
        free(canonical);
        *out = lock;
        return XMP_OK;
    }
    struct stat st;
    if (lstat(path, &st) == 0) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    if (base[0] == '\0') {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    char *parent_arg = NULL;
    const char *parent = ".";
    if (slash) {
        size_t dir_len = (size_t)(slash - path);
        if (dir_len == 0) {
            parent = "/";
        } else {
            parent_arg = malloc(dir_len + 1);
            if (!parent_arg) {
                xmp_err_no_memory(err);
                return XMP_NO_MEMORY;
            }
            memcpy(parent_arg, path, dir_len);
            parent_arg[dir_len] = '\0';
            parent = parent_arg;
        }
    }
    char *parent_real = realpath(parent, NULL);
    free(parent_arg);
    if (!parent_real) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    size_t plen = strlen(parent_real);
    size_t blen = strlen(base);
    bool root = plen == 1 && parent_real[0] == '/';
    size_t size = plen + (root ? 0 : 1) + blen + 5 + 1;
    char *lock = malloc(size);
    if (!lock) {
        free(parent_real);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    int written = snprintf(lock, size, root ? "%s%s.lock" : "%s/%s.lock",
                           parent_real, base);
    free(parent_real);
    if (written < 0 || (size_t)written >= size) {
        free(lock);
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    *out = lock;
    return XMP_OK;
#endif
}

static xmp_status sqlite_acquire_lock(xmp_sqlite_impl *impl,
                                      const char *lock_path, xmp_error *err)
{
#ifdef _WIN32
    int wide_len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, lock_path,
                                       -1, NULL, 0);
    if (wide_len <= 0) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    wchar_t *wide_path = malloc((size_t)wide_len * sizeof(*wide_path));
    if (!wide_path) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    int converted = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                        lock_path, -1, wide_path, wide_len);
    if (converted <= 0) {
        free(wide_path);
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    HANDLE handle = CreateFileW(wide_path, GENERIC_READ | GENERIC_WRITE, 0,
                                NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                NULL);
    free(wide_path);
    if (handle == INVALID_HANDLE_VALUE) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    impl->lock_handle = handle;
    return XMP_OK;
#else
#ifdef O_CLOEXEC
    int fd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC, 0644);
#else
    int fd = open(lock_path, O_CREAT | O_RDWR, 0644);
#endif
    if (fd < 0) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
#ifndef O_CLOEXEC
    int fd_flags = fcntl(fd, F_GETFD);
    if (fd_flags < 0 || fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC) != 0) {
        close(fd);
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
#endif
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    impl->lock_fd = fd;
    return XMP_OK;
#endif
}

static xmp_status sqlite_enable_wal(sqlite3 *db, xmp_error *err)
{
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, "PRAGMA journal_mode=WAL;", -1, &stmt,
                                NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    const unsigned char *text = sqlite3_column_text(stmt, 0);
    static const char wal[] = "wal";
    bool is_wal = text != NULL;
    for (size_t i = 0; is_wal && i < 3; i++) {
        unsigned char c = text[i];
        if (c >= 'A' && c <= 'Z') {
            c = (unsigned char)(c - 'A' + 'a');
        }
        if (c != (unsigned char)wal[i]) {
            is_wal = false;
        }
    }
    if (is_wal && text[3] != '\0') {
        is_wal = false;
    }
    sqlite3_finalize(stmt);
    if (!is_wal) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    return XMP_OK;
}

static xmp_status sqlite_read_user_version(sqlite3 *db, int *out_version,
                                           xmp_error *err)
{
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, "PRAGMA user_version;", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return xmp_sqlite_map_rc(err, rc == SQLITE_DONE ? SQLITE_ERROR : rc);
    }
    *out_version = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return XMP_OK;
}

#ifndef NDEBUG
static xmp_status sqlite_check_integrity(sqlite3 *db, xmp_error *err)
{
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, "PRAGMA integrity_check;", -1, &stmt,
                                NULL);
    if (rc != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    int rows = 0;
    bool first_ok = false;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const unsigned char *text = sqlite3_column_text(stmt, 0);
        if (rows == 0 && text &&
            strcmp((const char *)text, "ok") == 0) {
            first_ok = true;
        }
        rows++;
    }
    if (rc != SQLITE_DONE) {
        sqlite3_finalize(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    sqlite3_finalize(stmt);
    if (rows != 1 || !first_ok) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    return XMP_OK;
}
#endif

static const xmp_sqlite_migration *sqlite_find_migration(const char *name)
{
    size_t count =
        sizeof(xmp_sqlite_migrations) / sizeof(xmp_sqlite_migrations[0]);
    for (size_t i = 0; i < count; i++) {
        if (strcmp(xmp_sqlite_migrations[i].name, name) == 0) {
            return &xmp_sqlite_migrations[i];
        }
    }
    return NULL;
}

static xmp_status sqlite_apply_migration(xmp_sqlite_impl *impl,
                                         const char *name, int version,
                                         xmp_error *err)
{
    const xmp_sqlite_migration *migration = sqlite_find_migration(name);
    if (!migration) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    char pragma[48];
    int written = snprintf(pragma, sizeof(pragma),
                           "PRAGMA user_version = %d;", version);
    if (written < 0 || (size_t)written >= sizeof(pragma)) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    xmp_status status =
        xmp_sqlite_exec(impl->write_db, "BEGIN IMMEDIATE;", err);
    if (status != XMP_OK) {
        return status;
    }
    status = xmp_sqlite_exec(impl->write_db, migration->sql, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_exec(impl->write_db, pragma, err);
    }
    if (status == XMP_OK) {
        status = xmp_sqlite_exec(impl->write_db, "COMMIT;", err);
    }
    if (status != XMP_OK) {
        (void)sqlite3_exec(impl->write_db, "ROLLBACK;", NULL, NULL, NULL);
        return status;
    }
    return XMP_OK;
}

static xmp_status sqlite_apply_migrations(xmp_sqlite_impl *impl,
                                          int user_version, xmp_error *err)
{
    if (user_version < 0 || user_version > XMP_SQLITE_SCHEMA_VERSION) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    int version = user_version;
    if (version == 0) {
        const char *name =
            impl && impl->order_kind == XMP_SQLITE_ORDER_TEXT
                ? "0001_init_text_order"
                : "0001_init";
        xmp_status status = sqlite_apply_migration(impl, name, 1, err);
        if (status != XMP_OK) {
            return status;
        }
        version = 1;
    }
    if (version == 1) {
        xmp_status status =
            sqlite_apply_migration(impl, "0002_generation_ledger", 2, err);
        if (status != XMP_OK) {
            return status;
        }
    }
    return XMP_OK;
}

static sqlite3 *sqlite_read_pool_pop(xmp_sqlite_impl *impl)
{
    sqlite3 *db = NULL;
    xmp_mutex_lock(&impl->read_pool_mutex);
    if (impl->read_pool_count > 0) {
        db = impl->read_pool[--impl->read_pool_count];
        impl->read_pool[impl->read_pool_count] = NULL;
    }
    xmp_mutex_unlock(&impl->read_pool_mutex);
    return db;
}

static void sqlite_read_pool_push(xmp_sqlite_impl *impl, sqlite3 *db)
{
    bool stored = false;
    if (!db) {
        return;
    }
    xmp_mutex_lock(&impl->read_pool_mutex);
    if (impl->read_pool_count < XMP_SQLITE_READ_POOL_MAX) {
        impl->read_pool[impl->read_pool_count++] = db;
        stored = true;
    }
    xmp_mutex_unlock(&impl->read_pool_mutex);
    if (!stored) {
        sqlite3_close(db);
    }
}

static void sqlite_read_pool_note_open(xmp_sqlite_impl *impl)
{
    xmp_mutex_lock(&impl->read_pool_mutex);
    impl->read_connections_opened++;
    xmp_mutex_unlock(&impl->read_pool_mutex);
}

static void sqlite_read_pool_clear(xmp_sqlite_impl *impl)
{
    for (size_t i = 0; i < impl->read_pool_count; i++) {
        if (impl->read_pool[i]) {
            sqlite3_close(impl->read_pool[i]);
            impl->read_pool[i] = NULL;
        }
    }
    impl->read_pool_count = 0;
}

static void sqlite_impl_teardown(xmp_sqlite_impl *impl)
{
    if (!impl) {
        return;
    }
    xmp_sqlite_finalize_archive(impl);
    xmp_sqlite_finalize_room(impl);
    xmp_sqlite_finalize_admin(impl);
    sqlite_read_pool_clear(impl);
    if (impl->write_db) {
        sqlite3_close(impl->write_db);
        impl->write_db = NULL;
    }
    sqlite_release_lock(impl);
    xmp_mutex_destroy(&impl->mutex);
    xmp_mutex_destroy(&impl->ref_mutex);
    xmp_mutex_destroy(&impl->read_pool_mutex);
    free(impl->path);
    free(impl);
}

static void sqlite_impl_ref(xmp_sqlite_impl *impl)
{
    xmp_mutex_lock(&impl->ref_mutex);
    impl->refs++;
    xmp_mutex_unlock(&impl->ref_mutex);
}

static void sqlite_impl_unref(xmp_sqlite_impl *impl)
{
    bool last = false;
    xmp_mutex_lock(&impl->ref_mutex);
    if (impl->refs > 0) {
        impl->refs--;
    }
    last = impl->refs == 0;
    xmp_mutex_unlock(&impl->ref_mutex);
    if (last) {
        sqlite_impl_teardown(impl);
    }
}

static void sqlite_close(xmp_persistence *p)
{
    if (!p) {
        return;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
    free(p);
    if (impl) {
        sqlite_impl_unref(impl);
    }
}

static xmp_status sqlite_write_begin(xmp_persistence *p, xmp_txn **out,
                                     xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    if (!p || !p->impl || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
    xmp_txn *tx = calloc(1, sizeof(*tx));
    xmp_sqlite_txn *state = calloc(1, sizeof(*state));
    if (!tx || !state) {
        free(tx);
        free(state);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    xmp_mutex_lock(&impl->mutex);
    xmp_status status =
        xmp_sqlite_exec(impl->write_db, "BEGIN IMMEDIATE;", err);
    if (status != XMP_OK) {
        xmp_mutex_unlock(&impl->mutex);
        free(state);
        free(tx);
        return status;
    }
    state->impl = impl;
    state->db = impl->write_db;
    state->is_write = true;
    sqlite_impl_ref(impl);
    tx->ops = p->ops;
    tx->impl = state;
    tx->is_write = true;
    *out = tx;
    return XMP_OK;
}

static xmp_status sqlite_read_begin(xmp_persistence *p, xmp_txn **out,
                                    xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    if (!p || !p->impl || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
    sqlite3 *db = sqlite_read_pool_pop(impl);
    xmp_status status = XMP_OK;
    if (!db) {
        int rc = sqlite3_open_v2(impl->path, &db,
                                 SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX,
                                 NULL);
        if (rc != SQLITE_OK) {
            if (db) {
                sqlite3_close(db);
            }
            return xmp_sqlite_map_rc(err, rc);
        }
        sqlite_read_pool_note_open(impl);
        status = xmp_sqlite_exec(db, "PRAGMA busy_timeout=5000;", err);
        if (status == XMP_OK) {
            status = xmp_sqlite_exec(db, "PRAGMA foreign_keys=ON;", err);
        }
        if (status == XMP_OK) {
            status = xmp_sqlite_exec(db, "PRAGMA query_only=ON;", err);
        }
        if (status != XMP_OK) {
            sqlite3_close(db);
            return status;
        }
    }
    status = xmp_sqlite_exec(db, "BEGIN DEFERRED;", err);
    if (status != XMP_OK) {
        sqlite3_close(db);
        return status;
    }
    xmp_txn *tx = calloc(1, sizeof(*tx));
    xmp_sqlite_txn *state = calloc(1, sizeof(*state));
    if (!tx || !state) {
        free(tx);
        free(state);
        (void)sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
        sqlite3_close(db);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    state->impl = impl;
    state->db = db;
    state->is_write = false;
    sqlite_impl_ref(impl);
    tx->ops = p->ops;
    tx->impl = state;
    tx->is_write = false;
    *out = tx;
    return XMP_OK;
}

static xmp_status sqlite_commit(xmp_txn *tx, xmp_error *err)
{
    if (!tx || !tx->impl) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_txn *state = (xmp_sqlite_txn *)tx->impl;
    xmp_sqlite_impl *impl = state->impl;
    xmp_status status = XMP_OK;
    if (state->is_write) {
        int rc = sqlite3_exec(state->db, "COMMIT;", NULL, NULL, NULL);
        if (rc != SQLITE_OK) {
            (void)sqlite3_exec(state->db, "ROLLBACK;", NULL, NULL, NULL);
            status = xmp_sqlite_map_rc(err, rc);
        }
        xmp_mutex_unlock(&impl->mutex);
    } else if (state->db) {
        int rc = sqlite3_exec(state->db, "COMMIT;", NULL, NULL, NULL);
        if (rc == SQLITE_OK) {
            sqlite_read_pool_push(impl, state->db);
        } else {
            (void)sqlite3_exec(state->db, "ROLLBACK;", NULL, NULL, NULL);
            sqlite3_close(state->db);
        }
    }
    free(state);
    free(tx);
    sqlite_impl_unref(impl);
    return status;
}

static void sqlite_rollback(xmp_txn *tx)
{
    if (!tx || !tx->impl) {
        return;
    }
    xmp_sqlite_txn *state = (xmp_sqlite_txn *)tx->impl;
    xmp_sqlite_impl *impl = state->impl;
    if (state->is_write) {
        (void)sqlite3_exec(state->db, "ROLLBACK;", NULL, NULL, NULL);
        xmp_mutex_unlock(&impl->mutex);
    } else if (state->db) {
        int rc = sqlite3_exec(state->db, "ROLLBACK;", NULL, NULL, NULL);
        if (rc == SQLITE_OK) {
            sqlite_read_pool_push(impl, state->db);
        } else {
            sqlite3_close(state->db);
        }
    }
    free(state);
    free(tx);
    sqlite_impl_unref(impl);
}

static const struct xmp_backend_ops xmp_sqlite_backend_ops = {
    .close = sqlite_close,
    .read_begin = sqlite_read_begin,
    .write_begin = sqlite_write_begin,
    .commit = sqlite_commit,
    .rollback = sqlite_rollback,
    .new_uid = xmp_sqlite_new_uid,
    .append = xmp_sqlite_append,
    .page = xmp_sqlite_page,
    .bounds = xmp_sqlite_bounds,
    .exists = xmp_sqlite_exists,
    .redact = xmp_sqlite_redact,
    .trim = xmp_sqlite_trim,
    .purge_archive = xmp_sqlite_purge_archive,
    .room_claim = xmp_sqlite_room_claim,
    .room_get = xmp_sqlite_room_get,
    .room_list = xmp_sqlite_room_list,
    .room_get_config = xmp_sqlite_room_get_config,
    .room_set_config = xmp_sqlite_room_set_config,
    .room_configure = xmp_sqlite_room_configure,
    .room_set_subject = xmp_sqlite_room_set_subject,
    .room_destroy = xmp_sqlite_room_destroy,
    .room_sweep_expired = xmp_sqlite_room_sweep_expired,
    .room_affiliation = xmp_sqlite_room_affiliation,
    .room_set_affiliation = xmp_sqlite_room_set_affiliation,
    .room_list_affiliations = xmp_sqlite_room_list_affiliations,
    .room_role = xmp_sqlite_room_role,
    .room_set_role = xmp_sqlite_room_set_role,
    .room_list_roles = xmp_sqlite_room_list_roles,
    .orphan_list = xmp_sqlite_orphan_list,
    .orphan_delete = xmp_sqlite_orphan_delete,
    .room_graft = xmp_sqlite_room_graft,
};

xmp_status xmp_sqlite_open_variant(const char *path,
                                   xmp_sqlite_order_kind order_kind,
                                   xmp_persistence **out, xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    if (!out || (order_kind != XMP_SQLITE_ORDER_INT &&
                 order_kind != XMP_SQLITE_ORDER_TEXT)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!path || path[0] == '\0' || strcmp(path, ":memory:") == 0) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }

    xmp_persistence *p = calloc(1, sizeof(*p));
    xmp_sqlite_impl *impl = calloc(1, sizeof(*impl));
    if (!p || !impl) {
        free(p);
        free(impl);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
#ifdef _WIN32
    impl->lock_handle = INVALID_HANDLE_VALUE;
#else
    impl->lock_fd = -1;
#endif
    impl->order_kind = order_kind;

    xmp_status status = XMP_UNAVAILABLE;
    char *lock_path = NULL;

    impl->path = xmp_strdup(path);
    if (!impl->path) {
        status = XMP_NO_MEMORY;
        xmp_err_no_memory(err);
        goto fail;
    }
    status = sqlite_canonical_lock_path(path, &lock_path, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = sqlite_acquire_lock(impl, lock_path, err);
    if (status != XMP_OK) {
        goto fail;
    }
    free(lock_path);
    lock_path = NULL;

    int rc = sqlite3_open_v2(
        path, &impl->write_db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        NULL);
    if (rc != SQLITE_OK) {
        status = xmp_sqlite_map_rc(err, rc);
        goto fail;
    }

    status = xmp_sqlite_exec(impl->write_db, "PRAGMA busy_timeout=5000;", err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = sqlite_enable_wal(impl->write_db, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_exec(impl->write_db, "PRAGMA foreign_keys=ON;", err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_exec(impl->write_db, "PRAGMA synchronous=FULL;", err);
    if (status != XMP_OK) {
        goto fail;
    }

    int user_version = 0;
    status = sqlite_read_user_version(impl->write_db, &user_version, err);
    if (status != XMP_OK) {
        goto fail;
    }
    if (user_version > XMP_SQLITE_SCHEMA_VERSION) {
        status = xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        goto fail;
    }
    status = sqlite_apply_migrations(impl, user_version, err);
    if (status != XMP_OK) {
        goto fail;
    }
#ifndef NDEBUG
    status = sqlite_check_integrity(impl->write_db, err);
    if (status != XMP_OK) {
        goto fail;
    }
#endif
    status = xmp_sqlite_prepare_archive(impl, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_room(impl, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_admin(impl, err);
    if (status != XMP_OK) {
        goto fail;
    }

    xmp_mutex_init(&impl->mutex);
    xmp_mutex_init(&impl->ref_mutex);
    xmp_mutex_init(&impl->read_pool_mutex);
    impl->refs = 1;

    p->ops = &xmp_sqlite_backend_ops;
    p->impl = impl;
    free(lock_path);
    *out = p;
    return XMP_OK;

fail:
    free(lock_path);
    xmp_sqlite_finalize_archive(impl);
    xmp_sqlite_finalize_room(impl);
    xmp_sqlite_finalize_admin(impl);
    if (impl->write_db) {
        sqlite3_close(impl->write_db);
        impl->write_db = NULL;
    }
    sqlite_release_lock(impl);
    free(impl->path);
    free(impl);
    free(p);
    *out = NULL;
    return status;
}

xmp_status xmp_sqlite_open(const char *path, xmp_persistence **out,
                           xmp_error *err)
{
    return xmp_sqlite_open_variant(path, XMP_SQLITE_ORDER_INT, out, err);
}
