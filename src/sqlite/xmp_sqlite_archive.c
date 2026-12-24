#include "xmp_sqlite_internal.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SQL_TS_MAX                                                             \
    "SELECT COALESCE(MAX(ts), 0) FROM messages WHERE archive = ?1"
#define SQL_INSERT_MESSAGE                                                     \
    "INSERT INTO messages (uid, archive, ts, with_jid, kind, body, stanza, "   \
    "origin_archive, origin_uid) "                                             \
    "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9) "                             \
    "ON CONFLICT(uid) DO NOTHING"
#define SQL_INSERT_MESSAGE_TEXT                                                \
    "INSERT INTO messages (seq, uid, archive, ts, with_jid, kind, body, "      \
    "stanza, origin_archive, origin_uid) "                                     \
    "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10) "                        \
    "ON CONFLICT(uid) DO NOTHING"
#define SQL_UID_LOOKUP "SELECT archive, ts FROM messages WHERE uid = ?1"
#define SQL_SELECT_SEQ                                                         \
    "SELECT seq FROM messages WHERE archive = ?1 AND uid = ?2"
#define SQL_EXISTS                                                             \
    "SELECT 1 FROM messages WHERE archive = ?1 AND uid = ?2 LIMIT 1"
#define SQL_BOUNDS_FIRST                                                       \
    "SELECT uid, ts FROM messages WHERE archive = ?1 ORDER BY seq ASC LIMIT 1"
#define SQL_BOUNDS_LAST                                                        \
    "SELECT uid, ts FROM messages WHERE archive = ?1 ORDER BY seq DESC LIMIT 1"
#define SQL_PAGE_SELECT                                                        \
    "SELECT uid, ts, with_jid, body, stanza FROM messages\n"                   \
    "WHERE archive = ?1\n"                                                     \
    "  AND (?2 IS NULL OR with_jid = ?2)\n"                                    \
    "  AND (?3 IS NULL OR ts >= ?3)\n"                                         \
    "  AND (?4 IS NULL OR ts < ?4)\n"                                          \
    "  AND (?5 = 0 OR kind <> 'groupchat')\n"                                  \
    "  AND (?6 IS NULL OR seq > ?6)\n"                                         \
    "  AND (?7 IS NULL OR seq < ?7)\n"                                         \
    "  AND (?8 IS NULL OR seq > ?8)\n"                                         \
    "  AND (?9 IS NULL OR seq < ?9)\n"
#define SQL_PAGE_ASC SQL_PAGE_SELECT "ORDER BY seq ASC LIMIT ?10"
#define SQL_PAGE_DESC SQL_PAGE_SELECT "ORDER BY seq DESC LIMIT ?10"
#define SQL_REDACT                                                             \
    "UPDATE messages SET stanza = NULL, body = NULL\n"                         \
    "WHERE (archive = ?1 AND uid = ?2)\n"                                      \
    "   OR (origin_archive = ?1 AND origin_uid = ?2)"
#define SQL_TRIM_BOUNDARY                                                      \
    "SELECT MIN(seq) FROM messages WHERE archive = ?1 AND ts >= ?2"
#define SQL_TRIM_PREFIX                                                        \
    "DELETE FROM messages WHERE archive = ?1 AND seq < ?2"
#define SQL_DELETE_ARCHIVE "DELETE FROM messages WHERE archive = ?1"

static xmp_status prepare_one(sqlite3 *db, const char *sql,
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

xmp_status xmp_sqlite_prepare_archive(xmp_sqlite_impl *impl, xmp_error *err)
{
    if (!impl || !impl->write_db) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_status status;
    status = prepare_one(impl->write_db, SQL_TS_MAX, &impl->stmt_ts_max, err);
    if (status != XMP_OK) {
        goto fail;
    }
    const char *insert_sql = impl->order_kind == XMP_SQLITE_ORDER_TEXT
                                 ? SQL_INSERT_MESSAGE_TEXT
                                 : SQL_INSERT_MESSAGE;
    status = prepare_one(impl->write_db, insert_sql,
                         &impl->stmt_insert_message, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_UID_LOOKUP,
                         &impl->stmt_uid_lookup, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_SELECT_SEQ,
                         &impl->stmt_select_seq, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_EXISTS, &impl->stmt_exists, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_BOUNDS_FIRST,
                         &impl->stmt_bounds_first, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_BOUNDS_LAST,
                         &impl->stmt_bounds_last, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_PAGE_ASC, &impl->stmt_page_asc,
                         err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_PAGE_DESC, &impl->stmt_page_desc,
                         err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_REDACT, &impl->stmt_redact, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_TRIM_BOUNDARY,
                         &impl->stmt_trim_boundary, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_TRIM_PREFIX,
                         &impl->stmt_trim_prefix, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_DELETE_ARCHIVE,
                         &impl->stmt_delete_archive, err);
    if (status != XMP_OK) {
        goto fail;
    }
    return XMP_OK;
fail:
    xmp_sqlite_finalize_archive(impl);
    return status;
}

void xmp_sqlite_finalize_archive(xmp_sqlite_impl *impl)
{
    if (!impl) {
        return;
    }
    sqlite3_finalize(impl->stmt_ts_max);
    impl->stmt_ts_max = NULL;
    sqlite3_finalize(impl->stmt_insert_message);
    impl->stmt_insert_message = NULL;
    sqlite3_finalize(impl->stmt_uid_lookup);
    impl->stmt_uid_lookup = NULL;
    sqlite3_finalize(impl->stmt_select_seq);
    impl->stmt_select_seq = NULL;
    sqlite3_finalize(impl->stmt_exists);
    impl->stmt_exists = NULL;
    sqlite3_finalize(impl->stmt_bounds_first);
    impl->stmt_bounds_first = NULL;
    sqlite3_finalize(impl->stmt_bounds_last);
    impl->stmt_bounds_last = NULL;
    sqlite3_finalize(impl->stmt_page_asc);
    impl->stmt_page_asc = NULL;
    sqlite3_finalize(impl->stmt_page_desc);
    impl->stmt_page_desc = NULL;
    sqlite3_finalize(impl->stmt_redact);
    impl->stmt_redact = NULL;
    sqlite3_finalize(impl->stmt_trim_boundary);
    impl->stmt_trim_boundary = NULL;
    sqlite3_finalize(impl->stmt_trim_prefix);
    impl->stmt_trim_prefix = NULL;
    sqlite3_finalize(impl->stmt_delete_archive);
    impl->stmt_delete_archive = NULL;
}

static xmp_status bind_rc(sqlite3_stmt *stmt, int rc, xmp_error *err)
{
    if (rc == SQLITE_OK) {
        return XMP_OK;
    }
    xmp_stmt_reset(stmt);
    return xmp_sqlite_map_rc(err, rc);
}

xmp_status xmp_sqlite_new_uid(xmp_persistence *p, char out[XMP_UID_BUF],
                              xmp_error *err)
{
    if (!p || !p->impl || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    unsigned char bytes[16];
    sqlite3_randomness((int)sizeof(bytes), bytes);
    bytes[6] = (unsigned char)((bytes[6] & 0x0f) | 0x40);
    bytes[8] = (unsigned char)((bytes[8] & 0x3f) | 0x80);

    static const char hex[] = "0123456789abcdef";
    char *dst = out;
    for (size_t i = 0; i < sizeof(bytes); i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            *dst++ = '-';
        }
        *dst++ = hex[bytes[i] >> 4];
        *dst++ = hex[bytes[i] & 0x0f];
    }
    *dst = '\0';
    return XMP_OK;
}

static xmp_status acquire_stmt(xmp_sqlite_txn *state,
                               sqlite3_stmt *write_stmt, const char *sql,
                               sqlite3_stmt **out, bool *owned,
                               xmp_error *err)
{
    *out = NULL;
    *owned = false;
    if (state->is_write) {
        if (!write_stmt) {
            return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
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

static void release_stmt(sqlite3_stmt *stmt, bool owned)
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

xmp_status xmp_sqlite_append(xmp_txn *tx, const char *archive, const char *uid,
                             const xmp_new_message *entry,
                             xmp_append_result *out, xmp_error *err)
{
    if (out) {
        out->stored = false;
        out->ts = 0;
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!out || !archive || archive[0] == '\0' || !xmp_uid_valid(uid) ||
        !entry || !entry->with_jid || entry->with_jid[0] == '\0' ||
        !entry->stanza.data || entry->stanza.len == 0 ||
        entry->stanza.len > (size_t)INT_MAX ||
        (entry->kind != XMP_KIND_CHAT &&
         entry->kind != XMP_KIND_GROUPCHAT)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (entry->mirror_of) {
        if (!entry->mirror_of->archive ||
            entry->mirror_of->archive[0] == '\0' ||
            !xmp_uid_valid(entry->mirror_of->uid)) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }

    sqlite3_stmt *stmt = impl->stmt_ts_max;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, archive), err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc == SQLITE_DONE ? SQLITE_ERROR : rc);
    }
    int64_t max_ts = sqlite3_column_int64(stmt, 0);
    xmp_stmt_reset(stmt);
    int64_t ts_eff = entry->ts > max_ts ? entry->ts : max_ts;

    xmp_order_key key;
    memset(&key, 0, sizeof(key));
    bool text_order = impl->order_kind == XMP_SQLITE_ORDER_TEXT;
    if (text_order) {
        status = xmp_sqlite_alloc_order(impl, &key, err);
        if (status != XMP_OK) {
            return status;
        }
    }

    stmt = impl->stmt_insert_message;
    xmp_stmt_reset(stmt);
    const char *kind =
        entry->kind == XMP_KIND_GROUPCHAT ? "groupchat" : "chat";
    int base = text_order ? 1 : 0;
    if (text_order) {
        xmp_sqlite_bind_order(stmt, 1, &key, impl->order_kind);
    }
    status = bind_rc(stmt, xmp_bind_text(stmt, base + 1, uid), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, base + 2, archive), err);
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt, sqlite3_bind_int64(stmt, base + 3, ts_eff), err);
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, base + 4, entry->with_jid),
                         err);
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, base + 5, kind), err);
    }
    if (status == XMP_OK) {
        if (entry->body) {
            status =
                bind_rc(stmt, xmp_bind_text(stmt, base + 6, entry->body), err);
        } else {
            status = bind_rc(stmt, sqlite3_bind_null(stmt, base + 6), err);
        }
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt,
                         xmp_bind_blob(stmt, base + 7, entry->stanza.data,
                                       entry->stanza.len),
                         err);
    }
    if (status == XMP_OK) {
        if (entry->mirror_of) {
            status = bind_rc(
                stmt, xmp_bind_text(stmt, base + 8, entry->mirror_of->archive),
                err);
            if (status == XMP_OK) {
                status = bind_rc(
                    stmt,
                    xmp_bind_text(stmt, base + 9, entry->mirror_of->uid), err);
            }
        } else {
            status = bind_rc(stmt, sqlite3_bind_null(stmt, base + 8), err);
            if (status == XMP_OK) {
                status = bind_rc(stmt, sqlite3_bind_null(stmt, base + 9), err);
            }
        }
    }
    if (status != XMP_OK) {
        return status;
    }

    rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    int changes = sqlite3_changes(state->db);
    xmp_stmt_reset(stmt);

    if (changes == 1) {
        out->stored = true;
        out->ts = ts_eff;
        return XMP_OK;
    }

    stmt = impl->stmt_uid_lookup;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, uid), err);
    if (status != XMP_OK) {
        return status;
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc == SQLITE_DONE ? SQLITE_ERROR : rc);
    }
    const unsigned char *stored_archive = sqlite3_column_text(stmt, 0);
    int64_t stored_ts = sqlite3_column_int64(stmt, 1);
    bool have_archive = stored_archive != NULL;
    bool same_archive =
        have_archive && strcmp((const char *)stored_archive, archive) == 0;
    xmp_stmt_reset(stmt);
    if (!have_archive) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    if (!same_archive) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    out->stored = false;
    out->ts = stored_ts;
    return XMP_OK;
}

xmp_status xmp_sqlite_exists(xmp_txn *tx, const char *archive, const char *uid,
                             bool *exists, xmp_error *err)
{
    if (exists) {
        *exists = false;
    }
    if (!tx || !tx->impl || !exists || !archive || archive[0] == '\0' ||
        !xmp_uid_valid(uid)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
    if (!state || !state->db || !state->owner) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    sqlite3_stmt *write_stmt = impl ? impl->stmt_exists : NULL;
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status =
        acquire_stmt(state, write_stmt, SQL_EXISTS, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = xmp_bind_text(stmt, 1, archive);
    if (rc == SQLITE_OK) {
        rc = xmp_bind_text(stmt, 2, uid);
    }
    if (rc != SQLITE_OK) {
        release_stmt(stmt, owned);
        return xmp_sqlite_map_rc(err, rc);
    }
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *exists = true;
        status = XMP_OK;
    } else if (rc == SQLITE_DONE) {
        *exists = false;
        status = XMP_OK;
    } else {
        status = xmp_sqlite_map_rc(err, rc);
    }
    release_stmt(stmt, owned);
    if (status != XMP_OK) {
        *exists = false;
    }
    return status;
}

xmp_status xmp_sqlite_redact(xmp_txn *tx, const char *archive, const char *uid,
                             bool *redacted, xmp_error *err)
{
    if (redacted) {
        *redacted = false;
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!redacted || !archive || archive[0] == '\0' ||
        !xmp_uid_valid(uid)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db || !impl->stmt_redact ||
        !impl->stmt_exists) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }

    sqlite3_stmt *stmt = impl->stmt_redact;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, archive), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, 2, uid), err);
    }
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    xmp_stmt_reset(stmt);

    stmt = impl->stmt_exists;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, archive), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, 2, uid), err);
    }
    if (status != XMP_OK) {
        return status;
    }
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *redacted = true;
        status = XMP_OK;
    } else if (rc == SQLITE_DONE) {
        *redacted = false;
        status = XMP_OK;
    } else {
        status = xmp_sqlite_map_rc(err, rc);
    }
    xmp_stmt_reset(stmt);
    if (status != XMP_OK) {
        *redacted = false;
    }
    return status;
}

static xmp_status run_delete_archive(xmp_sqlite_txn *state,
                                     xmp_sqlite_impl *impl,
                                     const char *archive, int64_t *deleted,
                                     xmp_error *err)
{
    sqlite3_stmt *stmt = impl->stmt_delete_archive;
    if (!stmt) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    xmp_stmt_reset(stmt);
    xmp_status status =
        bind_rc(stmt, xmp_bind_text(stmt, 1, archive), err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    xmp_stmt_reset(stmt);
    *deleted = (int64_t)sqlite3_changes(state->db);
    return XMP_OK;
}

xmp_status xmp_sqlite_trim(xmp_txn *tx, const char *archive,
                           int64_t keep_since, int64_t *deleted,
                           xmp_error *err)
{
    if (deleted) {
        *deleted = 0;
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!deleted || !archive || archive[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_trim_boundary || !impl->stmt_trim_prefix ||
        !impl->stmt_delete_archive) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }

    sqlite3_stmt *stmt = impl->stmt_trim_boundary;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, archive), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, sqlite3_bind_int64(stmt, 2, keep_since), err);
    }
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc == SQLITE_DONE ? SQLITE_ERROR : rc);
    }
    bool has_boundary = sqlite3_column_type(stmt, 0) != SQLITE_NULL;
    xmp_order_key boundary;
    memset(&boundary, 0, sizeof(boundary));
    if (has_boundary) {
        xmp_sqlite_column_order(stmt, 0, impl->order_kind, &boundary);
    }
    xmp_stmt_reset(stmt);

    if (!has_boundary) {
        return run_delete_archive(state, impl, archive, deleted, err);
    }

    stmt = impl->stmt_trim_prefix;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, archive), err);
    if (status == XMP_OK) {
        xmp_sqlite_bind_order(stmt, 2, &boundary, impl->order_kind);
    }
    if (status != XMP_OK) {
        return status;
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    xmp_stmt_reset(stmt);
    *deleted = (int64_t)sqlite3_changes(state->db);
    return XMP_OK;
}

xmp_status xmp_sqlite_purge_archive(xmp_txn *tx, const char *archive,
                                    int64_t *deleted, xmp_error *err)
{
    if (deleted) {
        *deleted = 0;
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!deleted || !archive || archive[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_delete_archive) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    return run_delete_archive(state, impl, archive, deleted, err);
}

static xmp_status read_bound(xmp_sqlite_txn *state, sqlite3_stmt *write_stmt,
                             const char *sql, const char *archive,
                             char uid_out[XMP_UID_BUF], int64_t *ts_out,
                             bool *has_row, xmp_error *err)
{
    *has_row = false;
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status =
        acquire_stmt(state, write_stmt, sql, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = xmp_bind_text(stmt, 1, archive);
    if (rc != SQLITE_OK) {
        release_stmt(stmt, owned);
        return xmp_sqlite_map_rc(err, rc);
    }
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const unsigned char *text = sqlite3_column_text(stmt, 0);
        int bytes = sqlite3_column_bytes(stmt, 0);
        if (!text || bytes != XMP_UID_LEN) {
            release_stmt(stmt, owned);
            return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
        }
        memcpy(uid_out, text, XMP_UID_LEN);
        uid_out[XMP_UID_LEN] = '\0';
        *ts_out = sqlite3_column_int64(stmt, 1);
        *has_row = true;
        status = XMP_OK;
    } else if (rc == SQLITE_DONE) {
        status = XMP_OK;
    } else {
        status = xmp_sqlite_map_rc(err, rc);
    }
    release_stmt(stmt, owned);
    return status;
}

xmp_status xmp_sqlite_bounds(xmp_txn *tx, const char *archive,
                             xmp_archive_bounds *out, bool *has_bounds,
                             xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (has_bounds) {
        *has_bounds = false;
    }
    if (!tx || !tx->impl || !out || !has_bounds || !archive ||
        archive[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
    if (!state || !state->db || !state->owner) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl) {
        return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
    }

    xmp_archive_bounds result;
    memset(&result, 0, sizeof(result));
    bool have_first = false;
    bool have_last = false;
    xmp_status status =
        read_bound(state, impl->stmt_bounds_first, SQL_BOUNDS_FIRST, archive,
                   result.first_uid, &result.first_ts, &have_first, err);
    if (status != XMP_OK || !have_first) {
        return status;
    }
    status = read_bound(state, impl->stmt_bounds_last, SQL_BOUNDS_LAST,
                        archive, result.last_uid, &result.last_ts,
                        &have_last, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!have_last) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    *out = result;
    *has_bounds = true;
    return XMP_OK;
}

static xmp_status resolve_seq(xmp_sqlite_txn *state, xmp_sqlite_impl *impl,
                              const char *archive, const char *uid,
                              xmp_order_key *seq_out,
                              xmp_not_found_kind kind, xmp_error *err)
{
    sqlite3_stmt *write_stmt = impl ? impl->stmt_select_seq : NULL;
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status =
        acquire_stmt(state, write_stmt, SQL_SELECT_SEQ, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = xmp_bind_text(stmt, 1, archive);
    if (rc == SQLITE_OK) {
        rc = xmp_bind_text(stmt, 2, uid);
    }
    if (rc != SQLITE_OK) {
        release_stmt(stmt, owned);
        return xmp_sqlite_map_rc(err, rc);
    }
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        xmp_sqlite_column_order(
            stmt, 0,
            impl ? impl->order_kind : XMP_SQLITE_ORDER_INT, seq_out);
        status = XMP_OK;
    } else if (rc == SQLITE_DONE) {
        xmp_err_not_found(err, kind, uid);
        status = XMP_NOT_FOUND;
    } else {
        status = xmp_sqlite_map_rc(err, rc);
    }
    release_stmt(stmt, owned);
    return status;
}

static xmp_status build_dynamic_page_sql(size_t id_count, bool descending,
                                         char **sql_out, int *limit_index,
                                         xmp_error *err)
{
    *sql_out = NULL;
    if (id_count > (size_t)INT_MAX - 12) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    size_t total_index = 10 + id_count;
    char index_buf[32];
    int written = snprintf(index_buf, sizeof(index_buf), "%zu", total_index);
    if (written < 0 || (size_t)written >= sizeof(index_buf)) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    const char *order =
        descending ? "ORDER BY seq DESC LIMIT ?" : "ORDER BY seq ASC LIMIT ?";
    static const char in_prefix[] = "  AND seq IN (";
    static const char in_suffix[] = ")\n";
    size_t base_len = strlen(SQL_PAGE_SELECT);
    size_t prefix_len = sizeof(in_prefix) - 1;
    size_t suffix_len = sizeof(in_suffix) - 1;
    size_t order_len = strlen(order);
    size_t digits_len = (size_t)written;
    size_t fixed =
        base_len + prefix_len + suffix_len + order_len + digits_len + 1;
    if (id_count > (SIZE_MAX - fixed) / 2) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    size_t list_len = id_count * 2 - 1;
    char *sql = malloc(fixed + list_len);
    if (!sql) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    char *p = sql;
    memcpy(p, SQL_PAGE_SELECT, base_len);
    p += base_len;
    memcpy(p, in_prefix, prefix_len);
    p += prefix_len;
    for (size_t i = 0; i < id_count; i++) {
        if (i != 0) {
            *p++ = ',';
        }
        *p++ = '?';
    }
    memcpy(p, in_suffix, suffix_len);
    p += suffix_len;
    memcpy(p, order, order_len);
    p += order_len;
    memcpy(p, index_buf, digits_len);
    p += digits_len;
    *p = '\0';
    *sql_out = sql;
    *limit_index = (int)total_index;
    return XMP_OK;
}

static xmp_status dup_text_column(sqlite3_stmt *stmt, int col, bool required,
                                  char **out, xmp_error *err)
{
    *out = NULL;
    if (sqlite3_column_type(stmt, col) == SQLITE_NULL) {
        if (required) {
            return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
        }
        return XMP_OK;
    }
    const unsigned char *text = sqlite3_column_text(stmt, col);
    int bytes = sqlite3_column_bytes(stmt, col);
    if (!text || bytes < 0) {
        return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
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

static xmp_status bind_int_or_null(sqlite3_stmt *stmt, int idx, bool present,
                                   int64_t value, xmp_error *err)
{
    int rc = present ? sqlite3_bind_int64(stmt, idx, value)
                     : sqlite3_bind_null(stmt, idx);
    return bind_rc(stmt, rc, err);
}

xmp_status xmp_sqlite_page(xmp_txn *tx, const char *archive,
                           const xmp_archive_query *q, xmp_archive_page *out,
                           xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !tx->impl || !out || !archive || archive[0] == '\0' || !q ||
        q->limit < 1) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if ((q->rsm_after && q->rsm_before) ||
        (q->rsm_before && q->rsm_last_page)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if ((q->rsm_after && !xmp_uid_valid(q->rsm_after)) ||
        (q->rsm_before && !xmp_uid_valid(q->rsm_before)) ||
        (q->filter_after_id && !xmp_uid_valid(q->filter_after_id)) ||
        (q->filter_before_id && !xmp_uid_valid(q->filter_before_id))) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (q->filter_id_count > 0) {
        if (!q->filter_ids) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < q->filter_id_count; i++) {
            if (!xmp_uid_valid(q->filter_ids[i])) {
                xmp_err_set(err, XMP_INVALID_ARGUMENT);
                return XMP_INVALID_ARGUMENT;
            }
        }
    }
    xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
    if (!state || !state->db || !state->owner) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl) {
        return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
    }

    xmp_status status = XMP_OK;
    bool has_sa = q->rsm_after != NULL;
    bool has_sb = q->rsm_before != NULL;
    bool has_fa = q->filter_after_id != NULL;
    bool has_fb = q->filter_before_id != NULL;
    xmp_order_key sa;
    xmp_order_key sb;
    xmp_order_key fa;
    xmp_order_key fb;
    memset(&sa, 0, sizeof(sa));
    memset(&sb, 0, sizeof(sb));
    memset(&fa, 0, sizeof(fa));
    memset(&fb, 0, sizeof(fb));
    if (has_sa) {
        status = resolve_seq(state, impl, archive, q->rsm_after, &sa,
                             XMP_NF_CURSOR, err);
        if (status != XMP_OK) {
            return status;
        }
    }
    if (has_sb) {
        status = resolve_seq(state, impl, archive, q->rsm_before, &sb,
                             XMP_NF_CURSOR, err);
        if (status != XMP_OK) {
            return status;
        }
    }
    if (has_fa) {
        status = resolve_seq(state, impl, archive, q->filter_after_id, &fa,
                             XMP_NF_FILTER, err);
        if (status != XMP_OK) {
            return status;
        }
    }
    if (has_fb) {
        status = resolve_seq(state, impl, archive, q->filter_before_id, &fb,
                             XMP_NF_FILTER, err);
        if (status != XMP_OK) {
            return status;
        }
    }
    size_t id_count = q->filter_id_count;
    xmp_order_key *id_seqs = NULL;
    if (id_count > 0) {
        if (id_count > SIZE_MAX / sizeof(*id_seqs)) {
            xmp_err_no_memory(err);
            return XMP_NO_MEMORY;
        }
        id_seqs = malloc(id_count * sizeof(*id_seqs));
        if (!id_seqs) {
            xmp_err_no_memory(err);
            return XMP_NO_MEMORY;
        }
        for (size_t i = 0; i < id_count; i++) {
            status = resolve_seq(state, impl, archive, q->filter_ids[i],
                                 &id_seqs[i], XMP_NF_FILTER, err);
            if (status != XMP_OK) {
                free(id_seqs);
                return status;
            }
        }
    }

    bool descending = has_sb || q->rsm_last_page;
    size_t lim = q->limit > XMP_MAX_PAGE ? XMP_MAX_PAGE : q->limit;
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    char *dyn_sql = NULL;
    int limit_index = 10;
    if (id_count > 0) {
        status = build_dynamic_page_sql(id_count, descending, &dyn_sql,
                                        &limit_index, err);
        if (status != XMP_OK) {
            goto cleanup;
        }
        int rc = sqlite3_prepare_v2(state->db, dyn_sql, -1, &stmt, NULL);
        if (rc != SQLITE_OK) {
            sqlite3_finalize(stmt);
            stmt = NULL;
            status = xmp_sqlite_map_rc(err, rc);
            goto cleanup;
        }
        owned = true;
    } else {
        sqlite3_stmt *write_stmt = NULL;
        if (state->is_write) {
            write_stmt =
                descending ? impl->stmt_page_desc : impl->stmt_page_asc;
        }
        const char *sql = descending ? SQL_PAGE_DESC : SQL_PAGE_ASC;
        status = acquire_stmt(state, write_stmt, sql, &stmt, &owned, err);
        if (status != XMP_OK) {
            goto cleanup;
        }
    }

    status = bind_rc(stmt, xmp_bind_text(stmt, 1, archive), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, 2, q->with_jid), err);
    }
    if (status == XMP_OK) {
        status = bind_int_or_null(stmt, 3, q->has_start, q->start, err);
    }
    if (status == XMP_OK) {
        status = bind_int_or_null(stmt, 4, q->has_end, q->end, err);
    }
    if (status == XMP_OK) {
        int exclude = q->include_groupchat == XMP_GC_EXCLUDE ? 1 : 0;
        status = bind_rc(stmt, sqlite3_bind_int(stmt, 5, exclude), err);
    }
    if (status == XMP_OK) {
        xmp_sqlite_bind_order_or_null(stmt, 6, has_fa, &fa,
                                      impl->order_kind);
        xmp_sqlite_bind_order_or_null(stmt, 7, has_fb, &fb,
                                      impl->order_kind);
        xmp_sqlite_bind_order_or_null(stmt, 8, has_sa, &sa,
                                      impl->order_kind);
        xmp_sqlite_bind_order_or_null(stmt, 9, has_sb, &sb,
                                      impl->order_kind);
    }
    for (size_t i = 0; status == XMP_OK && i < id_count; i++) {
        xmp_sqlite_bind_order(stmt, 10 + (int)i, &id_seqs[i],
                              impl->order_kind);
    }
    if (status == XMP_OK) {
        status = bind_rc(
            stmt, sqlite3_bind_int64(stmt, limit_index, (int64_t)(lim + 1)),
            err);
    }
    if (status != XMP_OK) {
        goto cleanup;
    }

    bool has_more = false;
    for (;;) {
        int rc = sqlite3_step(stmt);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            status = xmp_sqlite_map_rc(err, rc);
            goto cleanup;
        }
        if (out->count >= lim) {
            has_more = true;
            break;
        }
        if (!out->items) {
            out->items = calloc(lim, sizeof(*out->items));
            if (!out->items) {
                xmp_err_no_memory(err);
                status = XMP_NO_MEMORY;
                goto cleanup;
            }
        }
        size_t idx = out->count;
        xmp_archived_message *item = &out->items[idx];
        out->count = idx + 1;

        const unsigned char *uid_text = sqlite3_column_text(stmt, 0);
        int uid_bytes = sqlite3_column_bytes(stmt, 0);
        if (!uid_text || uid_bytes != XMP_UID_LEN) {
            status = xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
            goto cleanup;
        }
        memcpy(item->uid, uid_text, XMP_UID_LEN);
        item->uid[XMP_UID_LEN] = '\0';
        item->ts = sqlite3_column_int64(stmt, 1);
        status = dup_text_column(stmt, 2, true, &item->with_jid, err);
        if (status != XMP_OK) {
            goto cleanup;
        }
        status = dup_text_column(stmt, 3, false, &item->body, err);
        if (status != XMP_OK) {
            goto cleanup;
        }
        if (sqlite3_column_type(stmt, 4) != SQLITE_NULL) {
            const void *blob = sqlite3_column_blob(stmt, 4);
            int blob_bytes = sqlite3_column_bytes(stmt, 4);
            if (blob_bytes < 0 || (!blob && blob_bytes > 0)) {
                status = xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
                goto cleanup;
            }
            if (blob) {
                void *copy = xmp_memdup(blob, (size_t)blob_bytes);
                if (!copy) {
                    xmp_err_no_memory(err);
                    status = XMP_NO_MEMORY;
                    goto cleanup;
                }
                item->stanza.data = copy;
                item->stanza.len = (size_t)blob_bytes;
            }
        }
    }

    if (descending && out->count > 1) {
        for (size_t i = 0, j = out->count; i + 1 < j; i++, j--) {
            xmp_archived_message tmp = out->items[i];
            out->items[i] = out->items[j - 1];
            out->items[j - 1] = tmp;
        }
    }
    out->complete = !has_more;
    out->has_items = out->count > 0;
    if (out->count > 0) {
        memcpy(out->first_uid, out->items[0].uid, XMP_UID_BUF);
        memcpy(out->last_uid, out->items[out->count - 1].uid, XMP_UID_BUF);
    }
    status = XMP_OK;

cleanup:
    release_stmt(stmt, owned);
    free(dyn_sql);
    free(id_seqs);
    if (status != XMP_OK) {
        xmp_archive_page_free(out);
    }
    return status;
}
