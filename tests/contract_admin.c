#include "contract.h"
#include "test_support.h"
#include "xmpp_persistence.h"

#include <stdio.h>
#include <string.h>

static int append_exact(xmp_txn *tx, const char *archive,
                        char uid_out[XMP_UID_BUF], unsigned uid_n,
                        const char *with_jid, int64_t ts, xmp_kind kind,
                        const char *stanza, const char *body,
                        const char *origin_archive, const char *origin_uid)
{
    xmp_test_uid(uid_out, uid_n);
    xmp_new_message m;
    memset(&m, 0, sizeof(m));
    m.kind = kind;
    m.with_jid = with_jid;
    m.ts = ts;
    m.stanza.data = (const uint8_t *)stanza;
    m.stanza.len = strlen(stanza);
    m.body = body;
    xmp_mirror_ref ref;
    if (origin_archive || origin_uid) {
        if (!origin_archive || !origin_uid) {
            return 1;
        }
        memset(&ref, 0, sizeof(ref));
        ref.archive = origin_archive;
        snprintf(ref.uid, sizeof(ref.uid), "%s", origin_uid);
        m.mirror_of = &ref;
    }
    xmp_append_result r;
    xmp_error e;
    xmp_status status = xmp_append(tx, archive, uid_out, &m, &r, &e);
    if (status != XMP_OK || !r.stored) {
        return 1;
    }
    return 0;
}

static const xmp_archived_message *page_find(const xmp_archive_page *pg,
                                             const char *uid)
{
    for (size_t i = 0; i < pg->count; i++) {
        if (strcmp(pg->items[i].uid, uid) == 0) {
            return &pg->items[i];
        }
    }
    return NULL;
}

static int stanza_equals(const xmp_archived_message *m, const char *s)
{
    size_t n = strlen(s);
    if (n == 0) {
        return m->stanza.data == NULL && m->stanza.len == 0;
    }
    return m->stanza.data != NULL && m->stanza.len == n &&
           memcmp(m->stanza.data, s, n) == 0;
}

static int orphan_list_is_zeroed(const xmp_orphan_list *list)
{
    return list->items == NULL && list->count == 0;
}

static int graft_result_is_zeroed(const xmp_graft_result *result)
{
    return result->target == NULL && result->moved == 0 &&
           result->mirrors == 0;
}

static int check_orphan(const xmp_orphan_archive *o, const char *room,
                        int64_t generation, const char *archive,
                        int64_t messages, int64_t first_ts, int64_t last_ts)
{
    return o->room != NULL && strcmp(o->room, room) == 0 &&
           o->generation == generation && o->archive != NULL &&
           strcmp(o->archive, archive) == 0 && o->messages == messages &&
           o->first_ts == first_ts && o->last_ts == last_ts;
}

static int test_orphan_list_lifecycle_and_filters(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_orphan_list list;
    xmp_room room;
    bool created = false;
    bool destroyed = false;
    char a[XMP_UID_BUF], bb[XMP_UID_BUF], c[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "admin-orphan-list", &db, &p) == XMP_OK);

    xmp_txn *tx = xmp_test_read(p);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(orphan_list_is_zeroed(&list));
    xmp_orphan_list_free(&list);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#1") == 0);
    xmp_room_free(&room);
    XMP_CHECK(append_exact(tx, "r@muc#1", a, 101, "sender@x", 100,
                           XMP_KIND_GROUPCHAT, "<message>A</message>", "a",
                           NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "r@muc#1", bb, 102, "sender@x", 200,
                           XMP_KIND_GROUPCHAT, "<message>B</message>", "b",
                           NULL, NULL) == 0);
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL);
    XMP_CHECK(check_orphan(&list.items[0], "r@muc", 1, "r@muc#1", 2, 100,
                           200));
    xmp_orphan_list_free(&list);
    XMP_CHECK(orphan_list_is_zeroed(&list));
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 200, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#2") == 0);
    xmp_room_free(&room);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL);
    XMP_CHECK(check_orphan(&list.items[0], "r@muc", 1, "r@muc#1", 2, 100,
                           200));
    xmp_orphan_list_free(&list);
    XMP_CHECK(append_exact(tx, "r@muc#2", c, 103, "sender@x", 300,
                           XMP_KIND_GROUPCHAT, "<message>C</message>", "c",
                           NULL, NULL) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL);
    XMP_CHECK(check_orphan(&list.items[0], "r@muc", 1, "r@muc#1", 2, 100,
                           200));
    xmp_orphan_list_free(&list);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "empty@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "empty@muc#1") == 0);
    xmp_room_free(&room);
    xmp_string_list removed;
    memset(&removed, 0, sizeof(removed));
    XMP_CHECK(xmp_room_sweep_expired(tx, 150, &removed, &e) == XMP_OK);
    XMP_CHECK(removed.count == 1 && removed.items != NULL &&
              strcmp(removed.items[0], "empty@muc") == 0);
    xmp_string_list_free(&removed);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL);
    XMP_CHECK(check_orphan(&list.items[0], "r@muc", 1, "r@muc#1", 2, 100,
                           200));
    xmp_orphan_list_free(&list);
    XMP_CHECK(xmp_room_claim(tx, "empty@muc", "owner@x", 200, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "empty@muc#2") == 0);
    xmp_room_free(&room);
    destroyed = false;
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 2 && list.items != NULL);
    XMP_CHECK(check_orphan(&list.items[0], "r@muc", 1, "r@muc#1", 2, 100,
                           200));
    XMP_CHECK(check_orphan(&list.items[1], "r@muc", 2, "r@muc#2", 1, 300,
                           300));
    xmp_orphan_list_free(&list);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_orphan_delete_guards_and_preserves_mirrors(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_orphan_list list;
    xmp_archive_bounds bounds;
    xmp_archive_query q;
    xmp_archive_page pg;
    bool created = false;
    bool destroyed = false;
    bool has_bounds = false;
    bool exists = true;
    bool redacted = true;
    int64_t deleted = -1;
    char a[XMP_UID_BUF], bb[XMP_UID_BUF], m[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "admin-orphan-delete", &db, &p) == XMP_OK);

    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);
    XMP_CHECK(append_exact(tx, "r@muc#1", a, 201, "sender@x", 100,
                           XMP_KIND_GROUPCHAT, "<message>R1</message>", "r1",
                           NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "r@muc#1", bb, 202, "sender@x", 200,
                           XMP_KIND_GROUPCHAT, "<message>R2</message>", "r2",
                           NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "alice@x", m, 203, "r@muc", 100,
                           XMP_KIND_GROUPCHAT, "mirror", "m", "r@muc#1",
                           a) == 0);
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 200, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#2") == 0);
    xmp_room_free(&room);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    deleted = -1;
    XMP_CHECK(xmp_orphan_delete(tx, "r@muc", 1, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 2);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    has_bounds = true;
    XMP_CHECK(xmp_bounds(tx, "r@muc#1", &bounds, &has_bounds, &e) == XMP_OK);
    XMP_CHECK(!has_bounds && bounds.first_uid[0] == '\0' &&
              bounds.last_uid[0] == '\0');
    exists = true;
    XMP_CHECK(xmp_exists(tx, "r@muc#1", a, &exists, &e) == XMP_OK);
    XMP_CHECK(!exists);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_after = a;
    memset(&pg, 0xAB, sizeof(pg));
    xmp_error_clear(&e);
    XMP_CHECK(xmp_page(tx, "r@muc#1", &q, &pg, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_CURSOR &&
              strcmp(e.id, a) == 0);
    XMP_CHECK(pg.count == 0 && pg.items == NULL);
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    const xmp_archived_message *mirror = page_find(&pg, m);
    XMP_CHECK(mirror != NULL && mirror->body != NULL &&
              strcmp(mirror->body, "m") == 0 &&
              stanza_equals(mirror, "mirror"));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    redacted = true;
    XMP_CHECK(xmp_redact(tx, "r@muc#1", a, &redacted, &e) == XMP_OK);
    XMP_CHECK(!redacted);
    deleted = -1;
    XMP_CHECK(xmp_orphan_delete(tx, "r@muc", 1, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 0);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_orphan_delete(tx, "r@muc", 2, &deleted, &e) ==
              XMP_WRONG_STATE);
    XMP_CHECK(e.code == XMP_WRONG_STATE);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_orphan_delete(tx, "r@muc", 3, &deleted, &e) ==
              XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ARCHIVE &&
              strcmp(e.id, "r@muc#3") == 0);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_orphan_delete(tx, "z@muc", 1, &deleted, &e) ==
              XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ARCHIVE &&
              strcmp(e.id, "z@muc#1") == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    mirror = page_find(&pg, m);
    XMP_CHECK(mirror != NULL && mirror->body == NULL &&
              stanza_equals(mirror, ""));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    destroyed = false;
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 300, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#3") == 0);
    xmp_room_free(&room);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(orphan_list_is_zeroed(&list));
    xmp_orphan_list_free(&list);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int capture_room_state(xmp_txn *tx, const char *jid, xmp_room *room,
                              xmp_room_fields *fields,
                              xmp_affiliation_list *affs, xmp_role_list *roles)
{
    xmp_error e;
    bool found = false;
    memset(room, 0, sizeof(*room));
    memset(fields, 0, sizeof(*fields));
    memset(affs, 0, sizeof(*affs));
    memset(roles, 0, sizeof(*roles));
    if (xmp_room_get(tx, jid, room, &found, &e) != XMP_OK || !found) {
        return 1;
    }
    if (xmp_room_get_config(tx, jid, fields, &e) != XMP_OK) {
        return 1;
    }
    if (xmp_room_list_affiliations(tx, jid, affs, &e) != XMP_OK) {
        return 1;
    }
    if (xmp_room_list_roles(tx, jid, roles, &e) != XMP_OK) {
        return 1;
    }
    return 0;
}

static int room_state_equal(const xmp_room *a, const xmp_room *b)
{
    if ((a->jid == NULL) != (b->jid == NULL) ||
        (a->jid && strcmp(a->jid, b->jid) != 0) ||
        (a->archive == NULL) != (b->archive == NULL) ||
        (a->archive && strcmp(a->archive, b->archive) != 0) ||
        a->state != b->state ||
        (a->subject == NULL) != (b->subject == NULL) ||
        (a->subject && strcmp(a->subject, b->subject) != 0) ||
        a->has_subject_changed_ts != b->has_subject_changed_ts ||
        a->subject_changed_ts != b->subject_changed_ts ||
        a->created_ts != b->created_ts ||
        a->has_config_deadline_ts != b->has_config_deadline_ts ||
        a->config_deadline_ts != b->config_deadline_ts) {
        return 0;
    }
    return 1;
}

static int room_aux_equal(const xmp_room_fields *fa,
                          const xmp_room_fields *fb,
                          const xmp_affiliation_list *aa,
                          const xmp_affiliation_list *ab,
                          const xmp_role_list *ra, const xmp_role_list *rb)
{
    if (fa->count != fb->count || aa->count != ab->count ||
        ra->count != rb->count) {
        return 0;
    }
    for (size_t i = 0; i < fa->count; i++) {
        if (strcmp(fa->items[i].var, fb->items[i].var) != 0 ||
            strcmp(fa->items[i].value, fb->items[i].value) != 0) {
            return 0;
        }
    }
    for (size_t i = 0; i < aa->count; i++) {
        if (strcmp(aa->items[i].jid, ab->items[i].jid) != 0 ||
            aa->items[i].affiliation != ab->items[i].affiliation ||
            (aa->items[i].reserved_nick == NULL) !=
                (ab->items[i].reserved_nick == NULL) ||
            (aa->items[i].reserved_nick &&
             strcmp(aa->items[i].reserved_nick,
                    ab->items[i].reserved_nick) != 0)) {
            return 0;
        }
    }
    for (size_t i = 0; i < ra->count; i++) {
        if (strcmp(ra->items[i].jid, rb->items[i].jid) != 0 ||
            ra->items[i].role != rb->items[i].role) {
            return 0;
        }
    }
    return 1;
}

static int test_room_graft_merges_in_order_and_repoints_mirrors(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_orphan_list list;
    xmp_graft_result result;
    xmp_archive_bounds bounds;
    xmp_archive_query q;
    xmp_archive_page pg;
    bool created = false;
    bool destroyed = false;
    bool changed = false;
    bool has_bounds = false;
    bool redacted = false;
    xmp_room_field field = { "muc#roomconfig_persistentroom", "1" };
    char a[XMP_UID_BUF], bb[XMP_UID_BUF], c[XMP_UID_BUF], m[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "admin-graft", &db, &p) == XMP_OK);

    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);
    XMP_CHECK(append_exact(tx, "r@muc#1", a, 301, "sender@x", 100,
                           XMP_KIND_GROUPCHAT, "blobA", "a", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "r@muc#1", bb, 302, "sender@x", 200,
                           XMP_KIND_GROUPCHAT, "blobB", "b", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "alice@x", m, 303, "r@muc", 100,
                           XMP_KIND_GROUPCHAT, "mirrorA", "mA", "r@muc#1",
                           a) == 0);
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 200, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#2") == 0);
    xmp_room_free(&room);
    XMP_CHECK(append_exact(tx, "r@muc#2", c, 304, "sender@x", 300,
                           XMP_KIND_GROUPCHAT, "blobC", "c", NULL, NULL) == 0);
    XMP_CHECK(xmp_room_set_config(tx, "r@muc", &field, 1, &room, &e) ==
              XMP_OK);
    XMP_CHECK(room.state == XMP_ROOM_ACTIVE);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_set_subject(tx, "r@muc", "topic", 500, &changed, &e) ==
              XMP_OK);
    XMP_CHECK(changed);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "admin@x", XMP_AFF_ADMIN,
                                       XMP_NICK_SET, "adm", &e) == XMP_OK);
    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "admin@x", XMP_ROLE_MODERATOR,
                                &e) == XMP_OK);
    xmp_test_commit(tx);

    xmp_room before_room;
    xmp_room_fields before_fields;
    xmp_affiliation_list before_affs;
    xmp_role_list before_roles;
    tx = xmp_test_read(p);
    XMP_CHECK(capture_room_state(tx, "r@muc", &before_room, &before_fields,
                                 &before_affs, &before_roles) == 0);
    XMP_CHECK(before_room.state == XMP_ROOM_ACTIVE);
    XMP_CHECK(before_fields.count == 1 && before_affs.count == 2 &&
              before_roles.count == 1);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&result, 0xAB, sizeof(result));
    XMP_CHECK(xmp_room_graft(tx, "r@muc", 1, &result, &e) == XMP_OK);
    XMP_CHECK(result.target != NULL &&
              strcmp(result.target, "r@muc#2") == 0 && result.moved == 2 &&
              result.mirrors == 1);
    xmp_graft_result_free(&result);
    XMP_CHECK(graft_result_is_zeroed(&result));
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "r@muc#2", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.items != NULL);
    XMP_CHECK(strcmp(pg.items[0].uid, a) == 0 && pg.items[0].ts == 100 &&
              strcmp(pg.items[0].body, "a") == 0 &&
              stanza_equals(&pg.items[0], "blobA"));
    XMP_CHECK(strcmp(pg.items[1].uid, bb) == 0 && pg.items[1].ts == 200 &&
              strcmp(pg.items[1].body, "b") == 0 &&
              stanza_equals(&pg.items[1], "blobB"));
    XMP_CHECK(strcmp(pg.items[2].uid, c) == 0 && pg.items[2].ts == 300 &&
              strcmp(pg.items[2].body, "c") == 0 &&
              stanza_equals(&pg.items[2], "blobC"));
    xmp_archive_page_free(&pg);

    has_bounds = false;
    XMP_CHECK(xmp_bounds(tx, "r@muc#2", &bounds, &has_bounds, &e) == XMP_OK);
    XMP_CHECK(has_bounds && strcmp(bounds.first_uid, a) == 0 &&
              bounds.first_ts == 100 && strcmp(bounds.last_uid, c) == 0 &&
              bounds.last_ts == 300);
    has_bounds = true;
    XMP_CHECK(xmp_bounds(tx, "r@muc#1", &bounds, &has_bounds, &e) == XMP_OK);
    XMP_CHECK(!has_bounds);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_after = a;
    XMP_CHECK(xmp_page(tx, "r@muc#2", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.items != NULL &&
              strcmp(pg.items[0].uid, bb) == 0 &&
              strcmp(pg.items[1].uid, c) == 0);
    xmp_archive_page_free(&pg);

    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(orphan_list_is_zeroed(&list));
    xmp_orphan_list_free(&list);

    xmp_room after_room;
    xmp_room_fields after_fields;
    xmp_affiliation_list after_affs;
    xmp_role_list after_roles;
    XMP_CHECK(capture_room_state(tx, "r@muc", &after_room, &after_fields,
                                 &after_affs, &after_roles) == 0);
    XMP_CHECK(room_state_equal(&before_room, &after_room));
    XMP_CHECK(room_aux_equal(&before_fields, &after_fields, &before_affs,
                             &after_affs, &before_roles, &after_roles));
    xmp_room_free(&before_room);
    xmp_room_fields_free(&before_fields);
    xmp_affiliation_list_free(&before_affs);
    xmp_role_list_free(&before_roles);
    xmp_room_free(&after_room);
    xmp_room_fields_free(&after_fields);
    xmp_affiliation_list_free(&after_affs);
    xmp_role_list_free(&after_roles);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&result, 0xAB, sizeof(result));
    XMP_CHECK(xmp_room_graft(tx, "r@muc", 1, &result, &e) == XMP_OK);
    XMP_CHECK(result.target != NULL &&
              strcmp(result.target, "r@muc#2") == 0 && result.moved == 0 &&
              result.mirrors == 0);
    xmp_graft_result_free(&result);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    redacted = false;
    XMP_CHECK(xmp_redact(tx, "r@muc#2", a, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    const xmp_archived_message *mirror = page_find(&pg, m);
    XMP_CHECK(mirror != NULL && mirror->body == NULL &&
              stanza_equals(mirror, ""));
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "r@muc#2", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.items != NULL);
    XMP_CHECK(strcmp(pg.items[0].uid, a) == 0 && pg.items[0].body == NULL &&
              stanza_equals(&pg.items[0], ""));
    XMP_CHECK(strcmp(pg.items[1].uid, bb) == 0 &&
              stanza_equals(&pg.items[1], "blobB"));
    XMP_CHECK(strcmp(pg.items[2].uid, c) == 0 &&
              stanza_equals(&pg.items[2], "blobC"));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_graft_guards_and_empty_orphan(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_graft_result result;
    xmp_archive_query q;
    xmp_archive_page pg;
    bool created = false;
    bool destroyed = false;
    char c[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "admin-graft-guards", &db, &p) == XMP_OK);

    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "nolive@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_destroy(tx, "nolive@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    memset(&result, 0xAB, sizeof(result));
    xmp_error_clear(&e);
    XMP_CHECK(xmp_room_graft(tx, "nolive@muc", 1, &result, &e) ==
              XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ROOM &&
              strcmp(e.id, "nolive@muc") == 0);
    XMP_CHECK(graft_result_is_zeroed(&result));

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 200, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#2") == 0);
    xmp_room_free(&room);

    memset(&result, 0xAB, sizeof(result));
    xmp_error_clear(&e);
    XMP_CHECK(xmp_room_graft(tx, "r@muc", 2, &result, &e) == XMP_WRONG_STATE);
    XMP_CHECK(e.code == XMP_WRONG_STATE);
    XMP_CHECK(graft_result_is_zeroed(&result));

    xmp_error_clear(&e);
    XMP_CHECK(xmp_room_graft(tx, "r@muc", 9, &result, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ARCHIVE &&
              strcmp(e.id, "r@muc#9") == 0);

    xmp_error_clear(&e);
    XMP_CHECK(xmp_room_graft(tx, "r@muc", 0, &result, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ARCHIVE &&
              strcmp(e.id, "r@muc#0") == 0);

    xmp_error_clear(&e);
    XMP_CHECK(xmp_room_graft(tx, "z@muc", 1, &result, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ARCHIVE &&
              strcmp(e.id, "z@muc#1") == 0);

    XMP_CHECK(xmp_room_claim(tx, "empty@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_destroy(tx, "empty@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    XMP_CHECK(xmp_room_claim(tx, "empty@muc", "owner@x", 200, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "empty@muc#2") == 0);
    xmp_room_free(&room);
    XMP_CHECK(append_exact(tx, "empty@muc#2", c, 401, "sender@x", 300,
                           XMP_KIND_GROUPCHAT, "blobC", "c", NULL, NULL) == 0);

    memset(&result, 0xAB, sizeof(result));
    XMP_CHECK(xmp_room_graft(tx, "empty@muc", 1, &result, &e) == XMP_OK);
    XMP_CHECK(result.target != NULL &&
              strcmp(result.target, "empty@muc#2") == 0 &&
              result.moved == 0 && result.mirrors == 0);
    xmp_graft_result_free(&result);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "empty@muc#2", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.items != NULL &&
              strcmp(pg.items[0].uid, c) == 0 &&
              stanza_equals(&pg.items[0], "blobC"));
    xmp_archive_page_free(&pg);

    memset(&result, 0xAB, sizeof(result));
    xmp_error_clear(&e);
    XMP_CHECK(xmp_room_graft(tx, "r@muc", 1, &result, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(graft_result_is_zeroed(&result));
    int64_t deleted = -1;
    xmp_error_clear(&e);
    XMP_CHECK(xmp_orphan_delete(tx, "r@muc", 1, &deleted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(deleted == 0);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_graft_preserves_non_monotonic_timestamps(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_orphan_list list;
    xmp_graft_result result;
    xmp_archive_bounds bounds;
    xmp_archive_query q;
    xmp_archive_page pg;
    bool created = false;
    bool destroyed = false;
    bool has_bounds = false;
    char o[XMP_UID_BUF], n[XMP_UID_BUF], pp[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "admin-graft-ts", &db, &p) == XMP_OK);

    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);
    XMP_CHECK(append_exact(tx, "r@muc#1", o, 501, "sender@x", 2000,
                           XMP_KIND_GROUPCHAT, "<message>O</message>", "o",
                           NULL, NULL) == 0);
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 200, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#2") == 0);
    xmp_room_free(&room);
    XMP_CHECK(append_exact(tx, "r@muc#2", n, 502, "sender@x", 1000,
                           XMP_KIND_GROUPCHAT, "<message>N</message>", "n",
                           NULL, NULL) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&result, 0xAB, sizeof(result));
    XMP_CHECK(xmp_room_graft(tx, "r@muc", 1, &result, &e) == XMP_OK);
    XMP_CHECK(result.target != NULL &&
              strcmp(result.target, "r@muc#2") == 0 && result.moved == 1 &&
              result.mirrors == 0);
    xmp_graft_result_free(&result);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "r@muc#2", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.items != NULL);
    XMP_CHECK(strcmp(pg.items[0].uid, o) == 0 && pg.items[0].ts == 2000);
    XMP_CHECK(strcmp(pg.items[1].uid, n) == 0 && pg.items[1].ts == 1000);
    xmp_archive_page_free(&pg);

    has_bounds = false;
    XMP_CHECK(xmp_bounds(tx, "r@muc#2", &bounds, &has_bounds, &e) == XMP_OK);
    XMP_CHECK(has_bounds && bounds.first_ts == 2000 &&
              bounds.last_ts == 1000 && strcmp(bounds.first_uid, o) == 0 &&
              strcmp(bounds.last_uid, n) == 0);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.has_start = true;
    q.start = 1500;
    XMP_CHECK(xmp_page(tx, "r@muc#2", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.items != NULL &&
              strcmp(pg.items[0].uid, o) == 0);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    xmp_test_uid(pp, 503);
    xmp_new_message msg = xmp_test_msg("sender@x", 1200, "<message>P</message>",
                                       "p");
    msg.kind = XMP_KIND_GROUPCHAT;
    xmp_append_result ar;
    memset(&ar, 0, sizeof(ar));
    XMP_CHECK(xmp_append(tx, "r@muc#2", pp, &msg, &ar, &e) == XMP_OK);
    XMP_CHECK(ar.stored && ar.ts == 2000);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "r@muc#2", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.items != NULL);
    XMP_CHECK(strcmp(pg.items[0].uid, o) == 0 && pg.items[0].ts == 2000);
    XMP_CHECK(strcmp(pg.items[1].uid, n) == 0 && pg.items[1].ts == 1000);
    XMP_CHECK(strcmp(pg.items[2].uid, pp) == 0 && pg.items[2].ts == 2000);
    xmp_archive_page_free(&pg);

    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(orphan_list_is_zeroed(&list));
    xmp_orphan_list_free(&list);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

int xmp_contract_admin(const xmp_test_backend *b)
{
    if (!b || !b->open) {
        fprintf(stderr, "xmp_contract_admin: invalid backend\n");
        return 1;
    }
    int failures = 0;
    failures += test_orphan_list_lifecycle_and_filters(b) != 0;
    failures += test_orphan_delete_guards_and_preserves_mirrors(b) != 0;
    failures +=
        test_room_graft_merges_in_order_and_repoints_mirrors(b) != 0;
    failures += test_room_graft_guards_and_empty_orphan(b) != 0;
    failures +=
        test_room_graft_preserves_non_monotonic_timestamps(b) != 0;
    if (failures != 0) {
        fprintf(stderr, "%s: %d admin contract test(s) failed\n",
                b->name ? b->name : "backend", failures);
    }
    return failures;
}
