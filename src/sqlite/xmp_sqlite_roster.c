#include "xmp_sqlite_internal.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SQL_ROSTER_ITEM_SELECT                                                \
    "SELECT contact, name, subscription, ask_subscribe FROM roster_items "    \
    "WHERE owner = ?1 AND contact = ?2"
#define SQL_ROSTER_ITEM_LIST                                                  \
    "SELECT contact, name, subscription, ask_subscribe FROM roster_items "    \
    "WHERE owner = ?1 ORDER BY contact"
#define SQL_ROSTER_ITEM_UPSERT                                                \
    "INSERT INTO roster_items (owner, contact, name) VALUES (?1, ?2, ?3) "   \
    "ON CONFLICT(owner, contact) DO UPDATE SET name = excluded.name"
#define SQL_ROSTER_ITEM_STATE                                                 \
    "UPDATE roster_items SET subscription = ?3, ask_subscribe = ?4 "         \
    "WHERE owner = ?1 AND contact = ?2"
#define SQL_ROSTER_ITEM_DELETE                                                \
    "DELETE FROM roster_items WHERE owner = ?1 AND contact = ?2"
#define SQL_ROSTER_GROUP_LIST                                                 \
    "SELECT grp FROM roster_groups WHERE owner = ?1 AND contact = ?2 "       \
    "ORDER BY grp"
#define SQL_ROSTER_GROUP_DELETE                                               \
    "DELETE FROM roster_groups WHERE owner = ?1 AND contact = ?2"
#define SQL_ROSTER_GROUP_INSERT                                               \
    "INSERT INTO roster_groups (owner, contact, grp) VALUES (?1, ?2, ?3)"
#define SQL_ROSTER_PENDING_INSERT                                             \
    "INSERT INTO roster_pending_in (owner, contact) VALUES (?1, ?2) "        \
    "ON CONFLICT(owner, contact) DO NOTHING"
#define SQL_ROSTER_PENDING_DELETE                                             \
    "DELETE FROM roster_pending_in WHERE owner = ?1 AND contact = ?2"
#define SQL_ROSTER_PENDING_LIST                                               \
    "SELECT contact FROM roster_pending_in WHERE owner = ?1 ORDER BY contact"

xmp_status xmp_sqlite_prepare_roster(xmp_sqlite_impl *impl, xmp_error *err)
{
    if (!impl || !impl->write_db) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_status status;
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_ITEM_SELECT,
                                    &impl->stmt_roster_item_get, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_ITEM_LIST,
                                    &impl->stmt_roster_item_list, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_ITEM_UPSERT,
                                    &impl->stmt_roster_item_upsert, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_ITEM_STATE,
                                    &impl->stmt_roster_item_state, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_ITEM_DELETE,
                                    &impl->stmt_roster_item_delete, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_GROUP_LIST,
                                    &impl->stmt_roster_group_list, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_GROUP_DELETE,
                                    &impl->stmt_roster_group_delete, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_GROUP_INSERT,
                                    &impl->stmt_roster_group_insert, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_PENDING_INSERT,
                                    &impl->stmt_roster_pending_insert, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_PENDING_DELETE,
                                    &impl->stmt_roster_pending_delete, err);
    if (status != XMP_OK) {
        goto fail;
    }
    status = xmp_sqlite_prepare_one(impl->write_db, SQL_ROSTER_PENDING_LIST,
                                    &impl->stmt_roster_pending_list, err);
    if (status != XMP_OK) {
        goto fail;
    }
    return XMP_OK;
fail:
    xmp_sqlite_finalize_roster(impl);
    return status;
}

void xmp_sqlite_finalize_roster(xmp_sqlite_impl *impl)
{
    if (!impl) {
        return;
    }
    sqlite3_finalize(impl->stmt_roster_item_get);
    impl->stmt_roster_item_get = NULL;
    sqlite3_finalize(impl->stmt_roster_item_list);
    impl->stmt_roster_item_list = NULL;
    sqlite3_finalize(impl->stmt_roster_item_upsert);
    impl->stmt_roster_item_upsert = NULL;
    sqlite3_finalize(impl->stmt_roster_item_state);
    impl->stmt_roster_item_state = NULL;
    sqlite3_finalize(impl->stmt_roster_item_delete);
    impl->stmt_roster_item_delete = NULL;
    sqlite3_finalize(impl->stmt_roster_group_list);
    impl->stmt_roster_group_list = NULL;
    sqlite3_finalize(impl->stmt_roster_group_delete);
    impl->stmt_roster_group_delete = NULL;
    sqlite3_finalize(impl->stmt_roster_group_insert);
    impl->stmt_roster_group_insert = NULL;
    sqlite3_finalize(impl->stmt_roster_pending_insert);
    impl->stmt_roster_pending_insert = NULL;
    sqlite3_finalize(impl->stmt_roster_pending_delete);
    impl->stmt_roster_pending_delete = NULL;
    sqlite3_finalize(impl->stmt_roster_pending_list);
    impl->stmt_roster_pending_list = NULL;
}

static bool parse_subscription(sqlite3_stmt *stmt, int col,
                               xmp_roster_subscription *out)
{
    const unsigned char *text = sqlite3_column_text(stmt, col);
    int bytes = sqlite3_column_bytes(stmt, col);
    if (!text || bytes < 0) {
        return false;
    }
    if (bytes == 4 && memcmp(text, "none", 4) == 0) {
        *out = XMP_ROSTER_NONE;
    } else if (bytes == 2 && memcmp(text, "to", 2) == 0) {
        *out = XMP_ROSTER_TO;
    } else if (bytes == 4 && memcmp(text, "from", 4) == 0) {
        *out = XMP_ROSTER_FROM;
    } else if (bytes == 4 && memcmp(text, "both", 4) == 0) {
        *out = XMP_ROSTER_BOTH;
    } else {
        return false;
    }
    return true;
}

static const char *subscription_text(xmp_roster_subscription subscription)
{
    switch (subscription) {
    case XMP_ROSTER_NONE:
        return "none";
    case XMP_ROSTER_TO:
        return "to";
    case XMP_ROSTER_FROM:
        return "from";
    case XMP_ROSTER_BOTH:
        return "both";
    }
    return NULL;
}

static xmp_status load_item_groups(xmp_sqlite_txn *state, const char *owner,
                                   const char *contact, xmp_roster_item *item,
                                   xmp_error *err)
{
    xmp_sqlite_impl *impl = state->impl;
    if (!impl) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status = xmp_sqlite_acquire_stmt(
        state, state->is_write ? impl->stmt_roster_group_list : NULL,
        SQL_ROSTER_GROUP_LIST, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, contact, err);
    }
    if (status != XMP_OK) {
        xmp_sqlite_release_stmt(stmt, owned);
        return status;
    }
    char **groups = NULL;
    size_t count = 0;
    size_t cap = 0;
    for (;;) {
        int rc = sqlite3_step(stmt);
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            status = xmp_sqlite_map_rc(err, rc);
            goto fail;
        }
        if (count == cap &&
            !xmp_grow_array((void **)&groups, &cap, count + 1,
                            sizeof *groups, 4)) {
            xmp_err_no_memory(err);
            status = XMP_NO_MEMORY;
            goto fail;
        }
        char *group = NULL;
        status = xmp_sqlite_dup_text_column(stmt, 0, true, &group, err);
        if (status != XMP_OK) {
            goto fail;
        }
        groups[count++] = group;
    }
    xmp_sqlite_release_stmt(stmt, owned);
    item->groups = groups;
    item->group_count = count;
    return XMP_OK;

fail:
    xmp_sqlite_release_stmt(stmt, owned);
    for (size_t i = 0; i < count; i++) {
        free(groups[i]);
    }
    free(groups);
    return status;
}

static xmp_status read_roster_item_row(sqlite3_stmt *stmt,
                                       xmp_sqlite_txn *state,
                                       const char *owner,
                                       xmp_roster_item *out,
                                       xmp_error *err)
{
    memset(out, 0, sizeof(*out));
    xmp_status status =
        xmp_sqlite_dup_text_column(stmt, 0, true, &out->jid, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_dup_text_column(stmt, 1, false, &out->name, err);
    }
    if (status != XMP_OK) {
        goto fail;
    }
    if (!parse_subscription(stmt, 2, &out->subscription)) {
        status = xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        goto fail;
    }
    if (sqlite3_column_type(stmt, 3) == SQLITE_NULL) {
        status = xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        goto fail;
    }
    int ask = sqlite3_column_int(stmt, 3);
    if (ask != 0 && ask != 1) {
        status = xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        goto fail;
    }
    out->ask_subscribe = ask == 1;
    status = load_item_groups(state, owner, out->jid, out, err);
    if (status != XMP_OK) {
        goto fail;
    }
    return XMP_OK;
fail:
    xmp_roster_item_free(out);
    return status;
}

static xmp_status load_roster_item(xmp_sqlite_txn *state, const char *owner,
                                   const char *contact, xmp_roster_item *out,
                                   bool *found, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (found) {
        *found = false;
    }
    xmp_sqlite_impl *impl = state->impl;
    if (!impl) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = NULL;
    bool owned = false;
    xmp_status status = xmp_sqlite_acquire_stmt(
        state, state->is_write ? impl->stmt_roster_item_get : NULL,
        SQL_ROSTER_ITEM_SELECT, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, contact, err);
    }
    if (status != XMP_OK) {
        xmp_sqlite_release_stmt(stmt, owned);
        return status;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        status = read_roster_item_row(stmt, state, owner, out, err);
        if (status == XMP_OK) {
            *found = true;
        }
    } else if (rc == SQLITE_DONE) {
        status = XMP_OK;
    } else {
        status = xmp_sqlite_map_rc(err, rc);
    }
    xmp_sqlite_release_stmt(stmt, owned);
    if (status != XMP_OK) {
        xmp_roster_item_free(out);
        *found = false;
    }
    return status;
}

xmp_status xmp_sqlite_roster_get(xmp_txn *tx, const char *owner,
                                 const char *contact, xmp_roster_item *out,
                                 bool *found, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (found) {
        *found = false;
    }
    if (!tx || !tx->impl || !out || !found || !owner || owner[0] == '\0' ||
        !contact || contact[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
    if (!state || !state->db || !state->impl) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    return load_roster_item(state, owner, contact, out, found, err);
}

xmp_status xmp_sqlite_roster_list(xmp_txn *tx, const char *owner,
                                  xmp_roster_items *out, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !tx->impl || !out || !owner || owner[0] == '\0') {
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
        state, state->is_write ? impl->stmt_roster_item_list : NULL,
        SQL_ROSTER_ITEM_LIST, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status != XMP_OK) {
        xmp_sqlite_release_stmt(stmt, owned);
        return status;
    }
    xmp_roster_items local;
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
        if (local.count == cap &&
            !xmp_grow_array((void **)&local.items, &cap, local.count + 1,
                            sizeof *local.items, 8)) {
            xmp_err_no_memory(err);
            status = XMP_NO_MEMORY;
            goto cleanup;
        }
        status = read_roster_item_row(stmt, state, owner,
                                      &local.items[local.count], err);
        if (status != XMP_OK) {
            goto cleanup;
        }
        local.count++;
    }
    xmp_sqlite_release_stmt(stmt, owned);
    *out = local;
    return XMP_OK;

cleanup:
    xmp_sqlite_release_stmt(stmt, owned);
    xmp_roster_items_free(&local);
    memset(out, 0, sizeof(*out));
    return status;
}

static int compare_group_ptr(const void *a, const void *b)
{
    const char *ga = *(const char *const *)a;
    const char *gb = *(const char *const *)b;
    return strcmp(ga, gb);
}

xmp_status xmp_sqlite_roster_set(xmp_txn *tx, const char *owner,
                                 const char *contact, const char *name,
                                 const char *const *groups,
                                 size_t group_count, xmp_roster_item *out,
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
    if (!out || !owner || owner[0] == '\0' || !contact ||
        contact[0] == '\0' || (group_count > 0 && !groups)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < group_count; i++) {
        if (!groups[i] || groups[i][0] == '\0') {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
    }
    xmp_sqlite_impl *impl = state->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_roster_item_upsert ||
        !impl->stmt_roster_item_get ||
        !impl->stmt_roster_group_list ||
        !impl->stmt_roster_group_delete ||
        !impl->stmt_roster_group_insert) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }

    const char **sorted = NULL;
    size_t sorted_count = 0;
    if (group_count > 0) {
        if (group_count > SIZE_MAX / sizeof(*sorted)) {
            xmp_err_no_memory(err);
            return XMP_NO_MEMORY;
        }
        sorted = malloc(group_count * sizeof(*sorted));
        if (!sorted) {
            xmp_err_no_memory(err);
            return XMP_NO_MEMORY;
        }
        for (size_t i = 0; i < group_count; i++) {
            sorted[sorted_count++] = groups[i];
        }
        qsort(sorted, sorted_count, sizeof(*sorted), compare_group_ptr);
        size_t unique = 1;
        for (size_t i = 1; i < sorted_count; i++) {
            if (strcmp(sorted[i], sorted[unique - 1]) != 0) {
                sorted[unique++] = sorted[i];
            }
        }
        sorted_count = unique;
    }

    status = xmp_sqlite_sp_begin(state->db, err);
    if (status != XMP_OK) {
        free(sorted);
        return status;
    }

    const char *stored_name = (name && name[0] != '\0') ? name : NULL;
    sqlite3_stmt *stmt = impl->stmt_roster_group_delete;
    xmp_stmt_reset(stmt);
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, contact, err);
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

    stmt = impl->stmt_roster_item_upsert;
    xmp_stmt_reset(stmt);
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, contact, err);
    }
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 3, stored_name, err);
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

    stmt = impl->stmt_roster_group_insert;
    for (size_t i = 0; i < sorted_count; i++) {
        xmp_stmt_reset(stmt);
        status = xmp_sqlite_bind_text(stmt, 1, owner, err);
        if (status == XMP_OK) {
            status = xmp_sqlite_bind_text(stmt, 2, contact, err);
        }
        if (status == XMP_OK) {
            status = xmp_sqlite_bind_text(stmt, 3, sorted[i], err);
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
    }
    free(sorted);
    sorted = NULL;

    xmp_roster_item local;
    bool found = false;
    status = load_roster_item(state, owner, contact, &local, &found, err);
    if (status != XMP_OK) {
        goto rollback;
    }
    if (!found) {
        xmp_roster_item_free(&local);
        status = xmp_sqlite_fail(err, XMP_UNAVAILABLE);
        goto rollback;
    }
    status = xmp_sqlite_sp_commit(state->db, err);
    if (status != XMP_OK) {
        xmp_roster_item_free(&local);
        xmp_sqlite_sp_rollback(state->db);
        return status;
    }
    *out = local;
    return XMP_OK;

rollback:
    free(sorted);
    xmp_sqlite_sp_rollback(state->db);
    return status;
}

xmp_status xmp_sqlite_roster_remove(xmp_txn *tx, const char *owner,
                                    const char *contact, bool *removed,
                                    xmp_error *err)
{
    if (removed) {
        *removed = false;
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!removed || !owner || owner[0] == '\0' || !contact ||
        contact[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = state->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_roster_item_delete) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = impl->stmt_roster_item_delete;
    xmp_stmt_reset(stmt);
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, contact, err);
    }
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
    *removed = changes > 0;
    return XMP_OK;
}

xmp_status xmp_sqlite_roster_set_state(xmp_txn *tx, const char *owner,
                                       const char *contact,
                                       xmp_roster_subscription subscription,
                                       bool ask_subscribe, xmp_error *err)
{
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!owner || owner[0] == '\0' || !contact || contact[0] == '\0' ||
        (unsigned)subscription > (unsigned)XMP_ROSTER_BOTH) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = state->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_roster_item_state) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = impl->stmt_roster_item_state;
    xmp_stmt_reset(stmt);
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, contact, err);
    }
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 3, subscription_text(subscription),
                                      err);
    }
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_int64(stmt, 4, ask_subscribe ? 1 : 0, err);
    }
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
    if (changes == 0) {
        xmp_err_not_found(err, XMP_NF_ITEM, contact);
        return XMP_NOT_FOUND;
    }
    return XMP_OK;
}

xmp_status xmp_sqlite_roster_pending_add(xmp_txn *tx, const char *owner,
                                         const char *contact, xmp_error *err)
{
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!owner || owner[0] == '\0' || !contact || contact[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = state->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_roster_pending_insert) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = impl->stmt_roster_pending_insert;
    xmp_stmt_reset(stmt);
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, contact, err);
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
    return XMP_OK;
}

xmp_status xmp_sqlite_roster_pending_remove(xmp_txn *tx, const char *owner,
                                            const char *contact,
                                            bool *removed, xmp_error *err)
{
    if (removed) {
        *removed = false;
    }
    xmp_sqlite_txn *state = NULL;
    xmp_status status = xmp_sqlite_require_write(tx, &state, err);
    if (status != XMP_OK) {
        return status;
    }
    if (!removed || !owner || owner[0] == '\0' || !contact ||
        contact[0] == '\0') {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_sqlite_impl *impl = state->impl;
    if (!impl || state->db != impl->write_db ||
        !impl->stmt_roster_pending_delete) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    sqlite3_stmt *stmt = impl->stmt_roster_pending_delete;
    xmp_stmt_reset(stmt);
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
    if (status == XMP_OK) {
        status = xmp_sqlite_bind_text(stmt, 2, contact, err);
    }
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
    *removed = changes > 0;
    return XMP_OK;
}

xmp_status xmp_sqlite_roster_pending_list(xmp_txn *tx, const char *owner,
                                          xmp_string_list *out,
                                          xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !tx->impl || !out || !owner || owner[0] == '\0') {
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
        state, state->is_write ? impl->stmt_roster_pending_list : NULL,
        SQL_ROSTER_PENDING_LIST, &stmt, &owned, err);
    if (status != XMP_OK) {
        return status;
    }
    status = xmp_sqlite_bind_text(stmt, 1, owner, err);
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
        char *contact = NULL;
        status = xmp_sqlite_dup_text_column(stmt, 0, true, &contact, err);
        if (status != XMP_OK) {
            goto cleanup;
        }
        items[count++] = contact;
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
