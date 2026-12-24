#include "xmp_sqlite_internal.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>

#define SQL_TS_MAX                                                             \
    "SELECT COALESCE(MAX(ts), 0) FROM messages WHERE archive = ?1"
#define SQL_INSERT_MESSAGE                                                     \
    "INSERT INTO messages (uid, archive, ts, with_jid, kind, body, stanza, "   \
    "origin_archive, origin_uid) "                                             \
    "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9) "                             \
    "ON CONFLICT(uid) DO NOTHING"
#define SQL_UID_LOOKUP "SELECT archive, ts FROM messages WHERE uid = ?1"
#define SQL_EXISTS                                                             \
    "SELECT 1 FROM messages WHERE archive = ?1 AND uid = ?2 LIMIT 1"
#define SQL_BOUNDS_FIRST                                                       \
    "SELECT uid, ts FROM messages WHERE archive = ?1 ORDER BY seq ASC LIMIT 1"
#define SQL_BOUNDS_LAST                                                        \
    "SELECT uid, ts FROM messages WHERE archive = ?1 ORDER BY seq DESC LIMIT 1"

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
    status = prepare_one(impl->write_db, SQL_INSERT_MESSAGE,
                         &impl->stmt_insert_message, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one(impl->write_db, SQL_UID_LOOKUP,
                         &impl->stmt_uid_lookup, err);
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
    sqlite3_finalize(impl->stmt_exists);
    impl->stmt_exists = NULL;
    sqlite3_finalize(impl->stmt_bounds_first);
    impl->stmt_bounds_first = NULL;
    sqlite3_finalize(impl->stmt_bounds_last);
    impl->stmt_bounds_last = NULL;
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

    stmt = impl->stmt_insert_message;
    xmp_stmt_reset(stmt);
    const char *kind =
        entry->kind == XMP_KIND_GROUPCHAT ? "groupchat" : "chat";
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, uid), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, 2, archive), err);
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt, sqlite3_bind_int64(stmt, 3, ts_eff), err);
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, 4, entry->with_jid), err);
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, 5, kind), err);
    }
    if (status == XMP_OK) {
        if (entry->body) {
            status = bind_rc(stmt, xmp_bind_text(stmt, 6, entry->body), err);
        } else {
            status = bind_rc(stmt, sqlite3_bind_null(stmt, 6), err);
        }
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt,
                         xmp_bind_blob(stmt, 7, entry->stanza.data,
                                       entry->stanza.len),
                         err);
    }
    if (status == XMP_OK) {
        if (entry->mirror_of) {
            status = bind_rc(
                stmt, xmp_bind_text(stmt, 8, entry->mirror_of->archive), err);
            if (status == XMP_OK) {
                status = bind_rc(
                    stmt, xmp_bind_text(stmt, 9, entry->mirror_of->uid), err);
            }
        } else {
            status = bind_rc(stmt, sqlite3_bind_null(stmt, 8), err);
            if (status == XMP_OK) {
                status = bind_rc(stmt, sqlite3_bind_null(stmt, 9), err);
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
