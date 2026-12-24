#include "xmp_sqlite_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SQL_ROOM_COLUMNS                                                       \
    "jid, generation, state, subject, subject_changed_ts, created_ts, "       \
    "config_deadline_ts"
#define SQL_ROOM_SELECT "SELECT " SQL_ROOM_COLUMNS " FROM rooms WHERE jid = ?1"
#define SQL_ROOM_LIST_ALL                                                      \
    "SELECT " SQL_ROOM_COLUMNS " FROM rooms ORDER BY jid"
#define SQL_ROOM_LIST_STATE                                                    \
    "SELECT " SQL_ROOM_COLUMNS " FROM rooms WHERE state = ?1 ORDER BY jid"
#define SQL_ROOM_INSERT                                                        \
    "INSERT INTO rooms (jid, generation, state, created_ts, "                  \
    "config_deadline_ts) VALUES (?1, ?2, 'locked', ?3, ?4) "                   \
    "ON CONFLICT(jid) DO NOTHING"
#define SQL_ROOM_GEN_SELECT                                                    \
    "SELECT generation FROM room_generations WHERE jid = ?1"
#define SQL_ROOM_GEN_UPSERT                                                    \
    "INSERT INTO room_generations (jid, generation) VALUES (?1, ?2) "          \
    "ON CONFLICT(jid) DO UPDATE SET generation = excluded.generation"
#define SQL_ROOM_OWNER_INSERT                                                  \
    "INSERT INTO room_affiliations (room, jid, affiliation, reserved_nick) "   \
    "VALUES (?1, ?2, 'owner', NULL)"
#define SQL_ROOM_STATE_SELECT "SELECT state FROM rooms WHERE jid = ?1"
#define SQL_ROOM_EXISTS "SELECT 1 FROM rooms WHERE jid = ?1 LIMIT 1"
#define SQL_ROOM_ACTIVATE                                                      \
    "UPDATE rooms SET state = 'active', config_deadline_ts = NULL "            \
    "WHERE jid = ?1 AND state = 'locked'"
#define SQL_ROOM_CONFIG_DELETE "DELETE FROM room_config WHERE room = ?1"
#define SQL_ROOM_CONFIG_INSERT                                                 \
    "INSERT INTO room_config (room, var, value) VALUES (?1, ?2, ?3)"
#define SQL_ROOM_CONFIG_LIST                                                   \
    "SELECT var, value FROM room_config WHERE room = ?1 ORDER BY var"
#define SQL_ROOM_SUBJECT_SELECT "SELECT subject FROM rooms WHERE jid = ?1"
#define SQL_ROOM_SUBJECT_UPDATE                                                \
    "UPDATE rooms SET subject = ?2, subject_changed_ts = ?3 WHERE jid = ?1"
#define SQL_ROOM_EXPIRE_LIST                                                   \
    "SELECT jid FROM rooms WHERE state = 'locked' "                            \
    "AND config_deadline_ts IS NOT NULL AND config_deadline_ts <= ?1 "         \
    "ORDER BY jid"
#define SQL_ROOM_EXPIRE_DELETE                                                 \
    "DELETE FROM rooms WHERE jid = ?1 AND state = 'locked' "                   \
    "AND config_deadline_ts IS NOT NULL AND config_deadline_ts <= ?2"
#define SQL_ROOM_DESTROY "DELETE FROM rooms WHERE jid = ?1"

static xmp_status prepare_one_room(sqlite3 *db, const char *sql,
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

xmp_status xmp_sqlite_prepare_room(xmp_sqlite_impl *impl, xmp_error *err)
{
    if (!impl || !impl->write_db) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_status status;
    status = prepare_one_room(impl->write_db, SQL_ROOM_INSERT,
                              &impl->stmt_room_insert, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_GEN_SELECT,
                              &impl->stmt_room_gen_select, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_GEN_UPSERT,
                              &impl->stmt_room_gen_upsert, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_OWNER_INSERT,
                              &impl->stmt_room_owner_insert, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_SELECT,
                              &impl->stmt_room_select, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_LIST_ALL,
                              &impl->stmt_room_list_all, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_LIST_STATE,
                              &impl->stmt_room_list_state, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_STATE_SELECT,
                              &impl->stmt_room_state_select, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_EXISTS,
                              &impl->stmt_room_exists, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_ACTIVATE,
                              &impl->stmt_room_activate, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_CONFIG_DELETE,
                              &impl->stmt_room_config_delete, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_CONFIG_INSERT,
                              &impl->stmt_room_config_insert, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_CONFIG_LIST,
                              &impl->stmt_room_config_list, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_SUBJECT_SELECT,
                              &impl->stmt_room_subject_select, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_SUBJECT_UPDATE,
                              &impl->stmt_room_subject_update, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_EXPIRE_LIST,
                              &impl->stmt_room_expire_list, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_EXPIRE_DELETE,
                              &impl->stmt_room_expire_delete, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_room(impl->write_db, SQL_ROOM_DESTROY,
                              &impl->stmt_room_destroy, err);
    if (status != XMP_OK) {
        goto fail;
    }
    return XMP_OK;
fail:
    xmp_sqlite_finalize_room(impl);
    return status;
}

void xmp_sqlite_finalize_room(xmp_sqlite_impl *impl)
{
    if (!impl) {
        return;
    }
    sqlite3_finalize(impl->stmt_room_insert);
    impl->stmt_room_insert = NULL;
    sqlite3_finalize(impl->stmt_room_gen_select);
    impl->stmt_room_gen_select = NULL;
    sqlite3_finalize(impl->stmt_room_gen_upsert);
    impl->stmt_room_gen_upsert = NULL;
    sqlite3_finalize(impl->stmt_room_owner_insert);
    impl->stmt_room_owner_insert = NULL;
    sqlite3_finalize(impl->stmt_room_select);
    impl->stmt_room_select = NULL;
    sqlite3_finalize(impl->stmt_room_list_all);
    impl->stmt_room_list_all = NULL;
    sqlite3_finalize(impl->stmt_room_list_state);
    impl->stmt_room_list_state = NULL;
    sqlite3_finalize(impl->stmt_room_state_select);
    impl->stmt_room_state_select = NULL;
    sqlite3_finalize(impl->stmt_room_exists);
    impl->stmt_room_exists = NULL;
    sqlite3_finalize(impl->stmt_room_activate);
    impl->stmt_room_activate = NULL;
    sqlite3_finalize(impl->stmt_room_config_delete);
    impl->stmt_room_config_delete = NULL;
    sqlite3_finalize(impl->stmt_room_config_insert);
    impl->stmt_room_config_insert = NULL;
    sqlite3_finalize(impl->stmt_room_config_list);
    impl->stmt_room_config_list = NULL;
    sqlite3_finalize(impl->stmt_room_subject_select);
    impl->stmt_room_subject_select = NULL;
    sqlite3_finalize(impl->stmt_room_subject_update);
    impl->stmt_room_subject_update = NULL;
    sqlite3_finalize(impl->stmt_room_expire_list);
    impl->stmt_room_expire_list = NULL;
    sqlite3_finalize(impl->stmt_room_expire_delete);
    impl->stmt_room_expire_delete = NULL;
    sqlite3_finalize(impl->stmt_room_destroy);
    impl->stmt_room_destroy = NULL;
}

static xmp_status bind_rc(sqlite3_stmt *stmt, int rc, xmp_error *err)
{
    if (rc == SQLITE_OK) {
        return XMP_OK;
    }
    xmp_stmt_reset(stmt);
    return xmp_sqlite_map_rc(err, rc);
}

static xmp_status acquire_room_stmt(xmp_sqlite_txn *state,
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

static void release_room_stmt(sqlite3_stmt *stmt, bool owned)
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
    if (bytes < 0 || (!text && bytes != 0)) {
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

static xmp_status read_room_row(sqlite3_stmt *stmt, xmp_room *out,
                                xmp_error *err)
{
    memset(out, 0, sizeof(*out));
    xmp_status status = dup_text_column(stmt, 0, true, &out->jid, err);
    if (status != XMP_OK) {
        goto fail;
    }
    int64_t generation = sqlite3_column_int64(stmt, 1);
    if (sqlite3_column_type(stmt, 1) == SQLITE_NULL || generation < 1) {
        status = xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
        goto fail;
    }
    if (sqlite3_column_type(stmt, 2) == SQLITE_NULL) {
        status = xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
        goto fail;
    }
    const unsigned char *state_text = sqlite3_column_text(stmt, 2);
    int state_bytes = sqlite3_column_bytes(stmt, 2);
    if (!state_text) {
        status = xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
        goto fail;
    }
    if (state_bytes == 6 && memcmp(state_text, "locked", 6) == 0) {
        out->state = XMP_ROOM_LOCKED;
    } else if (state_bytes == 6 && memcmp(state_text, "active", 6) == 0) {
        out->state = XMP_ROOM_ACTIVE;
    } else {
        status = xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
        goto fail;
    }
    size_t archive_size = strlen(out->jid) + 1 + 20 + 1;
    out->archive = malloc(archive_size);
    if (!out->archive) {
        xmp_err_no_memory(err);
        status = XMP_NO_MEMORY;
        goto fail;
    }
    snprintf(out->archive, archive_size, "%s#%lld", out->jid,
             (long long)generation);
    status = dup_text_column(stmt, 3, false, &out->subject, err);
    if (status != XMP_OK) {
        goto fail;
    }
    if (sqlite3_column_type(stmt, 4) != SQLITE_NULL) {
        out->has_subject_changed_ts = true;
        out->subject_changed_ts = sqlite3_column_int64(stmt, 4);
    }
    out->created_ts = sqlite3_column_int64(stmt, 5);
    if (sqlite3_column_type(stmt, 6) != SQLITE_NULL) {
        out->has_config_deadline_ts = true;
        out->config_deadline_ts = sqlite3_column_int64(stmt, 6);
    }
    return XMP_OK;
fail:
    xmp_room_free(out);
    return status;
}

xmp_status xmp_sqlite_room_load(xmp_sqlite_impl *impl, xmp_sqlite_txn *tx,
                                const char *jid, xmp_room *out, bool *found,
                                xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (found) {
        *found = false;
    }
    if (!impl || !tx || !tx->db || !jid || jid[0] == '\0' || !out ||
        !found) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status =
        acquire_room_stmt(tx, tx->is_write ? impl->stmt_room_select : NULL,
                          SQL_ROOM_SELECT, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = xmp_bind_text(stmt, 1, jid);
    if (rc != SQLITE_OK) {
        release_room_stmt(stmt, owned);
        return xmp_sqlite_map_rc(err, rc);
    }
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        status = read_room_row(stmt, out, err);
        if (status == XMP_OK) {
            *found = true;
        }
    } else if (rc == SQLITE_DONE) {
        status = XMP_OK;
    } else {
        status = xmp_sqlite_map_rc(err, rc);
    }
    release_room_stmt(stmt, owned);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
        *found = false;
    }
    return status;
}

xmp_status xmp_sqlite_room_exists(xmp_sqlite_txn *tx, const char *jid,
                                  bool *exists, xmp_error *err)
{
    if (exists) {
        *exists = false;
    }
    if (!tx || !tx->db || !tx->owner || !jid || jid[0] == '\0' || !exists) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)tx->owner->impl;
    if (!impl) {
        return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status =
        acquire_room_stmt(tx, tx->is_write ? impl->stmt_room_exists : NULL,
                          SQL_ROOM_EXISTS, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = xmp_bind_text(stmt, 1, jid);
    if (rc != SQLITE_OK) {
        release_room_stmt(stmt, owned);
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
    release_room_stmt(stmt, owned);
    if (status != XMP_OK) {
        *exists = false;
    }
    return status;
}

xmp_status xmp_sqlite_room_claim(xmp_txn *tx, const char *jid,
                                 const char *owner, int64_t now,
                                 int64_t timeout_ms, xmp_room *out,
                                 bool *created, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (created) {
        *created = false;
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!out || !created || !jid || jid[0] == '\0' || !owner ||
        owner[0] == '\0' || timeout_ms < 0 ||
        now > INT64_MAX - timeout_ms) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db || !impl->stmt_room_insert ||
        !impl->stmt_room_gen_select || !impl->stmt_room_gen_upsert ||
        !impl->stmt_room_owner_insert || !impl->stmt_room_select) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }

    status = xmp_sqlite_sp_begin(state->db, err);
    if (status != XMP_OK) {
        return status;
    }
    int64_t next = 1;
    sqlite3_stmt *stmt = impl->stmt_room_gen_select;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
    if (status == XMP_OK) {
        int rc = sqlite3_step(stmt);
        if (rc == SQLITE_ROW) {
            int64_t prev = sqlite3_column_int64(stmt, 0);
            if (prev < 0 || prev == INT64_MAX) {
                status = xmp_sqlite_fail(impl, err, XMP_INVALID_ARGUMENT);
            } else {
                next = prev + 1;
            }
        } else if (rc == SQLITE_DONE) {
            next = 1;
        } else {
            status = xmp_sqlite_map_rc(err, rc);
        }
    }
    xmp_stmt_reset(stmt);
    if (status != XMP_OK) {
        goto rollback;
    }

    int64_t deadline = now + timeout_ms;
    stmt = impl->stmt_room_insert;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, sqlite3_bind_int64(stmt, 2, next), err);
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt, sqlite3_bind_int64(stmt, 3, now), err);
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt, sqlite3_bind_int64(stmt, 4, deadline), err);
    }
    if (status != XMP_OK) {
        goto rollback;
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        status = xmp_sqlite_map_rc(err, rc);
        xmp_stmt_reset(stmt);
        goto rollback;
    }
    bool was_created = sqlite3_changes(state->db) == 1;
    xmp_stmt_reset(stmt);

    if (was_created) {
        stmt = impl->stmt_room_gen_upsert;
        xmp_stmt_reset(stmt);
        status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
        if (status == XMP_OK) {
            status = bind_rc(stmt, sqlite3_bind_int64(stmt, 2, next), err);
        }
        if (status == XMP_OK) {
            rc = sqlite3_step(stmt);
            if (rc != SQLITE_DONE) {
                status = xmp_sqlite_map_rc(err, rc);
            }
        }
        xmp_stmt_reset(stmt);
        if (status != XMP_OK) {
            goto rollback;
        }

        stmt = impl->stmt_room_owner_insert;
        xmp_stmt_reset(stmt);
        status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
        if (status == XMP_OK) {
            status = bind_rc(stmt, xmp_bind_text(stmt, 2, owner), err);
        }
        if (status == XMP_OK) {
            rc = sqlite3_step(stmt);
            if (rc != SQLITE_DONE) {
                status = xmp_sqlite_map_rc(err, rc);
            }
        }
        xmp_stmt_reset(stmt);
        if (status != XMP_OK) {
            goto rollback;
        }
    }

    xmp_room local;
    bool found = false;
    status = xmp_sqlite_room_load(impl, state, jid, &local, &found, err);
    if (status != XMP_OK) {
        goto rollback;
    }
    if (!found) {
        xmp_room_free(&local);
        status = xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
        goto rollback;
    }
    status = xmp_sqlite_sp_commit(state->db, err);
    if (status != XMP_OK) {
        xmp_room_free(&local);
        xmp_sqlite_sp_rollback(state->db);
        return status;
    }
    *out = local;
    *created = was_created;
    return XMP_OK;

rollback:
    xmp_sqlite_sp_rollback(state->db);
    return status;
}

xmp_status xmp_sqlite_room_get(xmp_txn *tx, const char *jid, xmp_room *out,
                               bool *found, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (found) {
        *found = false;
    }
    if (!tx || !tx->impl || !out || !found || !jid || jid[0] == '\0') {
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
    return xmp_sqlite_room_load(impl, state, jid, out, found, err);
}

xmp_status xmp_sqlite_room_list(xmp_txn *tx, bool filter_state,
                                xmp_room_state state, xmp_room_list *out,
                                xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !tx->impl || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (filter_state && state != XMP_ROOM_LOCKED &&
        state != XMP_ROOM_ACTIVE) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_txn *st = xmp_sqlite_tx(tx);
    if (!st || !st->db || !st->owner) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)st->owner->impl;
    if (!impl) {
        return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
    }
    const char *sql = filter_state ? SQL_ROOM_LIST_STATE : SQL_ROOM_LIST_ALL;
    sqlite3_stmt *write_stmt = NULL;
    if (st->is_write) {
        write_stmt = filter_state ? impl->stmt_room_list_state
                                  : impl->stmt_room_list_all;
    }
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status =
        acquire_room_stmt(st, write_stmt, sql, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    if (filter_state) {
        const char *name =
            state == XMP_ROOM_ACTIVE ? "active" : "locked";
        int bc = xmp_bind_text(stmt, 1, name);
        if (bc != SQLITE_OK) {
            release_room_stmt(stmt, owned);
            return xmp_sqlite_map_rc(err, bc);
        }
    }

    xmp_room *items = NULL;
    size_t count = 0;
    size_t cap = 0;
    for (;;) {
        int rc = sqlite3_step(stmt);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            status = xmp_sqlite_map_rc(err, rc);
            goto cleanup;
        }
        if (count == cap) {
            size_t newcap = cap == 0 ? 8 : cap * 2;
            if (newcap < cap ||
                newcap > SIZE_MAX / sizeof(*items)) {
                xmp_err_no_memory(err);
                status = XMP_NO_MEMORY;
                goto cleanup;
            }
            xmp_room *grown = realloc(items, newcap * sizeof(*items));
            if (!grown) {
                xmp_err_no_memory(err);
                status = XMP_NO_MEMORY;
                goto cleanup;
            }
            items = grown;
            cap = newcap;
        }
        status = read_room_row(stmt, &items[count], err);
        if (status != XMP_OK) {
            goto cleanup;
        }
        count++;
    }
    release_room_stmt(stmt, owned);
    out->items = items;
    out->count = count;
    return XMP_OK;

cleanup:
    release_room_stmt(stmt, owned);
    if (items) {
        for (size_t i = 0; i < count; i++) {
            xmp_room_free(&items[i]);
        }
        free(items);
    }
    memset(out, 0, sizeof(*out));
    return status;
}

xmp_status xmp_sqlite_room_get_config(xmp_txn *tx, const char *jid,
                                      xmp_room_fields *out, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !tx->impl || !out || !jid || jid[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_txn *st = xmp_sqlite_tx(tx);
    if (!st || !st->db || !st->owner) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)st->owner->impl;
    if (!impl) {
        return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
    }
    bool exists = false;
    xmp_status status = xmp_sqlite_room_exists(st, jid, &exists, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!exists) {
        xmp_err_not_found(err, XMP_NF_ROOM, jid);
        return XMP_NOT_FOUND;
    }
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    status = acquire_room_stmt(
        st, st->is_write ? impl->stmt_room_config_list : NULL,
        SQL_ROOM_CONFIG_LIST, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = xmp_bind_text(stmt, 1, jid);
    if (rc != SQLITE_OK) {
        release_room_stmt(stmt, owned);
        return xmp_sqlite_map_rc(err, rc);
    }

    xmp_room_fields fields;
    memset(&fields, 0, sizeof(fields));
    size_t cap = 0;
    for (;;) {
        rc = sqlite3_step(stmt);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            status = xmp_sqlite_map_rc(err, rc);
            goto cleanup;
        }
        if (fields.count == cap) {
            size_t newcap = cap == 0 ? 4 : cap * 2;
            if (newcap < cap ||
                newcap > SIZE_MAX / sizeof(*fields.items)) {
                xmp_err_no_memory(err);
                status = XMP_NO_MEMORY;
                goto cleanup;
            }
            xmp_room_field *grown =
                realloc(fields.items, newcap * sizeof(*fields.items));
            if (!grown) {
                xmp_err_no_memory(err);
                status = XMP_NO_MEMORY;
                goto cleanup;
            }
            fields.items = grown;
            cap = newcap;
        }
        xmp_room_field *f = &fields.items[fields.count];
        memset(f, 0, sizeof(*f));
        status = dup_text_column(stmt, 0, true, &f->var, err);
        if (status == XMP_OK) {
            status = dup_text_column(stmt, 1, true, &f->value, err);
        }
        if (status != XMP_OK) {
            free(f->var);
            free(f->value);
            goto cleanup;
        }
        fields.count++;
    }
    release_room_stmt(stmt, owned);
    *out = fields;
    return XMP_OK;

cleanup:
    release_room_stmt(stmt, owned);
    xmp_room_fields_free(&fields);
    memset(out, 0, sizeof(*out));
    return status;
}

static xmp_status validate_room_fields(const xmp_room_field *fields,
                                       size_t field_count, xmp_error *err)
{
    if (field_count > 0 && !fields) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < field_count; i++) {
        const char *var = fields[i].var;
        if (!var || var[0] == '\0' || !fields[i].value) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        if (strcmp(var, "FORM_TYPE") == 0) {
            continue;
        }
        for (size_t j = 0; j < i; j++) {
            const char *prev = fields[j].var;
            if (strcmp(prev, "FORM_TYPE") == 0) {
                continue;
            }
            if (strcmp(prev, var) == 0) {
                xmp_err_set(err, XMP_INVALID_ARGUMENT);
                return XMP_INVALID_ARGUMENT;
            }
        }
    }
    return XMP_OK;
}

static xmp_status fetch_room_state(xmp_sqlite_impl *impl,
                                   xmp_sqlite_txn *state, const char *jid,
                                   bool *found, bool *is_active,
                                   xmp_error *err)
{
    (void)state;
    *found = false;
    *is_active = false;
    sqlite3_stmt *stmt = impl->stmt_room_state_select;
    if (!stmt) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    xmp_stmt_reset(stmt);
    xmp_status status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const unsigned char *text = sqlite3_column_text(stmt, 0);
        int bytes = sqlite3_column_bytes(stmt, 0);
        if (!text) {
            status = xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
        } else if (bytes == 6 && memcmp(text, "locked", 6) == 0) {
            *found = true;
            *is_active = false;
        } else if (bytes == 6 && memcmp(text, "active", 6) == 0) {
            *found = true;
            *is_active = true;
        } else {
            status = xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
        }
    } else if (rc == SQLITE_DONE) {
        status = XMP_OK;
    } else {
        status = xmp_sqlite_map_rc(err, rc);
    }
    xmp_stmt_reset(stmt);
    return status;
}

static xmp_status replace_room_config(xmp_sqlite_impl *impl,
                                      xmp_sqlite_txn *state, const char *jid,
                                      const xmp_room_field *fields,
                                      size_t field_count, xmp_error *err)
{
    if (!impl->stmt_room_config_delete || !impl->stmt_room_config_insert) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = impl->stmt_room_config_delete;
    xmp_stmt_reset(stmt);
    xmp_status status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    xmp_stmt_reset(stmt);

    stmt = impl->stmt_room_config_insert;
    for (size_t i = 0; i < field_count; i++) {
        if (strcmp(fields[i].var, "FORM_TYPE") == 0) {
            continue;
        }
        xmp_stmt_reset(stmt);
        status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
        if (status == XMP_OK) {
            status = bind_rc(stmt, xmp_bind_text(stmt, 2, fields[i].var),
                             err);
        }
        if (status == XMP_OK) {
            status = bind_rc(stmt, xmp_bind_text(stmt, 3, fields[i].value),
                             err);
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
    }
    (void)state;
    return XMP_OK;
}

xmp_status xmp_sqlite_room_set_config(xmp_txn *tx, const char *jid,
                                      const xmp_room_field *fields,
                                      size_t field_count, xmp_room *out,
                                      xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!out || !jid || jid[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    status = validate_room_fields(fields, field_count, err);
    if (status != XMP_OK) {
        return status;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_room_state_select || !impl->stmt_room_activate ||
        !impl->stmt_room_select || !impl->stmt_room_config_delete ||
        !impl->stmt_room_config_insert) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    bool found = false;
    bool is_active = false;
    status = fetch_room_state(impl, state, jid, &found, &is_active, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!found) {
        xmp_err_not_found(err, XMP_NF_ROOM, jid);
        return XMP_NOT_FOUND;
    }
    if (is_active) {
        xmp_err_set(err, XMP_WRONG_STATE);
        return XMP_WRONG_STATE;
    }

    status = xmp_sqlite_sp_begin(state->db, err);
    if (status != XMP_OK) {
        return status;
    }
    sqlite3_stmt *stmt = impl->stmt_room_activate;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
    if (status != XMP_OK) {
        goto rollback;
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        status = xmp_sqlite_map_rc(err, rc);
        xmp_stmt_reset(stmt);
        goto rollback;
    }
    int changes = sqlite3_changes(state->db);
    xmp_stmt_reset(stmt);
    if (changes != 1) {
        status = xmp_sqlite_fail(impl, err, XMP_WRONG_STATE);
        goto rollback;
    }
    status = replace_room_config(impl, state, jid, fields, field_count, err);
    if (status != XMP_OK) {
        goto rollback;
    }
    xmp_room local;
    bool room_found = false;
    status = xmp_sqlite_room_load(impl, state, jid, &local, &room_found, err);
    if (status != XMP_OK) {
        goto rollback;
    }
    if (!room_found) {
        xmp_room_free(&local);
        status = xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
        goto rollback;
    }
    status = xmp_sqlite_sp_commit(state->db, err);
    if (status != XMP_OK) {
        xmp_room_free(&local);
        xmp_sqlite_sp_rollback(state->db);
        return status;
    }
    *out = local;
    return XMP_OK;

rollback:
    xmp_sqlite_sp_rollback(state->db);
    return status;
}

xmp_status xmp_sqlite_room_configure(xmp_txn *tx, const char *jid,
                                     const xmp_room_field *fields,
                                     size_t field_count, xmp_room *out,
                                     xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!out || !jid || jid[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    status = validate_room_fields(fields, field_count, err);
    if (status != XMP_OK) {
        return status;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_room_state_select || !impl->stmt_room_select ||
        !impl->stmt_room_config_delete || !impl->stmt_room_config_insert) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    bool found = false;
    bool is_active = false;
    status = fetch_room_state(impl, state, jid, &found, &is_active, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!found) {
        xmp_err_not_found(err, XMP_NF_ROOM, jid);
        return XMP_NOT_FOUND;
    }
    if (!is_active) {
        xmp_err_set(err, XMP_WRONG_STATE);
        return XMP_WRONG_STATE;
    }

    status = xmp_sqlite_sp_begin(state->db, err);
    if (status != XMP_OK) {
        return status;
    }
    status = replace_room_config(impl, state, jid, fields, field_count, err);
    if (status != XMP_OK) {
        goto rollback;
    }
    xmp_room local;
    bool room_found = false;
    status = xmp_sqlite_room_load(impl, state, jid, &local, &room_found, err);
    if (status != XMP_OK) {
        goto rollback;
    }
    if (!room_found) {
        xmp_room_free(&local);
        status = xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
        goto rollback;
    }
    status = xmp_sqlite_sp_commit(state->db, err);
    if (status != XMP_OK) {
        xmp_room_free(&local);
        xmp_sqlite_sp_rollback(state->db);
        return status;
    }
    *out = local;
    return XMP_OK;

rollback:
    xmp_sqlite_sp_rollback(state->db);
    return status;
}

xmp_status xmp_sqlite_room_set_subject(xmp_txn *tx, const char *jid,
                                       const char *subject, int64_t now,
                                       bool *changed, xmp_error *err)
{
    if (changed) {
        *changed = false;
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!changed || !jid || jid[0] == '\0' || !subject) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_room_subject_select ||
        !impl->stmt_room_subject_update) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = impl->stmt_room_subject_select;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        xmp_stmt_reset(stmt);
        xmp_err_not_found(err, XMP_NF_ROOM, jid);
        return XMP_NOT_FOUND;
    }
    if (rc != SQLITE_ROW) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    bool old_is_null = sqlite3_column_type(stmt, 0) == SQLITE_NULL;
    const unsigned char *old_text = sqlite3_column_text(stmt, 0);
    int old_bytes = sqlite3_column_bytes(stmt, 0);
    if (!old_is_null && !old_text && old_bytes != 0) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    size_t subject_len = strlen(subject);
    bool differs = old_is_null || old_bytes < 0 || !old_text ||
                   (size_t)old_bytes != subject_len ||
                   (subject_len > 0 &&
                    memcmp(old_text, subject, subject_len) != 0);
    xmp_stmt_reset(stmt);

    stmt = impl->stmt_room_subject_update;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, 2, subject), err);
    }
    if (status == XMP_OK) {
        status = bind_rc(stmt, sqlite3_bind_int64(stmt, 3, now), err);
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
    if (changes != 1) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    *changed = differs;
    return XMP_OK;
}

xmp_status xmp_sqlite_room_destroy(xmp_txn *tx, const char *jid,
                                   bool *destroyed, xmp_error *err)
{
    if (destroyed) {
        *destroyed = false;
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!destroyed || !jid || jid[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db || !impl->stmt_room_destroy) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = impl->stmt_room_destroy;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, jid), err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    int changes = sqlite3_changes(state->db);
    xmp_stmt_reset(stmt);
    *destroyed = changes > 0;
    return XMP_OK;
}

xmp_status xmp_sqlite_room_sweep_expired(xmp_txn *tx, int64_t now,
                                         xmp_string_list *removed,
                                         xmp_error *err)
{
    if (removed) {
        memset(removed, 0, sizeof(*removed));
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!removed) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_room_expire_list || !impl->stmt_room_expire_delete) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }

    sqlite3_stmt *stmt = impl->stmt_room_expire_list;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, sqlite3_bind_int64(stmt, 1, now), err);
    if (status != XMP_OK) {
        return status;
    }
    char **jids = NULL;
    size_t count = 0;
    size_t cap = 0;
    for (;;) {
        int rc = sqlite3_step(stmt);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            status = xmp_sqlite_map_rc(err, rc);
            goto fail_list;
        }
        if (count == cap) {
            size_t newcap = cap == 0 ? 8 : cap * 2;
            if (newcap < cap ||
                newcap > SIZE_MAX / sizeof(*jids)) {
                xmp_err_no_memory(err);
                status = XMP_NO_MEMORY;
                goto fail_list;
            }
            char **grown = realloc(jids, newcap * sizeof(*jids));
            if (!grown) {
                xmp_err_no_memory(err);
                status = XMP_NO_MEMORY;
                goto fail_list;
            }
            jids = grown;
            cap = newcap;
        }
        char *copy = NULL;
        status = dup_text_column(stmt, 0, true, &copy, err);
        if (status != XMP_OK) {
            goto fail_list;
        }
        jids[count++] = copy;
    }
    xmp_stmt_reset(stmt);

    if (count == 0) {
        free(jids);
        return XMP_OK;
    }

    status = xmp_sqlite_sp_begin(state->db, err);
    if (status != XMP_OK) {
        goto fail_list;
    }
    char **out_items = NULL;
    size_t kept = 0;
    out_items = calloc(count, sizeof(*out_items));
    if (!out_items) {
        xmp_err_no_memory(err);
        status = XMP_NO_MEMORY;
        goto fail_output;
    }
    sqlite3_stmt *del = impl->stmt_room_expire_delete;
    for (size_t i = 0; i < count; i++) {
        xmp_stmt_reset(del);
        status = bind_rc(del, xmp_bind_text(del, 1, jids[i]), err);
        if (status == XMP_OK) {
            status = bind_rc(del, sqlite3_bind_int64(del, 2, now), err);
        }
        if (status != XMP_OK) {
            goto fail_output;
        }
        int rc = sqlite3_step(del);
        if (rc != SQLITE_DONE) {
            status = xmp_sqlite_map_rc(err, rc);
            xmp_stmt_reset(del);
            goto fail_output;
        }
        int changes = sqlite3_changes(state->db);
        xmp_stmt_reset(del);
        if (changes == 1) {
            out_items[kept++] = jids[i];
            jids[i] = NULL;
        } else {
            free(jids[i]);
            jids[i] = NULL;
        }
    }
    status = xmp_sqlite_sp_commit(state->db, err);
    if (status != XMP_OK) {
        goto fail_output;
    }
    free(jids);
    if (kept == 0) {
        free(out_items);
        return XMP_OK;
    }
    removed->items = out_items;
    removed->count = kept;
    return XMP_OK;

fail_output:
    xmp_sqlite_sp_rollback(state->db);
    for (size_t i = 0; i < count; i++) {
        free(jids[i]);
    }
    free(jids);
    if (out_items) {
        for (size_t i = 0; i < kept; i++) {
            free(out_items[i]);
        }
        free(out_items);
    }
    memset(removed, 0, sizeof(*removed));
    return status;

fail_list:
    xmp_stmt_reset(stmt);
    for (size_t i = 0; i < count; i++) {
        free(jids[i]);
    }
    free(jids);
    memset(removed, 0, sizeof(*removed));
    return status;
}
