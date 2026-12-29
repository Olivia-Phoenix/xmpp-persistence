#ifndef XMP_INTERNAL_H
#define XMP_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xmpp_persistence.h"

struct xmp_backend_ops {
    void (*close)(xmp_persistence *p);
    xmp_status (*read_begin)(xmp_persistence *p, xmp_txn **out,
                             xmp_error *err);
    xmp_status (*write_begin)(xmp_persistence *p, xmp_txn **out,
                              xmp_error *err);
    xmp_status (*commit)(xmp_txn *tx, xmp_error *err);
    void (*rollback)(xmp_txn *tx);

    xmp_status (*new_uid)(xmp_persistence *p, char out[XMP_UID_BUF],
                          xmp_error *err);
    xmp_status (*append)(xmp_txn *tx, const char *archive, const char *uid,
                         const xmp_new_message *entry, xmp_append_result *out,
                         xmp_error *err);
    xmp_status (*offline_take)(xmp_txn *tx, const char *archive,
                               size_t max_items, size_t max_bytes,
                               xmp_archive_page *out, xmp_error *err);
    xmp_status (*page)(xmp_txn *tx, const char *archive,
                       const xmp_archive_query *q, xmp_archive_page *out,
                       xmp_error *err);
    xmp_status (*bounds)(xmp_txn *tx, const char *archive,
                         xmp_archive_bounds *out, bool *has_bounds,
                         xmp_error *err);
    xmp_status (*exists)(xmp_txn *tx, const char *archive, const char *uid,
                         bool *exists, xmp_error *err);
    xmp_status (*redact)(xmp_txn *tx, const char *archive, const char *uid,
                         bool *redacted, xmp_error *err);
    xmp_status (*trim)(xmp_txn *tx, const char *archive, int64_t keep_since,
                       int64_t *deleted, xmp_error *err);
    xmp_status (*purge_archive)(xmp_txn *tx, const char *archive,
                                int64_t *deleted, xmp_error *err);

    xmp_status (*room_claim)(xmp_txn *tx, const char *jid, const char *owner,
                             int64_t now, int64_t timeout_ms, xmp_room *out,
                             bool *created, xmp_error *err);
    xmp_status (*room_get)(xmp_txn *tx, const char *jid, xmp_room *out,
                           bool *found, xmp_error *err);
    xmp_status (*room_list)(xmp_txn *tx, bool filter_state,
                            xmp_room_state state, xmp_room_list *out,
                            xmp_error *err);
    xmp_status (*room_get_config)(xmp_txn *tx, const char *jid,
                                  xmp_room_fields *out, xmp_error *err);
    xmp_status (*room_set_config)(xmp_txn *tx, const char *jid,
                                  const xmp_room_field *fields,
                                  size_t field_count, xmp_room *out,
                                  xmp_error *err);
    xmp_status (*room_configure)(xmp_txn *tx, const char *jid,
                                 const xmp_room_field *fields,
                                 size_t field_count, xmp_room *out,
                                 xmp_error *err);
    xmp_status (*room_set_subject)(xmp_txn *tx, const char *jid,
                                   const char *subject, int64_t now,
                                   bool *changed, xmp_error *err);
    xmp_status (*room_destroy)(xmp_txn *tx, const char *jid, bool *destroyed,
                               xmp_error *err);
    xmp_status (*room_sweep_expired)(xmp_txn *tx, int64_t now,
                                     xmp_string_list *removed, xmp_error *err);
    xmp_status (*room_affiliation)(xmp_txn *tx, const char *jid,
                                   const char *bare,
                                   xmp_affiliation *affiliation,
                                   xmp_error *err);
    xmp_status (*room_set_affiliation)(xmp_txn *tx, const char *jid,
                                       const char *bare,
                                       xmp_affiliation affiliation,
                                       xmp_nick_action nick_action,
                                       const char *nick, xmp_error *err);
    xmp_status (*room_list_affiliations)(xmp_txn *tx, const char *jid,
                                         xmp_affiliation_list *out,
                                         xmp_error *err);
    xmp_status (*room_role)(xmp_txn *tx, const char *jid, const char *bare,
                            xmp_role *role, xmp_error *err);
    xmp_status (*room_set_role)(xmp_txn *tx, const char *jid, const char *bare,
                                xmp_role role, xmp_error *err);
    xmp_status (*room_list_roles)(xmp_txn *tx, const char *jid,
                                  xmp_role_list *out, xmp_error *err);

    xmp_status (*orphan_list)(xmp_txn *tx, xmp_orphan_list *out,
                              xmp_error *err);
    xmp_status (*orphan_delete)(xmp_txn *tx, const char *room,
                                int64_t generation, int64_t *deleted,
                                xmp_error *err);
    xmp_status (*room_graft)(xmp_txn *tx, const char *room,
                             int64_t generation, xmp_graft_result *out,
                             xmp_error *err);

    xmp_status (*roster_get)(xmp_txn *tx, const char *owner,
                             const char *contact, xmp_roster_item *out,
                             bool *found, xmp_error *err);
    xmp_status (*roster_list)(xmp_txn *tx, const char *owner,
                              xmp_roster_items *out, xmp_error *err);
    xmp_status (*roster_set)(xmp_txn *tx, const char *owner,
                             const char *contact, const char *name,
                             const char *const *groups, size_t group_count,
                             xmp_roster_item *out, xmp_error *err);
    xmp_status (*roster_remove)(xmp_txn *tx, const char *owner,
                                const char *contact, bool *removed,
                                xmp_error *err);
    xmp_status (*roster_set_state)(xmp_txn *tx, const char *owner,
                                   const char *contact,
                                   xmp_roster_subscription subscription,
                                   bool ask_subscribe, xmp_error *err);
    xmp_status (*roster_pending_add)(xmp_txn *tx, const char *owner,
                                     const char *contact, xmp_error *err);
    xmp_status (*roster_pending_remove)(xmp_txn *tx, const char *owner,
                                        const char *contact, bool *removed,
                                        xmp_error *err);
    xmp_status (*roster_pending_list)(xmp_txn *tx, const char *owner,
                                      xmp_string_list *out, xmp_error *err);

    xmp_status (*mam_prefs_get)(xmp_txn *tx, const char *owner,
                                xmp_mam_prefs *out, bool *found,
                                xmp_error *err);
    xmp_status (*mam_prefs_set)(xmp_txn *tx, const char *owner,
                                const xmp_mam_prefs *prefs, xmp_error *err);
};

struct xmp_persistence {
    const struct xmp_backend_ops *ops;
    void *impl;
};

struct xmp_txn {
    const struct xmp_backend_ops *ops;
    void *impl;
    bool is_write;
};

char *xmp_strdup(const char *s);
void *xmp_memdup(const void *data, size_t len);
bool xmp_uid_valid(const char *uid);
/* Ensures *items has room for at least `need` elements of elem_size bytes,
 * doubling from *cap or from `initial` when *cap is 0, with overflow checks.
 * Returns true when *cap >= need; on allocation failure, size overflow or
 * invalid arguments returns false and leaves *items and *cap unchanged. */
bool xmp_grow_array(void **items, size_t *cap, size_t need, size_t elem_size,
                    size_t initial);
/* Builds the room archive id "<room>#<decimal generation>" (D23) into a
 * malloc-owned NUL-terminated string. On failure *out is NULL. */
xmp_status xmp_format_archive(const char *room, int64_t generation,
                              char **out, xmp_error *err);
void xmp_err_set(xmp_error *err, xmp_status code);
void xmp_err_not_found(xmp_error *err, xmp_not_found_kind kind, const char *id);
void xmp_err_no_memory(xmp_error *err);

#endif
