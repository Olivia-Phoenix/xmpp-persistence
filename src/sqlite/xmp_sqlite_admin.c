#include "xmp_sqlite_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SQL_ADMIN_ORPHAN_LIST                                                  \
    "WITH RECURSIVE issued(jid, gen, hi) AS (\n"                               \
    "  SELECT jid, 1, generation FROM room_generations\n"                      \
    "  UNION ALL\n"                                                            \
    "  SELECT jid, gen + 1, hi FROM issued WHERE gen < hi\n"                   \
    ")\n"                                                                      \
    "SELECT i.jid, i.gen, COUNT(m.seq),\n"                                     \
    "       (SELECT ts FROM messages WHERE archive = i.jid || '#' || i.gen\n"  \
    "         ORDER BY seq ASC LIMIT 1),\n"                                    \
    "       (SELECT ts FROM messages WHERE archive = i.jid || '#' || i.gen\n"  \
    "         ORDER BY seq DESC LIMIT 1)\n"                                    \
    "FROM issued i\n"                                                          \
    "LEFT JOIN rooms r ON r.jid = i.jid\n"                                     \
    "JOIN messages m ON m.archive = i.jid || '#' || i.gen\n"                   \
    "WHERE i.gen <> COALESCE(r.generation, 0)\n"                               \
    "GROUP BY i.jid, i.gen\n"                                                  \
    "ORDER BY i.jid, i.gen"
#define SQL_ADMIN_LEDGER_SELECT                                                \
    "SELECT generation FROM room_generations WHERE jid = ?1"
#define SQL_ADMIN_LIVE_SELECT "SELECT generation FROM rooms WHERE jid = ?1"
#define SQL_ADMIN_ORPHAN_DELETE "DELETE FROM messages WHERE archive = ?1"
#define SQL_ADMIN_GRAFT_MOVE                                                   \
    "UPDATE messages SET archive = ?1 WHERE archive = ?2"
#define SQL_ADMIN_GRAFT_MIRRORS                                                \
    "UPDATE messages SET origin_archive = ?1 WHERE origin_archive = ?2"

static xmp_status prepare_one_admin(sqlite3 *db, const char *sql,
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

xmp_status xmp_sqlite_prepare_admin(xmp_sqlite_impl *impl, xmp_error *err)
{
    if (!impl || !impl->write_db) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_status status;
    status = prepare_one_admin(impl->write_db, SQL_ADMIN_ORPHAN_LIST,
                               &impl->stmt_admin_orphan_list, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_admin(impl->write_db, SQL_ADMIN_LEDGER_SELECT,
                               &impl->stmt_admin_ledger_select, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_admin(impl->write_db, SQL_ADMIN_LIVE_SELECT,
                               &impl->stmt_admin_live_select, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_admin(impl->write_db, SQL_ADMIN_ORPHAN_DELETE,
                               &impl->stmt_admin_orphan_delete, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_admin(impl->write_db, SQL_ADMIN_GRAFT_MOVE,
                               &impl->stmt_admin_graft_move, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = prepare_one_admin(impl->write_db, SQL_ADMIN_GRAFT_MIRRORS,
                               &impl->stmt_admin_graft_mirrors, err);
    if (status != XMP_OK) {
        goto fail;
    }
    return XMP_OK;
fail:
    xmp_sqlite_finalize_admin(impl);
    return status;
}

void xmp_sqlite_finalize_admin(xmp_sqlite_impl *impl)
{
    if (!impl) {
        return;
    }
    sqlite3_finalize(impl->stmt_admin_orphan_list);
    impl->stmt_admin_orphan_list = NULL;
    sqlite3_finalize(impl->stmt_admin_ledger_select);
    impl->stmt_admin_ledger_select = NULL;
    sqlite3_finalize(impl->stmt_admin_live_select);
    impl->stmt_admin_live_select = NULL;
    sqlite3_finalize(impl->stmt_admin_orphan_delete);
    impl->stmt_admin_orphan_delete = NULL;
    sqlite3_finalize(impl->stmt_admin_graft_move);
    impl->stmt_admin_graft_move = NULL;
    sqlite3_finalize(impl->stmt_admin_graft_mirrors);
    impl->stmt_admin_graft_mirrors = NULL;
}

static xmp_status bind_rc(sqlite3_stmt *stmt, int rc, xmp_error *err)
{
    if (rc == SQLITE_OK) {
        return XMP_OK;
    }
    xmp_stmt_reset(stmt);
    return xmp_sqlite_map_rc(err, rc);
}

static xmp_status acquire_admin_stmt(xmp_sqlite_txn *state,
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

static void release_admin_stmt(sqlite3_stmt *stmt, bool owned)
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

static xmp_status format_archive(const char *room, int64_t generation,
                                 char **out, xmp_error *err)
{
    *out = NULL;
    size_t room_len = strlen(room);
    if (room_len > SIZE_MAX - 32) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    size_t size = room_len + 1 + 20 + 1;
    char *buf = malloc(size);
    if (!buf) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    int n = snprintf(buf, size, "%s#%lld", room, (long long)generation);
    if (n < 0 || (size_t)n >= size) {
        free(buf);
        return xmp_sqlite_fail(NULL, err, XMP_UNAVAILABLE);
    }
    *out = buf;
    return XMP_OK;
}

xmp_status xmp_sqlite_orphan_list(xmp_txn *tx, xmp_orphan_list *out,
                                  xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !tx->impl || !out) {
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

    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status = acquire_admin_stmt(
        state, state->is_write ? impl->stmt_admin_orphan_list : NULL,
        SQL_ADMIN_ORPHAN_LIST, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }

    xmp_orphan_list local;
    memset(&local, 0, sizeof(local));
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
        if (local.count == cap) {
            size_t newcap = cap == 0 ? 8 : cap * 2;
            if (newcap < cap ||
                newcap > SIZE_MAX / sizeof(*local.items)) {
                xmp_err_no_memory(err);
                status = XMP_NO_MEMORY;
                goto cleanup;
            }
            xmp_orphan_archive *grown =
                realloc(local.items, newcap * sizeof(*local.items));
            if (!grown) {
                xmp_err_no_memory(err);
                status = XMP_NO_MEMORY;
                goto cleanup;
            }
            local.items = grown;
            cap = newcap;
        }
        size_t idx = local.count;
        xmp_orphan_archive *item = &local.items[idx];
        memset(item, 0, sizeof(*item));
        local.count = idx + 1;

        if (sqlite3_column_type(stmt, 1) == SQLITE_NULL ||
            sqlite3_column_type(stmt, 2) == SQLITE_NULL ||
            sqlite3_column_type(stmt, 3) == SQLITE_NULL ||
            sqlite3_column_type(stmt, 4) == SQLITE_NULL) {
            status = xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
            goto cleanup;
        }
        status = dup_text_column(stmt, 0, true, &item->room, err);
        if (status != XMP_OK) {
            goto cleanup;
        }
        item->generation = sqlite3_column_int64(stmt, 1);
        item->messages = sqlite3_column_int64(stmt, 2);
        item->first_ts = sqlite3_column_int64(stmt, 3);
        item->last_ts = sqlite3_column_int64(stmt, 4);
        status = format_archive(item->room, item->generation, &item->archive,
                                err);
        if (status != XMP_OK) {
            goto cleanup;
        }
    }
    release_admin_stmt(stmt, owned);
    *out = local;
    return XMP_OK;

cleanup:
    release_admin_stmt(stmt, owned);
    xmp_orphan_list_free(&local);
    memset(out, 0, sizeof(*out));
    return status;
}

static xmp_status admin_guard_archive(xmp_sqlite_impl *impl,
                                      const char *room, int64_t generation,
                                      const char *archive_id, xmp_error *err)
{
    if (generation < 1) {
        xmp_err_not_found(err, XMP_NF_ARCHIVE, archive_id);
        return XMP_NOT_FOUND;
    }
    sqlite3_stmt *stmt = impl->stmt_admin_ledger_select;
    xmp_stmt_reset(stmt);
    xmp_status status = bind_rc(stmt, xmp_bind_text(stmt, 1, room), err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        if (sqlite3_column_type(stmt, 0) == SQLITE_NULL) {
            xmp_stmt_reset(stmt);
            return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
        }
        int64_t hi = sqlite3_column_int64(stmt, 0);
        xmp_stmt_reset(stmt);
        if (generation > hi) {
            xmp_err_not_found(err, XMP_NF_ARCHIVE, archive_id);
            return XMP_NOT_FOUND;
        }
        return XMP_OK;
    }
    if (rc == SQLITE_DONE) {
        xmp_stmt_reset(stmt);
        xmp_err_not_found(err, XMP_NF_ARCHIVE, archive_id);
        return XMP_NOT_FOUND;
    }
    xmp_stmt_reset(stmt);
    return xmp_sqlite_map_rc(err, rc);
}

static xmp_status admin_live_generation(xmp_sqlite_impl *impl,
                                        const char *room, bool *found,
                                        int64_t *generation, xmp_error *err)
{
    *found = false;
    *generation = 0;
    sqlite3_stmt *stmt = impl->stmt_admin_live_select;
    xmp_stmt_reset(stmt);
    xmp_status status = bind_rc(stmt, xmp_bind_text(stmt, 1, room), err);
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        if (sqlite3_column_type(stmt, 0) == SQLITE_NULL) {
            xmp_stmt_reset(stmt);
            return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
        }
        *generation = sqlite3_column_int64(stmt, 0);
        *found = true;
        status = XMP_OK;
    } else if (rc == SQLITE_DONE) {
        status = XMP_OK;
    } else {
        status = xmp_sqlite_map_rc(err, rc);
    }
    xmp_stmt_reset(stmt);
    return status;
}

xmp_status xmp_sqlite_orphan_delete(xmp_txn *tx, const char *room,
                                    int64_t generation, int64_t *deleted,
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
    if (!deleted || !room || room[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_admin_ledger_select ||
        !impl->stmt_admin_live_select ||
        !impl->stmt_admin_orphan_delete) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }

    char *archive = NULL;
    status = format_archive(room, generation, &archive, err);
    if (status != XMP_OK) {
        return status;
    }
    status = admin_guard_archive(impl, room, generation, archive, err);
    if (status != XMP_OK) {
        free(archive);
        return status;
    }

    bool found = false;
    int64_t live = 0;
    status = admin_live_generation(impl, room, &found, &live, err);
    if (status != XMP_OK) {
        free(archive);
        return status;
    }
    if (found && live == generation) {
        free(archive);
        xmp_err_set(err, XMP_WRONG_STATE);
        return XMP_WRONG_STATE;
    }

    sqlite3_stmt *stmt = impl->stmt_admin_orphan_delete;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, archive), err);
    free(archive);
    if (status != XMP_OK) {
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        xmp_stmt_reset(stmt);
        return xmp_sqlite_map_rc(err, rc);
    }
    *deleted = (int64_t)sqlite3_changes(state->db);
    xmp_stmt_reset(stmt);
    return XMP_OK;
}

xmp_status xmp_sqlite_room_graft(xmp_txn *tx, const char *room,
                                 int64_t generation, xmp_graft_result *out,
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
    if (!out || !room || room[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)state->owner->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_admin_ledger_select ||
        !impl->stmt_admin_live_select ||
        !impl->stmt_admin_graft_move ||
        !impl->stmt_admin_graft_mirrors) {
        return xmp_sqlite_fail(impl, err, XMP_UNAVAILABLE);
    }

    char *old_archive = NULL;
    status = format_archive(room, generation, &old_archive, err);
    if (status != XMP_OK) {
        return status;
    }
    status = admin_guard_archive(impl, room, generation, old_archive, err);
    if (status != XMP_OK) {
        free(old_archive);
        return status;
    }

    bool found = false;
    int64_t live = 0;
    status = admin_live_generation(impl, room, &found, &live, err);
    if (status != XMP_OK) {
        free(old_archive);
        return status;
    }
    if (!found) {
        free(old_archive);
        xmp_err_not_found(err, XMP_NF_ROOM, room);
        return XMP_NOT_FOUND;
    }
    if (live == generation) {
        free(old_archive);
        xmp_err_set(err, XMP_WRONG_STATE);
        return XMP_WRONG_STATE;
    }

    char *target = NULL;
    status = format_archive(room, live, &target, err);
    if (status != XMP_OK) {
        free(old_archive);
        return status;
    }

    status = xmp_sqlite_sp_begin(state->db, err);
    if (status != XMP_OK) {
        free(old_archive);
        free(target);
        return status;
    }

    sqlite3_stmt *stmt = impl->stmt_admin_graft_move;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, target), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, 2, old_archive), err);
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
    int64_t moved = (int64_t)sqlite3_changes(state->db);
    xmp_stmt_reset(stmt);

    stmt = impl->stmt_admin_graft_mirrors;
    xmp_stmt_reset(stmt);
    status = bind_rc(stmt, xmp_bind_text(stmt, 1, target), err);
    if (status == XMP_OK) {
        status = bind_rc(stmt, xmp_bind_text(stmt, 2, old_archive), err);
    }
    if (status != XMP_OK) {
        goto rollback;
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
        status = xmp_sqlite_map_rc(err, rc);
        xmp_stmt_reset(stmt);
        goto rollback;
    }
    int64_t mirrors = (int64_t)sqlite3_changes(state->db);
    xmp_stmt_reset(stmt);

    status = xmp_sqlite_sp_commit(state->db, err);
    if (status != XMP_OK) {
        xmp_sqlite_sp_rollback(state->db);
        goto rollback_cleanup;
    }
    free(old_archive);
    out->target = target;
    out->moved = moved;
    out->mirrors = mirrors;
    return XMP_OK;

rollback:
    xmp_sqlite_sp_rollback(state->db);
rollback_cleanup:
    free(old_archive);
    free(target);
    memset(out, 0, sizeof(*out));
    return status;
}
