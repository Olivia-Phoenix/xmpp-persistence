#include "xmp_internal.h"

#include <stdlib.h>
#include <string.h>

void xmp_error_clear(xmp_error *err)
{
    if (err) {
        memset(err, 0, sizeof(*err));
    }
}

void xmp_close(xmp_persistence *p)
{
    if (!p) {
        return;
    }
    if (p->ops && p->ops->close) {
        p->ops->close(p);
        return;
    }
    free(p);
}

xmp_status xmp_read_begin(xmp_persistence *p, xmp_txn **out, xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    if (!p || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!p->ops || !p->ops->read_begin) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = p->ops->read_begin(p, out, err);
    if (status != XMP_OK) {
        *out = NULL;
    }
    return status;
}

xmp_status xmp_write_begin(xmp_persistence *p, xmp_txn **out, xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    if (!p || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!p->ops || !p->ops->write_begin) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = p->ops->write_begin(p, out, err);
    if (status != XMP_OK) {
        *out = NULL;
    }
    return status;
}

xmp_status xmp_commit(xmp_txn *tx, xmp_error *err)
{
    if (!tx) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->commit) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    return tx->ops->commit(tx, err);
}

void xmp_rollback(xmp_txn *tx)
{
    if (!tx) {
        return;
    }
    if (tx->ops && tx->ops->rollback) {
        tx->ops->rollback(tx);
    }
}

xmp_status xmp_new_uid(xmp_persistence *p, char out[XMP_UID_BUF],
                       xmp_error *err)
{
    if (out) {
        out[0] = '\0';
    }
    if (!p || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!p->ops || !p->ops->new_uid) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = p->ops->new_uid(p, out, err);
    if (status != XMP_OK) {
        out[0] = '\0';
    }
    return status;
}

xmp_status xmp_append(xmp_txn *tx, const char *archive, const char *uid,
                      const xmp_new_message *entry, xmp_append_result *out,
                      xmp_error *err)
{
    if (out) {
        out->stored = false;
        out->ts = 0;
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->append) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->append(tx, archive, uid, entry, out, err);
    if (status != XMP_OK) {
        out->stored = false;
        out->ts = 0;
    }
    return status;
}

xmp_status xmp_offline_take(xmp_txn *tx, const char *archive,
                            size_t max_items, size_t max_bytes,
                            xmp_archive_page *out, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->offline_take) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->offline_take(tx, archive, max_items,
                                              max_bytes, out, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return status;
}

xmp_status xmp_page(xmp_txn *tx, const char *archive,
                    const xmp_archive_query *q, xmp_archive_page *out,
                    xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->page) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->page(tx, archive, q, out, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return status;
}

xmp_status xmp_bounds(xmp_txn *tx, const char *archive,
                      xmp_archive_bounds *out, bool *has_bounds,
                      xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (has_bounds) {
        *has_bounds = false;
    }
    if (!tx || !out || !has_bounds) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->bounds) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->bounds(tx, archive, out, has_bounds, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
        *has_bounds = false;
    }
    return status;
}

xmp_status xmp_exists(xmp_txn *tx, const char *archive, const char *uid,
                      bool *exists, xmp_error *err)
{
    if (exists) {
        *exists = false;
    }
    if (!tx || !exists) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->exists) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->exists(tx, archive, uid, exists, err);
    if (status != XMP_OK) {
        *exists = false;
    }
    return status;
}

xmp_status xmp_redact(xmp_txn *tx, const char *archive, const char *uid,
                      bool *redacted, xmp_error *err)
{
    if (redacted) {
        *redacted = false;
    }
    if (!tx || !redacted) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->redact) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->redact(tx, archive, uid, redacted, err);
    if (status != XMP_OK) {
        *redacted = false;
    }
    return status;
}

xmp_status xmp_trim(xmp_txn *tx, const char *archive, int64_t keep_since,
                    int64_t *deleted, xmp_error *err)
{
    if (deleted) {
        *deleted = 0;
    }
    if (!tx || !deleted) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->trim) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->trim(tx, archive, keep_since, deleted, err);
    if (status != XMP_OK) {
        *deleted = 0;
    }
    return status;
}

xmp_status xmp_purge_archive(xmp_txn *tx, const char *archive,
                             int64_t *deleted, xmp_error *err)
{
    if (deleted) {
        *deleted = 0;
    }
    if (!tx || !deleted) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->purge_archive) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->purge_archive(tx, archive, deleted, err);
    if (status != XMP_OK) {
        *deleted = 0;
    }
    return status;
}

xmp_status xmp_room_claim(xmp_txn *tx, const char *jid, const char *owner,
                          int64_t now, int64_t timeout_ms, xmp_room *out,
                          bool *created, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (created) {
        *created = false;
    }
    if (!tx || !out || !created) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_claim) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->room_claim(tx, jid, owner, now, timeout_ms,
                                            out, created, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
        *created = false;
    }
    return status;
}

xmp_status xmp_room_get(xmp_txn *tx, const char *jid, xmp_room *out,
                        bool *found, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (found) {
        *found = false;
    }
    if (!tx || !out || !found) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_get) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->room_get(tx, jid, out, found, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
        *found = false;
    }
    return status;
}

xmp_status xmp_room_list_op(xmp_txn *tx, bool filter_state,
                            xmp_room_state state, xmp_room_list *out,
                            xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_list) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->room_list(tx, filter_state, state, out, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return status;
}

xmp_status xmp_room_get_config(xmp_txn *tx, const char *jid,
                               xmp_room_fields *out, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_get_config) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->room_get_config(tx, jid, out, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return status;
}

xmp_status xmp_room_set_config(xmp_txn *tx, const char *jid,
                               const xmp_room_field *fields,
                               size_t field_count, xmp_room *out,
                               xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_set_config) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->room_set_config(
        tx, jid, fields, field_count, out, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return status;
}

xmp_status xmp_room_configure(xmp_txn *tx, const char *jid,
                              const xmp_room_field *fields,
                              size_t field_count, xmp_room *out,
                              xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_configure) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->room_configure(tx, jid, fields, field_count,
                                                out, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return status;
}

xmp_status xmp_room_set_subject(xmp_txn *tx, const char *jid,
                                const char *subject, int64_t now,
                                bool *changed, xmp_error *err)
{
    if (changed) {
        *changed = false;
    }
    if (!tx || !changed) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_set_subject) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->room_set_subject(tx, jid, subject, now, changed, err);
    if (status != XMP_OK) {
        *changed = false;
    }
    return status;
}

xmp_status xmp_room_destroy(xmp_txn *tx, const char *jid, bool *destroyed,
                            xmp_error *err)
{
    if (destroyed) {
        *destroyed = false;
    }
    if (!tx || !destroyed) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_destroy) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->room_destroy(tx, jid, destroyed, err);
    if (status != XMP_OK) {
        *destroyed = false;
    }
    return status;
}

xmp_status xmp_room_sweep_expired(xmp_txn *tx, int64_t now,
                                  xmp_string_list *removed, xmp_error *err)
{
    if (removed) {
        memset(removed, 0, sizeof(*removed));
    }
    if (!tx || !removed) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_sweep_expired) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->room_sweep_expired(tx, now, removed, err);
    if (status != XMP_OK) {
        memset(removed, 0, sizeof(*removed));
    }
    return status;
}

xmp_status xmp_room_affiliation(xmp_txn *tx, const char *jid,
                                const char *bare,
                                xmp_affiliation *affiliation, xmp_error *err)
{
    if (affiliation) {
        *affiliation = XMP_AFF_NONE;
    }
    if (!tx || !affiliation) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_affiliation) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->room_affiliation(tx, jid, bare, affiliation, err);
    if (status != XMP_OK) {
        *affiliation = XMP_AFF_NONE;
    }
    return status;
}

xmp_status xmp_room_set_affiliation(xmp_txn *tx, const char *jid,
                                    const char *bare,
                                    xmp_affiliation affiliation,
                                    xmp_nick_action nick_action,
                                    const char *nick, xmp_error *err)
{
    if (!tx) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_set_affiliation) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    return tx->ops->room_set_affiliation(tx, jid, bare, affiliation,
                                         nick_action, nick, err);
}

xmp_status xmp_room_list_affiliations(xmp_txn *tx, const char *jid,
                                      xmp_affiliation_list *out,
                                      xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_list_affiliations) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->room_list_affiliations(tx, jid, out, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return status;
}

xmp_status xmp_room_role(xmp_txn *tx, const char *jid, const char *bare,
                         xmp_role *role, xmp_error *err)
{
    if (role) {
        *role = XMP_ROLE_NONE;
    }
    if (!tx || !role) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_role) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->room_role(tx, jid, bare, role, err);
    if (status != XMP_OK) {
        *role = XMP_ROLE_NONE;
    }
    return status;
}

xmp_status xmp_room_set_role(xmp_txn *tx, const char *jid, const char *bare,
                             xmp_role role, xmp_error *err)
{
    if (!tx) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_set_role) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    return tx->ops->room_set_role(tx, jid, bare, role, err);
}

xmp_status xmp_room_list_roles(xmp_txn *tx, const char *jid,
                               xmp_role_list *out, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_list_roles) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->room_list_roles(tx, jid, out, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return status;
}

xmp_status xmp_orphan_list_op(xmp_txn *tx, xmp_orphan_list *out,
                              xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->orphan_list) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->orphan_list(tx, out, err);
    if (status != XMP_OK) {
        xmp_orphan_list_free(out);
    }
    return status;
}

xmp_status xmp_orphan_delete(xmp_txn *tx, const char *room,
                             int64_t generation, int64_t *deleted,
                             xmp_error *err)
{
    if (deleted) {
        *deleted = 0;
    }
    if (!tx || !deleted) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->orphan_delete) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->orphan_delete(tx, room, generation, deleted, err);
    if (status != XMP_OK) {
        *deleted = 0;
    }
    return status;
}

xmp_status xmp_room_graft(xmp_txn *tx, const char *room, int64_t generation,
                          xmp_graft_result *out, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->room_graft) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->room_graft(tx, room, generation, out, err);
    if (status != XMP_OK) {
        xmp_graft_result_free(out);
    }
    return status;
}

static bool roster_nonempty(const char *s)
{
    return s != NULL && s[0] != '\0';
}

xmp_status xmp_roster_get(xmp_txn *tx, const char *owner, const char *contact,
                          xmp_roster_item *out, bool *found, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (found) {
        *found = false;
    }
    if (!tx || !out || !found || !roster_nonempty(owner) ||
        !roster_nonempty(contact)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->roster_get) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->roster_get(tx, owner, contact, out, found, err);
    if (status != XMP_OK) {
        xmp_roster_item_free(out);
        *found = false;
    }
    return status;
}

xmp_status xmp_roster_list(xmp_txn *tx, const char *owner,
                           xmp_roster_items *out, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out || !roster_nonempty(owner)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->roster_list) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->roster_list(tx, owner, out, err);
    if (status != XMP_OK) {
        xmp_roster_items_free(out);
    }
    return status;
}

xmp_status xmp_roster_set(xmp_txn *tx, const char *owner, const char *contact,
                          const char *name, const char *const *groups,
                          size_t group_count, xmp_roster_item *out,
                          xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out || !roster_nonempty(owner) ||
        !roster_nonempty(contact) || (group_count > 0 && !groups)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->roster_set) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->roster_set(tx, owner, contact, name, groups,
                                            group_count, out, err);
    if (status != XMP_OK) {
        xmp_roster_item_free(out);
    }
    return status;
}

xmp_status xmp_roster_remove(xmp_txn *tx, const char *owner,
                             const char *contact, bool *removed,
                             xmp_error *err)
{
    if (removed) {
        *removed = false;
    }
    if (!tx || !removed || !roster_nonempty(owner) ||
        !roster_nonempty(contact)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->roster_remove) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->roster_remove(tx, owner, contact, removed, err);
    if (status != XMP_OK) {
        *removed = false;
    }
    return status;
}

xmp_status xmp_roster_set_state(xmp_txn *tx, const char *owner,
                                const char *contact,
                                xmp_roster_subscription subscription,
                                bool ask_subscribe, xmp_error *err)
{
    if (!tx || !roster_nonempty(owner) || !roster_nonempty(contact) ||
        (unsigned)subscription > (unsigned)XMP_ROSTER_BOTH) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->roster_set_state) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    return tx->ops->roster_set_state(tx, owner, contact, subscription,
                                     ask_subscribe, err);
}

xmp_status xmp_roster_pending_add(xmp_txn *tx, const char *owner,
                                  const char *contact, xmp_error *err)
{
    if (!tx || !roster_nonempty(owner) || !roster_nonempty(contact)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->roster_pending_add) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    return tx->ops->roster_pending_add(tx, owner, contact, err);
}

xmp_status xmp_roster_pending_remove(xmp_txn *tx, const char *owner,
                                     const char *contact, bool *removed,
                                     xmp_error *err)
{
    if (removed) {
        *removed = false;
    }
    if (!tx || !removed || !roster_nonempty(owner) ||
        !roster_nonempty(contact)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->roster_pending_remove) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->roster_pending_remove(tx, owner, contact, removed, err);
    if (status != XMP_OK) {
        *removed = false;
    }
    return status;
}

xmp_status xmp_roster_pending_list(xmp_txn *tx, const char *owner,
                                   xmp_string_list *out, xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out || !roster_nonempty(owner)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->roster_pending_list) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->roster_pending_list(tx, owner, out, err);
    if (status != XMP_OK) {
        xmp_string_list_free(out);
    }
    return status;
}

xmp_status xmp_mam_prefs_get(xmp_txn *tx, const char *owner,
                             xmp_mam_prefs *out, bool *found,
                             xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (found) {
        *found = false;
    }
    if (!tx || !out || !found || !roster_nonempty(owner)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->mam_prefs_get) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->mam_prefs_get(tx, owner, out, found, err);
    if (status != XMP_OK) {
        xmp_mam_prefs_free(out);
        *found = false;
    }
    return status;
}

xmp_status xmp_mam_prefs_set(xmp_txn *tx, const char *owner,
                             const xmp_mam_prefs *prefs, xmp_error *err)
{
    if (!tx || !prefs || !roster_nonempty(owner) ||
        (unsigned)prefs->default_pref > (unsigned)XMP_MAM_DEFAULT_ROSTER) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->mam_prefs_set) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    return tx->ops->mam_prefs_set(tx, owner, prefs, err);
}
