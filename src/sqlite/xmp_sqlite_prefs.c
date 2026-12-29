#include "xmp_sqlite_internal.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SQL_PREFS_GET                                                         \
    "SELECT default_pref FROM mam_prefs WHERE owner = ?1"
#define SQL_PREFS_UPSERT                                                      \
    "INSERT INTO mam_prefs (owner, default_pref) VALUES (?1, ?2) "            \
    "ON CONFLICT(owner) DO UPDATE SET default_pref = excluded.default_pref"
#define SQL_PREFS_JIDS_DELETE                                                 \
    "DELETE FROM mam_pref_jids WHERE owner = ?1"
#define SQL_PREFS_JID_INSERT                                                  \
    "INSERT OR IGNORE INTO mam_pref_jids (owner, list, jid) "                 \
    "VALUES (?1, ?2, ?3)"
#define SQL_PREFS_JIDS_LIST                                                   \
    "SELECT jid FROM mam_pref_jids WHERE owner = ?1 AND list = ?2 "           \
    "ORDER BY jid ASC"

xmp_status xmp_sqlite_prepare_prefs(xmp_sqlite_impl *impl, xmp_error *err)
{
    if (!impl || !impl->write_db) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_status status;
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_PREFS_GET,
                                    &impl->stmt_prefs_get, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_PREFS_UPSERT,
                                    &impl->stmt_prefs_upsert, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_PREFS_JIDS_DELETE,
                                    &impl->stmt_prefs_jids_delete, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_PREFS_JID_INSERT,
                                    &impl->stmt_prefs_jid_insert, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_PREFS_JIDS_LIST,
                                    &impl->stmt_prefs_jids_list, err);
    if (status != XMP_OK) {
        goto fail;
    }
    return XMP_OK;
fail:
    xmp_sqlite_finalize_prefs(impl);
    return status;
}

void xmp_sqlite_finalize_prefs(xmp_sqlite_impl *impl)
{
    if (!impl) {
        return;
    }
    sqlite3_finalize(impl->stmt_prefs_get);
    impl->stmt_prefs_get = NULL;
    sqlite3_finalize(impl->stmt_prefs_upsert);
    impl->stmt_prefs_upsert = NULL;
    sqlite3_finalize(impl->stmt_prefs_jids_delete);
    impl->stmt_prefs_jids_delete = NULL;
    sqlite3_finalize(impl->stmt_prefs_jid_insert);
    impl->stmt_prefs_jid_insert = NULL;
    sqlite3_finalize(impl->stmt_prefs_jids_list);
    impl->stmt_prefs_jids_list = NULL;
}

static bool parse_default_pref(sqlite3_stmt *stmt, int col,
                               xmp_mam_default *out)
{
    const unsigned char *text = sqlite3_column_text(stmt, col);
    int bytes = sqlite3_column_bytes(stmt, col);
    if (!text || bytes < 0) {
        return false;
    }
    if (bytes == 6 && memcmp(text, "always", 6) == 0) {
        *out = XMP_MAM_DEFAULT_ALWAYS;
    } else if (bytes == 5 && memcmp(text, "never", 5) == 0) {
        *out = XMP_MAM_DEFAULT_NEVER;
    } else if (bytes == 6 && memcmp(text, "roster", 6) == 0) {
        *out = XMP_MAM_DEFAULT_ROSTER;
    } else {
        return false;
    }
    return true;
}

static const char *default_pref_text(xmp_mam_default pref)
{
    switch (pref) {
    case XMP_MAM_DEFAULT_ALWAYS:
        return "always";
    case XMP_MAM_DEFAULT_NEVER:
        return "never";
    case XMP_MAM_DEFAULT_ROSTER:
        return "roster";
    }
    return NULL;
}

static xmp_status load_prefs_list(xmp_sqlite_txn *state, const char *owner,
                                  const char *list_name, xmp_string_list *out,
                                  xmp_error *err)
{
    xmp_sqlite_impl *impl = state->impl;
    if (!impl) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status = xmp_sqlite_acquire_stmt(
        state, state->is_write ? impl->stmt_prefs_jids_list : NULL,
        SQL_PREFS_JIDS_LIST, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, list_name, err);
    }
    if (status != XMP_OK) {
        xmp_sqlite_release_stmt(stmt, owned);
        return status;
    }
    char **items = NULL;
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
        if (count == cap &&
            !xmp_grow_array((void **)&items, &cap, count + 1,
                            sizeof *items, 8)) {
            xmp_err_no_memory(err);
            status = XMP_NO_MEMORY;
            goto cleanup;
        }
        char *jid = NULL;
        status = xmp_sqlite_dup_text_column(stmt, 0, true, &jid, err);
        if (status != XMP_OK) {
            goto cleanup;
        }
        items[count++] = jid;
    }
    xmp_sqlite_release_stmt(stmt, owned);
    out->items = items;
    out->count = count;
    return XMP_OK;

cleanup:
    xmp_sqlite_release_stmt(stmt, owned);
    for (size_t i = 0; i < count; i++) {
        free(items[i]);
    }
    free(items);
    memset(out, 0, sizeof(*out));
    return status;
}

xmp_status xmp_sqlite_mam_prefs_get(xmp_txn *tx, const char *owner,
                                    xmp_mam_prefs *out, bool *found,
                                    xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (found) {
        *found = false;
    }
    if (!tx || !tx->impl || !out || !found || !owner || owner[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
    if (!state || !state->db || !state->impl) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = state->impl;
    if (!impl) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status = xmp_sqlite_acquire_stmt(
        state, state->is_write ? impl->stmt_prefs_get : NULL, SQL_PREFS_GET,
        &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status != XMP_OK) {
        xmp_sqlite_release_stmt(stmt, owned);
        return status;
    }
    xmp_mam_prefs local;
    memset(&local, 0, sizeof(local));
    local.default_pref = XMP_MAM_DEFAULT_ALWAYS;
    bool has_row = false;
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        has_row = true;
        if (!parse_default_pref(stmt, 0, &local.default_pref)) {
            status = xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        }
    } else if (rc == SQLITE_DONE) {
        status = XMP_OK;
    } else {
        status = xmp_sqlite_map_rc(err, rc);
    }
    xmp_sqlite_release_stmt(stmt, owned);
    if (status != XMP_OK) {
        xmp_mam_prefs_free(&local);
        return status;
    }
    if (has_row) {
        status = load_prefs_list(state, owner, "always", &local.always, err);
        if (status == XMP_OK) {
            status = load_prefs_list(state, owner, "never", &local.never, err);
        }
        if (status != XMP_OK) {
            xmp_mam_prefs_free(&local);
            return status;
        }
        *found = true;
    }
    *out = local;
    return XMP_OK;
}

static xmp_status insert_jid_list(xmp_sqlite_impl *impl, const char *owner,
                                  const char *list_name,
                                  const xmp_string_list *list,
                                  xmp_error *err)
{
    sqlite3_stmt *stmt = impl->stmt_prefs_jid_insert;
    for (size_t i = 0; i < list->count; i++) {
        xmp_stmt_reset(stmt);
        xmp_status status = xmp_sqlite_bind_text(stmt, 1, owner, err);
        if (status == XMP_OK) {
            status = xmp_sqlite_bind_text(stmt, 2, list_name, err);
        }
        if (status == XMP_OK) {
            status = xmp_sqlite_bind_text(stmt, 3, list->items[i], err);
        }
        if (status == XMP_OK) {
            int rc = sqlite3_step(stmt);
            if (rc != SQLITE_DONE) {
                status = xmp_sqlite_map_rc(err, rc);
            }
        }
        xmp_stmt_reset(stmt);
        if (status != XMP_OK) {
            return status;
        }
    }
    return XMP_OK;
}

xmp_status xmp_sqlite_mam_prefs_set(xmp_txn *tx, const char *owner,
                                    const xmp_mam_prefs *prefs,
                                    xmp_error *err)
{
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!owner || owner[0] == '\0' || !prefs ||
        (unsigned)prefs->default_pref > (unsigned)XMP_MAM_DEFAULT_ROSTER ||
        (prefs->always.count > 0 && !prefs->always.items) ||
        (prefs->never.count > 0 && !prefs->never.items)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < prefs->always.count; i++) {
        if (!prefs->always.items[i] || prefs->always.items[i][0] == '\0') {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < prefs->never.count; i++) {
        if (!prefs->never.items[i] || prefs->never.items[i][0] == '\0') {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
    }
    const char *db_default = default_pref_text(prefs->default_pref);
    if (!db_default) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = state->impl;
    if (!impl || state->db != impl->write_db || !impl->stmt_prefs_upsert ||
        !impl->stmt_prefs_jids_delete || !impl->stmt_prefs_jid_insert) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }

    status = xmp_sqlite_sp_begin(state->db, err);
    if (status != XMP_OK) {
        return status;
    }

    sqlite3_stmt *stmt = impl->stmt_prefs_jids_delete;
    xmp_stmt_reset(stmt);
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        int rc = sqlite3_step(stmt);
        if (rc != SQLITE_DONE) {
            status = xmp_sqlite_map_rc(err, rc);
        }
    }
    xmp_stmt_reset(stmt);
    if (status != XMP_OK) {
        goto rollback;
    }

    stmt = impl->stmt_prefs_upsert;
    xmp_stmt_reset(stmt);
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, db_default, err);
    }
    if (status == XMP_OK) {
        int rc = sqlite3_step(stmt);
        if (rc != SQLITE_DONE) {
            status = xmp_sqlite_map_rc(err, rc);
        }
    }
    xmp_stmt_reset(stmt);
    if (status != XMP_OK) {
        goto rollback;
    }

    status = insert_jid_list(impl, owner, "always", &prefs->always, err);
    if (status == XMP_OK) {
        status = insert_jid_list(impl, owner, "never", &prefs->never, err);
    }
    if (status != XMP_OK) {
        goto rollback;
    }

    status = xmp_sqlite_sp_commit(state->db, err);
    if (status != XMP_OK) {
        xmp_sqlite_sp_rollback(state->db);
        return status;
    }
    return XMP_OK;

rollback:
    xmp_sqlite_sp_rollback(state->db);
    return status;
}
