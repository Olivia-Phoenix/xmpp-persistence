#ifndef XMPP_PERSISTENCE_H
#define XMPP_PERSISTENCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XMP_VERSION_STRING "0.1.0"
#define XMP_UID_LEN 36
#define XMP_UID_BUF 37
#define XMP_MAX_PAGE 1000
#define XMP_MAX_ROOM_FIELDS 256
#define XMP_ERROR_ID_MAX 3200

typedef struct xmp_persistence xmp_persistence;
typedef struct xmp_txn xmp_txn;

const char *xmp_version(void);

typedef enum {
    XMP_OK = 0,
    XMP_NOT_FOUND,
    XMP_INVALID_ARGUMENT,
    XMP_WRONG_STATE,
    XMP_UNAVAILABLE,
    XMP_NO_MEMORY
} xmp_status;

typedef enum {
    XMP_NF_NONE = 0,
    XMP_NF_CURSOR,
    XMP_NF_FILTER,
    XMP_NF_ROOM,
    XMP_NF_UID,
    XMP_NF_ARCHIVE,
    XMP_NF_ITEM
} xmp_not_found_kind;

typedef struct {
    xmp_status code;
    xmp_not_found_kind kind;
    char id[XMP_ERROR_ID_MAX];
} xmp_error;

void xmp_error_clear(xmp_error *err);

typedef enum {
    XMP_KIND_CHAT = 0,
    XMP_KIND_GROUPCHAT = 1
} xmp_kind;

typedef struct {
    const uint8_t *data;
    size_t len;
} xmp_bytes;

typedef struct {
    uint8_t *data;
    size_t len;
} xmp_owned_bytes;

typedef struct {
    const char *archive;
    char uid[XMP_UID_BUF];
} xmp_mirror_ref;

typedef struct {
    xmp_kind kind;
    const char *with_jid;
    int64_t ts;
    xmp_bytes stanza;
    const char *body;
    const xmp_mirror_ref *mirror_of;
    /* true stores the row as a pending offline message for `archive`. */
    bool offline;
    /* true stores a pending offline row hidden from page/bounds that
     * offline_take delivers once and then deletes; requires offline == true. */
    bool hidden;
} xmp_new_message;

typedef struct {
    bool stored;
    int64_t ts;
} xmp_append_result;

typedef struct {
    char uid[XMP_UID_BUF];
    int64_t ts;
    char *with_jid;
    char *body;
    xmp_owned_bytes stanza;
} xmp_archived_message;

typedef struct {
    xmp_archived_message *items;
    size_t count;
    bool complete;
    bool has_items;
    char first_uid[XMP_UID_BUF];
    char last_uid[XMP_UID_BUF];
} xmp_archive_page;

void xmp_archive_page_free(xmp_archive_page *page);

typedef struct {
    char first_uid[XMP_UID_BUF];
    int64_t first_ts;
    char last_uid[XMP_UID_BUF];
    int64_t last_ts;
} xmp_archive_bounds;

typedef enum {
    XMP_GC_NONE = 0,
    XMP_GC_EXCLUDE = 1,
    XMP_GC_INCLUDE = 2
} xmp_groupchat_filter;

typedef struct {
    const char *with_jid;
    bool has_start;
    int64_t start;
    bool has_end;
    int64_t end;
    const char *const *filter_ids;
    size_t filter_id_count;
    const char *filter_after_id;
    const char *filter_before_id;
    const char *rsm_after;
    const char *rsm_before;
    bool rsm_last_page;
    xmp_groupchat_filter include_groupchat;
    size_t limit;
} xmp_archive_query;

typedef enum {
    XMP_ROOM_LOCKED = 0,
    XMP_ROOM_ACTIVE = 1
} xmp_room_state;

typedef struct {
    char *jid;
    char *archive;
    xmp_room_state state;
    char *subject;
    bool has_subject_changed_ts;
    int64_t subject_changed_ts;
    int64_t created_ts;
    bool has_config_deadline_ts;
    int64_t config_deadline_ts;
} xmp_room;

void xmp_room_free(xmp_room *room);

typedef struct {
    xmp_room *items;
    size_t count;
} xmp_room_list;

void xmp_room_list_free(xmp_room_list *list);

typedef struct {
    char *var;
    char *value;
} xmp_room_field;

typedef struct {
    xmp_room_field *items;
    size_t count;
} xmp_room_fields;

void xmp_room_fields_free(xmp_room_fields *fields);

typedef struct {
    char **items;
    size_t count;
} xmp_string_list;

void xmp_string_list_free(xmp_string_list *list);

typedef enum {
    XMP_MAM_DEFAULT_ALWAYS = 0,
    XMP_MAM_DEFAULT_NEVER,
    XMP_MAM_DEFAULT_ROSTER
} xmp_mam_default;

typedef struct {
    xmp_mam_default default_pref;
    xmp_string_list always;
    xmp_string_list never;
} xmp_mam_prefs;

void xmp_mam_prefs_free(xmp_mam_prefs *prefs);

typedef enum {
    XMP_AFF_NONE = 0,
    XMP_AFF_OWNER,
    XMP_AFF_ADMIN,
    XMP_AFF_MEMBER,
    XMP_AFF_OUTCAST
} xmp_affiliation;

typedef enum {
    XMP_NICK_KEEP = 0,
    XMP_NICK_CLEAR,
    XMP_NICK_SET
} xmp_nick_action;

typedef struct {
    char *jid;
    xmp_affiliation affiliation;
    char *reserved_nick;
} xmp_affiliation_entry;

typedef struct {
    xmp_affiliation_entry *items;
    size_t count;
} xmp_affiliation_list;

void xmp_affiliation_list_free(xmp_affiliation_list *list);

typedef enum {
    XMP_ROLE_NONE = 0,
    XMP_ROLE_MODERATOR,
    XMP_ROLE_PARTICIPANT,
    XMP_ROLE_VISITOR
} xmp_role;

typedef struct {
    char *jid;
    xmp_role role;
} xmp_role_entry;

typedef struct {
    xmp_role_entry *items;
    size_t count;
} xmp_role_list;

void xmp_role_list_free(xmp_role_list *list);

typedef struct {
    char *room;
    int64_t generation;
    char *archive;
    int64_t messages;
    int64_t first_ts;
    int64_t last_ts;
} xmp_orphan_archive;

typedef struct {
    xmp_orphan_archive *items;
    size_t count;
} xmp_orphan_list;

void xmp_orphan_list_free(xmp_orphan_list *list);

typedef struct {
    char *target;
    int64_t moved;
    int64_t mirrors;
} xmp_graft_result;

void xmp_graft_result_free(xmp_graft_result *result);

/* xmp_close releases the caller's handle reference. An open transaction keeps
 * the backend and process lock alive until it is committed or rolled back;
 * the transaction remains usable after xmp_close. */
void xmp_close(xmp_persistence *p);
xmp_status xmp_read_begin(xmp_persistence *p, xmp_txn **out, xmp_error *err);
xmp_status xmp_write_begin(xmp_persistence *p, xmp_txn **out, xmp_error *err);
/* xmp_commit always consumes tx, including when it returns an error: on
 * failure it rolls back and frees tx. Never call xmp_rollback(tx) after
 * xmp_commit(tx, ...). xmp_rollback also consumes tx. */
xmp_status xmp_commit(xmp_txn *tx, xmp_error *err);
void xmp_rollback(xmp_txn *tx);

xmp_status xmp_new_uid(xmp_persistence *p, char out[XMP_UID_BUF], xmp_error *err);
xmp_status xmp_append(xmp_txn *tx, const char *archive, const char *uid,
                      const xmp_new_message *entry, xmp_append_result *out,
                      xmp_error *err);
/* In a write transaction, claims pending offline messages of archive in
 * archive (seq) order: selects rows with offline = 1 (hidden or not), at most
 * max_items and at most max_bytes of stored stanza bytes, always including the
 * first returnable pending row when one exists (so a single row larger than
 * max_bytes is still returned), clears offline on non-hidden claimed rows,
 * deletes hidden claimed rows, and returns them in out (same shape as
 * xmp_page: uid, ts, with_jid, body, stanza copy). A pending row with no
 * stanza (redacted) is skipped, not counted or returned: non-hidden rows are
 * cleared and hidden rows are deleted; the first-returnable-row guarantee
 * means a take never returns an empty page with complete = false.
 * out->complete is true iff no pending row (hidden or not) remains for archive
 * after the call; out->has_items and first_uid/last_uid describe the returned
 * items (empty, complete = true when the queue is empty). Hidden rows are
 * ignored by xmp_page and xmp_bounds but remain ordinary rows for xmp_exists,
 * xmp_redact, xmp_trim and xmp_purge_archive.
 * max_items must be >= 1 (clamped to the page maximum); max_bytes must be
 * >= 1. Requires a write transaction (XMP_INVALID_ARGUMENT on a read tx or
 * invalid arguments). On error out is zeroed and the transaction is left for
 * the caller to roll back. */
xmp_status xmp_offline_take(xmp_txn *tx, const char *archive,
                            size_t max_items, size_t max_bytes,
                            xmp_archive_page *out, xmp_error *err);
xmp_status xmp_page(xmp_txn *tx, const char *archive, const xmp_archive_query *q,
                    xmp_archive_page *out, xmp_error *err);
xmp_status xmp_bounds(xmp_txn *tx, const char *archive, xmp_archive_bounds *out,
                      bool *has_bounds, xmp_error *err);
xmp_status xmp_exists(xmp_txn *tx, const char *archive, const char *uid,
                      bool *exists, xmp_error *err);
xmp_status xmp_redact(xmp_txn *tx, const char *archive, const char *uid,
                      bool *redacted, xmp_error *err);
xmp_status xmp_trim(xmp_txn *tx, const char *archive, int64_t keep_since,
                    int64_t *deleted, xmp_error *err);
xmp_status xmp_purge_archive(xmp_txn *tx, const char *archive, int64_t *deleted,
                             xmp_error *err);

xmp_status xmp_room_claim(xmp_txn *tx, const char *jid, const char *owner,
                          int64_t now, int64_t timeout_ms, xmp_room *out,
                          bool *created, xmp_error *err);
xmp_status xmp_room_get(xmp_txn *tx, const char *jid, xmp_room *out, bool *found,
                        xmp_error *err);
xmp_status xmp_room_list_op(xmp_txn *tx, bool filter_state,
                            xmp_room_state state, xmp_room_list *out,
                            xmp_error *err);
/* C shares one namespace for typedefs and functions; xmp_room_list is both
 * the result type and the locked operation name. The function-like macro
 * keeps the callable spelling without renaming the type. */
#define xmp_room_list(...) xmp_room_list_op(__VA_ARGS__)
xmp_status xmp_room_get_config(xmp_txn *tx, const char *jid, xmp_room_fields *out,
                               xmp_error *err);
xmp_status xmp_room_set_config(xmp_txn *tx, const char *jid,
                               const xmp_room_field *fields, size_t field_count,
                               xmp_room *out, xmp_error *err);
xmp_status xmp_room_configure(xmp_txn *tx, const char *jid,
                              const xmp_room_field *fields, size_t field_count,
                              xmp_room *out, xmp_error *err);
xmp_status xmp_room_set_subject(xmp_txn *tx, const char *jid, const char *subject,
                                int64_t now, bool *changed, xmp_error *err);
xmp_status xmp_room_destroy(xmp_txn *tx, const char *jid, bool *destroyed,
                            xmp_error *err);
xmp_status xmp_room_sweep_expired(xmp_txn *tx, int64_t now,
                                  xmp_string_list *removed, xmp_error *err);
xmp_status xmp_room_affiliation(xmp_txn *tx, const char *jid, const char *bare,
                                xmp_affiliation *affiliation, xmp_error *err);
xmp_status xmp_room_set_affiliation(xmp_txn *tx, const char *jid, const char *bare,
                                    xmp_affiliation affiliation,
                                    xmp_nick_action nick_action, const char *nick,
                                    xmp_error *err);
xmp_status xmp_room_list_affiliations(xmp_txn *tx, const char *jid,
                                      xmp_affiliation_list *out, xmp_error *err);
xmp_status xmp_room_role(xmp_txn *tx, const char *jid, const char *bare,
                         xmp_role *role, xmp_error *err);
xmp_status xmp_room_set_role(xmp_txn *tx, const char *jid, const char *bare,
                             xmp_role role, xmp_error *err);
xmp_status xmp_room_list_roles(xmp_txn *tx, const char *jid, xmp_role_list *out,
                               xmp_error *err);

xmp_status xmp_orphan_list_op(xmp_txn *tx, xmp_orphan_list *out,
                              xmp_error *err);
/* Same typedef/function name collision as xmp_room_list above. */
#define xmp_orphan_list(...) xmp_orphan_list_op(__VA_ARGS__)
xmp_status xmp_orphan_delete(xmp_txn *tx, const char *room, int64_t generation,
                             int64_t *deleted, xmp_error *err);
xmp_status xmp_room_graft(xmp_txn *tx, const char *room, int64_t generation,
                          xmp_graft_result *out, xmp_error *err);

typedef enum {
    XMP_ROSTER_NONE = 0,
    XMP_ROSTER_TO = 1,
    XMP_ROSTER_FROM = 2,
    XMP_ROSTER_BOTH = 3
} xmp_roster_subscription;

typedef struct {
    char *jid;                     /* contact bare JID (opaque to the store) */
    char *name;                    /* NULL when absent */
    char **groups;                 /* owned; sorted ascending, unique */
    size_t group_count;
    xmp_roster_subscription subscription;
    bool ask_subscribe;
} xmp_roster_item;

typedef struct {
    xmp_roster_item *items;        /* sorted by jid ascending */
    size_t count;
} xmp_roster_items;

void xmp_roster_item_free(xmp_roster_item *item);
void xmp_roster_items_free(xmp_roster_items *items);

xmp_status xmp_roster_get(xmp_txn *tx, const char *owner, const char *contact,
                          xmp_roster_item *out, bool *found, xmp_error *err);
xmp_status xmp_roster_list(xmp_txn *tx, const char *owner,
                           xmp_roster_items *out, xmp_error *err);
xmp_status xmp_roster_set(xmp_txn *tx, const char *owner, const char *contact,
                          const char *name, const char *const *groups,
                          size_t group_count, xmp_roster_item *out,
                          xmp_error *err);
xmp_status xmp_roster_remove(xmp_txn *tx, const char *owner,
                             const char *contact, bool *removed,
                             xmp_error *err);
xmp_status xmp_roster_set_state(xmp_txn *tx, const char *owner,
                                const char *contact,
                                xmp_roster_subscription subscription,
                                bool ask_subscribe, xmp_error *err);
xmp_status xmp_roster_pending_add(xmp_txn *tx, const char *owner,
                                  const char *contact, xmp_error *err);
xmp_status xmp_roster_pending_remove(xmp_txn *tx, const char *owner,
                                     const char *contact, bool *removed,
                                     xmp_error *err);
xmp_status xmp_roster_pending_list(xmp_txn *tx, const char *owner,
                                   xmp_string_list *out, xmp_error *err);

/* Read or write transaction. Out is zeroed on entry. When no stored row
 * exists, out gets default ALWAYS and empty lists and *found is false;
 * otherwise *found is true. Lists are sorted ascending by jid. */
xmp_status xmp_mam_prefs_get(xmp_txn *tx, const char *owner,
                             xmp_mam_prefs *out, bool *found,
                             xmp_error *err);

/* Write transaction only (XMP_INVALID_ARGUMENT on a read transaction,
 * NULL/invalid arguments, an invalid enum, or an empty/NULL jid). Replaces
 * the owner row and both lists atomically; duplicate jids in a list are
 * collapsed; an input with entries in both lists is accepted here (the
 * server rejects that before calling the store). */
xmp_status xmp_mam_prefs_set(xmp_txn *tx, const char *owner,
                             const xmp_mam_prefs *prefs, xmp_error *err);

#ifdef __cplusplus
}
#endif

#endif
