#ifndef XMP_SQLITE_INTERNAL_H
#define XMP_SQLITE_INTERNAL_H

#include "xmp_internal.h"
#include "xmpp_platform.h"
#include "xmpp_persistence_sqlite.h"

#include "xmpp_sqlite.h"

typedef struct {
    const char *name;
    const char *sql;
} xmp_sqlite_migration;

typedef enum {
    XMP_SQLITE_ORDER_INT = 0,
    XMP_SQLITE_ORDER_TEXT = 1
} xmp_sqlite_order_kind;

typedef struct {
    int64_t integer;
    char text[21];
} xmp_order_key;

typedef struct {
    xs_db *shared;
#ifdef _WIN32
    HANDLE lock_handle;
#else
    int lock_fd;
#endif
    sqlite3 *write_db;
    xp_mutex mutex;
    xp_mutex ref_mutex;
    size_t refs;
    xmp_sqlite_order_kind order_kind;
    sqlite3_stmt *stmt_ts_max;
    sqlite3_stmt *stmt_insert_message;
    sqlite3_stmt *stmt_uid_lookup;
    sqlite3_stmt *stmt_select_seq;
    sqlite3_stmt *stmt_exists;
    sqlite3_stmt *stmt_bounds_first;
    sqlite3_stmt *stmt_bounds_last;
    sqlite3_stmt *stmt_page_asc;
    sqlite3_stmt *stmt_page_desc;
    sqlite3_stmt *stmt_redact;
    sqlite3_stmt *stmt_trim_boundary;
    sqlite3_stmt *stmt_trim_prefix;
    sqlite3_stmt *stmt_delete_archive;
    sqlite3_stmt *stmt_offline_next;
    sqlite3_stmt *stmt_offline_clear;
    sqlite3_stmt *stmt_offline_delete_hidden;
    sqlite3_stmt *stmt_offline_more;

    sqlite3_stmt *stmt_room_insert;
    sqlite3_stmt *stmt_room_gen_select;
    sqlite3_stmt *stmt_room_gen_insert;
    sqlite3_stmt *stmt_room_owner_insert;
    sqlite3_stmt *stmt_room_select;
    sqlite3_stmt *stmt_room_list_all;
    sqlite3_stmt *stmt_room_list_state;
    sqlite3_stmt *stmt_room_state_select;
    sqlite3_stmt *stmt_room_exists;
    sqlite3_stmt *stmt_room_activate;
    sqlite3_stmt *stmt_room_config_delete;
    sqlite3_stmt *stmt_room_config_insert;
    sqlite3_stmt *stmt_room_config_list;
    sqlite3_stmt *stmt_room_subject_select;
    sqlite3_stmt *stmt_room_subject_update;
    sqlite3_stmt *stmt_room_expire_list;
    sqlite3_stmt *stmt_room_expire_delete;
    sqlite3_stmt *stmt_room_destroy;
    sqlite3_stmt *stmt_aff_select;
    sqlite3_stmt *stmt_aff_delete;
    sqlite3_stmt *stmt_aff_upsert;
    sqlite3_stmt *stmt_aff_list;
    sqlite3_stmt *stmt_role_select;
    sqlite3_stmt *stmt_role_delete;
    sqlite3_stmt *stmt_role_upsert;
    sqlite3_stmt *stmt_role_list;

    sqlite3_stmt *stmt_admin_orphan_list;
    sqlite3_stmt *stmt_admin_ledger_select;
    sqlite3_stmt *stmt_admin_live_select;
    sqlite3_stmt *stmt_admin_orphan_delete;
    sqlite3_stmt *stmt_admin_graft_move;
    sqlite3_stmt *stmt_admin_graft_mirrors;

    sqlite3_stmt *stmt_roster_item_get;
    sqlite3_stmt *stmt_roster_item_list;
    sqlite3_stmt *stmt_roster_item_upsert;
    sqlite3_stmt *stmt_roster_item_state;
    sqlite3_stmt *stmt_roster_item_delete;
    sqlite3_stmt *stmt_roster_group_list;
    sqlite3_stmt *stmt_roster_group_delete;
    sqlite3_stmt *stmt_roster_group_insert;
    sqlite3_stmt *stmt_roster_pending_insert;
    sqlite3_stmt *stmt_roster_pending_delete;
    sqlite3_stmt *stmt_roster_pending_list;

    sqlite3_stmt *stmt_prefs_get;
    sqlite3_stmt *stmt_prefs_upsert;
    sqlite3_stmt *stmt_prefs_jids_delete;
    sqlite3_stmt *stmt_prefs_jid_insert;
    sqlite3_stmt *stmt_prefs_jids_list;
} xmp_sqlite_impl;

typedef struct {
    xmp_sqlite_impl *impl;
    sqlite3 *db;
    bool is_write;
} xmp_sqlite_txn;

xmp_status xmp_sqlite_open_variant(const char *path,
                                   xmp_sqlite_order_kind order_kind,
                                   xmp_sqlite_sync_mode sync,
                                   xmp_persistence **out, xmp_error *err);

xmp_sqlite_txn *xmp_sqlite_tx(xmp_txn *tx);
xmp_status xmp_sqlite_map_rc(xmp_error *err, int rc);
xmp_status xmp_sqlite_exec(sqlite3 *db, const char *sql, xmp_error *err);
xmp_status xmp_sqlite_fail(xmp_error *err, xmp_status code);
xmp_status xmp_sqlite_require_write(xmp_txn *tx, xmp_sqlite_txn **state,
                                    xmp_error *err);
xmp_status xmp_sqlite_bind_text(sqlite3_stmt *stmt, int idx, const char *s,
                                xmp_error *err);
xmp_status xmp_sqlite_bind_blob(sqlite3_stmt *stmt, int idx, const void *data,
                                size_t len, xmp_error *err);
xmp_status xmp_sqlite_bind_int64(sqlite3_stmt *stmt, int idx, int64_t value,
                                 xmp_error *err);
xmp_status xmp_sqlite_bind_null(sqlite3_stmt *stmt, int idx, xmp_error *err);
void xmp_stmt_reset(sqlite3_stmt *stmt);
xmp_status xmp_sqlite_prepare_one(sqlite3 *db, const char *sql,
                                  sqlite3_stmt **out, xmp_error *err);
xmp_status xmp_sqlite_acquire_stmt(xmp_sqlite_txn *state,
                                   sqlite3_stmt *write_stmt, const char *sql,
                                   sqlite3_stmt **out, bool *owned,
                                   xmp_error *err);
void xmp_sqlite_release_stmt(sqlite3_stmt *stmt, bool owned);
xmp_status xmp_sqlite_dup_text_column(sqlite3_stmt *stmt, int col,
                                      bool required, char **out,
                                      xmp_error *err);

xmp_status xmp_sqlite_bind_order(sqlite3_stmt *st, int idx,
                                 const xmp_order_key *key,
                                 xmp_sqlite_order_kind kind, xmp_error *err);
void xmp_sqlite_column_order(sqlite3_stmt *st, int col,
                             xmp_sqlite_order_kind kind, xmp_order_key *out);
xmp_status xmp_sqlite_alloc_order(xmp_sqlite_impl *impl, xmp_order_key *out,
                                  xmp_error *err);

xmp_status xmp_sqlite_prepare_archive(xmp_sqlite_impl *impl, xmp_error *err);
void xmp_sqlite_finalize_archive(xmp_sqlite_impl *impl);

xmp_status xmp_sqlite_sp_begin(sqlite3 *db, xmp_error *err);
xmp_status xmp_sqlite_sp_commit(sqlite3 *db, xmp_error *err);
void xmp_sqlite_sp_rollback(sqlite3 *db);

xmp_status xmp_sqlite_prepare_room(xmp_sqlite_impl *impl, xmp_error *err);
void xmp_sqlite_finalize_room(xmp_sqlite_impl *impl);

xmp_status xmp_sqlite_prepare_admin(xmp_sqlite_impl *impl, xmp_error *err);
void xmp_sqlite_finalize_admin(xmp_sqlite_impl *impl);

xmp_status xmp_sqlite_room_load(xmp_sqlite_impl *impl, xmp_sqlite_txn *tx,
                                const char *jid, xmp_room *out, bool *found,
                                xmp_error *err);
xmp_status xmp_sqlite_room_exists(xmp_sqlite_txn *tx, const char *jid,
                                  bool *exists, xmp_error *err);

xmp_status xmp_sqlite_new_uid(xmp_persistence *p, char out[XMP_UID_BUF],
                              xmp_error *err);
xmp_status xmp_sqlite_append(xmp_txn *tx, const char *archive, const char *uid,
                             const xmp_new_message *entry,
                             xmp_append_result *out, xmp_error *err);
xmp_status xmp_sqlite_offline_take(xmp_txn *tx, const char *archive,
                                   size_t max_items, size_t max_bytes,
                                   xmp_archive_page *out, xmp_error *err);
xmp_status xmp_sqlite_page(xmp_txn *tx, const char *archive,
                           const xmp_archive_query *q, xmp_archive_page *out,
                           xmp_error *err);
xmp_status xmp_sqlite_bounds(xmp_txn *tx, const char *archive,
                             xmp_archive_bounds *out, bool *has_bounds,
                             xmp_error *err);
xmp_status xmp_sqlite_exists(xmp_txn *tx, const char *archive, const char *uid,
                             bool *exists, xmp_error *err);
xmp_status xmp_sqlite_redact(xmp_txn *tx, const char *archive, const char *uid,
                             bool *redacted, xmp_error *err);
xmp_status xmp_sqlite_trim(xmp_txn *tx, const char *archive,
                           int64_t keep_since, int64_t *deleted,
                           xmp_error *err);
xmp_status xmp_sqlite_purge_archive(xmp_txn *tx, const char *archive,
                                    int64_t *deleted, xmp_error *err);

xmp_status xmp_sqlite_room_claim(xmp_txn *tx, const char *jid,
                                 const char *owner, int64_t now,
                                 int64_t timeout_ms, xmp_room *out,
                                 bool *created, xmp_error *err);
xmp_status xmp_sqlite_room_get(xmp_txn *tx, const char *jid, xmp_room *out,
                               bool *found, xmp_error *err);
xmp_status xmp_sqlite_room_list(xmp_txn *tx, bool filter_state,
                                xmp_room_state state, xmp_room_list *out,
                                xmp_error *err);
xmp_status xmp_sqlite_room_get_config(xmp_txn *tx, const char *jid,
                                      xmp_room_fields *out, xmp_error *err);
xmp_status xmp_sqlite_room_set_config(xmp_txn *tx, const char *jid,
                                      const xmp_room_field *fields,
                                      size_t field_count, xmp_room *out,
                                      xmp_error *err);
xmp_status xmp_sqlite_room_configure(xmp_txn *tx, const char *jid,
                                     const xmp_room_field *fields,
                                     size_t field_count, xmp_room *out,
                                     xmp_error *err);
xmp_status xmp_sqlite_room_set_subject(xmp_txn *tx, const char *jid,
                                       const char *subject, int64_t now,
                                       bool *changed, xmp_error *err);
xmp_status xmp_sqlite_room_destroy(xmp_txn *tx, const char *jid,
                                   bool *destroyed, xmp_error *err);
xmp_status xmp_sqlite_room_sweep_expired(xmp_txn *tx, int64_t now,
                                         xmp_string_list *removed,
                                         xmp_error *err);
xmp_status xmp_sqlite_room_affiliation(xmp_txn *tx, const char *jid,
                                       const char *bare,
                                       xmp_affiliation *affiliation,
                                       xmp_error *err);
xmp_status xmp_sqlite_room_set_affiliation(xmp_txn *tx, const char *jid,
                                           const char *bare,
                                           xmp_affiliation affiliation,
                                           xmp_nick_action nick_action,
                                           const char *nick, xmp_error *err);
xmp_status xmp_sqlite_room_list_affiliations(xmp_txn *tx, const char *jid,
                                             xmp_affiliation_list *out,
                                             xmp_error *err);
xmp_status xmp_sqlite_room_role(xmp_txn *tx, const char *jid,
                                const char *bare, xmp_role *role,
                                xmp_error *err);
xmp_status xmp_sqlite_room_set_role(xmp_txn *tx, const char *jid,
                                    const char *bare, xmp_role role,
                                    xmp_error *err);
xmp_status xmp_sqlite_room_list_roles(xmp_txn *tx, const char *jid,
                                      xmp_role_list *out, xmp_error *err);

xmp_status xmp_sqlite_orphan_list(xmp_txn *tx, xmp_orphan_list *out,
                                  xmp_error *err);
xmp_status xmp_sqlite_orphan_delete(xmp_txn *tx, const char *room,
                                    int64_t generation, int64_t *deleted,
                                    xmp_error *err);
xmp_status xmp_sqlite_room_graft(xmp_txn *tx, const char *room,
                                 int64_t generation, xmp_graft_result *out,
                                 xmp_error *err);

xmp_status xmp_sqlite_prepare_roster(xmp_sqlite_impl *impl, xmp_error *err);
void xmp_sqlite_finalize_roster(xmp_sqlite_impl *impl);

xmp_status xmp_sqlite_roster_get(xmp_txn *tx, const char *owner,
                                 const char *contact, xmp_roster_item *out,
                                 bool *found, xmp_error *err);
xmp_status xmp_sqlite_roster_list(xmp_txn *tx, const char *owner,
                                  xmp_roster_items *out, xmp_error *err);
xmp_status xmp_sqlite_roster_set(xmp_txn *tx, const char *owner,
                                 const char *contact, const char *name,
                                 const char *const *groups,
                                 size_t group_count, xmp_roster_item *out,
                                 xmp_error *err);
xmp_status xmp_sqlite_roster_remove(xmp_txn *tx, const char *owner,
                                    const char *contact, bool *removed,
                                    xmp_error *err);
xmp_status xmp_sqlite_roster_set_state(xmp_txn *tx, const char *owner,
                                       const char *contact,
                                       xmp_roster_subscription subscription,
                                       bool ask_subscribe, xmp_error *err);
xmp_status xmp_sqlite_roster_pending_add(xmp_txn *tx, const char *owner,
                                         const char *contact, xmp_error *err);
xmp_status xmp_sqlite_roster_pending_remove(xmp_txn *tx, const char *owner,
                                            const char *contact,
                                            bool *removed, xmp_error *err);
xmp_status xmp_sqlite_roster_pending_list(xmp_txn *tx, const char *owner,
                                          xmp_string_list *out,
                                          xmp_error *err);

xmp_status xmp_sqlite_prepare_prefs(xmp_sqlite_impl *impl, xmp_error *err);
void xmp_sqlite_finalize_prefs(xmp_sqlite_impl *impl);
xmp_status xmp_sqlite_mam_prefs_get(xmp_txn *tx, const char *owner,
                                    xmp_mam_prefs *out, bool *found,
                                    xmp_error *err);
xmp_status xmp_sqlite_mam_prefs_set(xmp_txn *tx, const char *owner,
                                    const xmp_mam_prefs *prefs,
                                    xmp_error *err);

#endif
