#include "contract.h"
#include "test_support.h"
#include "xmpp_persistence.h"

#include <stdio.h>
#include <string.h>

static int room_is_zeroed(const xmp_room *room)
{
    return room->jid == NULL && room->archive == NULL &&
           room->state == XMP_ROOM_LOCKED && room->subject == NULL &&
           !room->has_subject_changed_ts && room->subject_changed_ts == 0 &&
           room->created_ts == 0 && !room->has_config_deadline_ts &&
           room->config_deadline_ts == 0;
}

static int list_is_zeroed(const xmp_room_list *list)
{
    return list->items == NULL && list->count == 0;
}

static int fields_is_zeroed(const xmp_room_fields *fields)
{
    return fields->items == NULL && fields->count == 0;
}

static int string_list_is_zeroed(const xmp_string_list *list)
{
    return list->items == NULL && list->count == 0;
}

static int aff_list_is_zeroed(const xmp_affiliation_list *list)
{
    return list->items == NULL && list->count == 0;
}

static int role_list_is_zeroed(const xmp_role_list *list)
{
    return list->items == NULL && list->count == 0;
}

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

static int test_room_claim_new_and_idempotent(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    bool created = false;

    XMP_CHECK(xmp_test_open(b, "room-claim", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "harfleur@chat.shakespeare.lit", "owner@x",
                             1000, 500, &room, &created, &e) == XMP_OK);
    XMP_CHECK(created && room.jid != NULL &&
              strcmp(room.jid, "harfleur@chat.shakespeare.lit") == 0);
    XMP_CHECK(room.archive != NULL &&
              strcmp(room.archive, "harfleur@chat.shakespeare.lit#1") == 0);
    XMP_CHECK(room.state == XMP_ROOM_LOCKED && room.subject == NULL);
    XMP_CHECK(!room.has_subject_changed_ts && room.created_ts == 1000);
    XMP_CHECK(room.has_config_deadline_ts && room.config_deadline_ts == 1500);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_claim(tx, "harfleur@chat.shakespeare.lit", "other@x",
                             2000, 999, &room, &created, &e) == XMP_OK);
    XMP_CHECK(!created && room.archive != NULL &&
              strcmp(room.archive, "harfleur@chat.shakespeare.lit#1") == 0);
    XMP_CHECK(room.created_ts == 1000 && room.has_config_deadline_ts &&
              room.config_deadline_ts == 1500);
    xmp_room_free(&room);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_get_and_list(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_list list;
    bool created = false;
    bool found = false;

    XMP_CHECK(xmp_test_open(b, "room-get-list", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    XMP_CHECK(xmp_room_claim(tx, "a@muc", "owner@x", 100, 50, &room, &created,
                             &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_claim(tx, "b@muc", "owner@x", 100, 50, &room, &created,
                             &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_set_config(tx, "b@muc", NULL, 0, &room, &e) == XMP_OK);
    XMP_CHECK(room.state == XMP_ROOM_ACTIVE);
    xmp_room_free(&room);

    memset(&room, 0xAB, sizeof(room));
    found = true;
    XMP_CHECK(xmp_room_get(tx, "z@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(!found && room_is_zeroed(&room));
    xmp_room_free(&room);

    memset(&room, 0xAB, sizeof(room));
    found = false;
    XMP_CHECK(xmp_room_get(tx, "a@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.jid != NULL && strcmp(room.jid, "a@muc") == 0);
    XMP_CHECK(room.state == XMP_ROOM_LOCKED && room.created_ts == 100);
    xmp_room_free(&room);

    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list(tx, false, XMP_ROOM_LOCKED, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 2 && list.items != NULL);
    XMP_CHECK(strcmp(list.items[0].jid, "a@muc") == 0);
    XMP_CHECK(list.items[0].state == XMP_ROOM_LOCKED);
    XMP_CHECK(strcmp(list.items[1].jid, "b@muc") == 0);
    XMP_CHECK(list.items[1].state == XMP_ROOM_ACTIVE);
    xmp_room_list_free(&list);

    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list(tx, true, XMP_ROOM_LOCKED, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL);
    XMP_CHECK(strcmp(list.items[0].jid, "a@muc") == 0);
    xmp_room_list_free(&list);

    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list(tx, true, XMP_ROOM_ACTIVE, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL);
    XMP_CHECK(strcmp(list.items[0].jid, "b@muc") == 0);
    XMP_CHECK(list.items[0].state == XMP_ROOM_ACTIVE);
    xmp_room_list_free(&list);
    XMP_CHECK(list_is_zeroed(&list));

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_generations_across_destroy_and_sweep(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_list list;
    bool created = false;
    bool destroyed = false;
    bool found = false;
    bool has_bounds = false;
    xmp_archive_bounds bounds;
    char r1[XMP_UID_BUF], m1[XMP_UID_BUF], r2[XMP_UID_BUF], m2[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "room-generations", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 1000, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#1") == 0);
    xmp_room_free(&room);

    XMP_CHECK(append_exact(tx, "r@muc#1", r1, 2001, "sender@x", 100,
                           XMP_KIND_GROUPCHAT, "<message>R1</message>",
                           "r1", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "alice@x", m1, 2002, "r@muc", 100,
                           XMP_KIND_GROUPCHAT, "mirror1", "m1", "r@muc#1",
                           r1) == 0);

    destroyed = false;
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner2@x", 2000, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#2") == 0);
    xmp_room_free(&room);

    memset(&bounds, 0xAB, sizeof(bounds));
    has_bounds = true;
    XMP_CHECK(xmp_bounds(tx, "r@muc#2", &bounds, &has_bounds, &e) == XMP_OK);
    XMP_CHECK(!has_bounds && bounds.first_uid[0] == '\0' &&
              bounds.last_uid[0] == '\0' && bounds.first_ts == 0 &&
              bounds.last_ts == 0);

    has_bounds = false;
    XMP_CHECK(xmp_bounds(tx, "r@muc#1", &bounds, &has_bounds, &e) == XMP_OK);
    XMP_CHECK(has_bounds && strcmp(bounds.first_uid, r1) == 0 &&
              bounds.first_ts == 100 && strcmp(bounds.last_uid, r1) == 0 &&
              bounds.last_ts == 100);

    XMP_CHECK(append_exact(tx, "r@muc#2", r2, 2003, "sender@x", 200,
                           XMP_KIND_GROUPCHAT, "<message>R2</message>",
                           "r2", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "alice@x", m2, 2004, "r@muc", 200,
                           XMP_KIND_GROUPCHAT, "mirror2", "m2", "r@muc#2",
                           r2) == 0);

    bool redacted = false;
    XMP_CHECK(xmp_redact(tx, "r@muc#2", r2, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "r@muc#2", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && strcmp(pg.items[0].uid, r2) == 0);
    XMP_CHECK(pg.items[0].body == NULL && pg.items[0].stanza.data == NULL &&
              pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2);
    const xmp_archived_message *item = page_find(&pg, m1);
    XMP_CHECK(item != NULL && item->body != NULL &&
              strcmp(item->body, "m1") == 0 && item->stanza.data != NULL &&
              item->stanza.len == 7 &&
              memcmp(item->stanza.data, "mirror1", 7) == 0);
    item = page_find(&pg, m2);
    XMP_CHECK(item != NULL && item->body == NULL &&
              item->stanza.data == NULL && item->stanza.len == 0);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "s@muc", "owner@x", 0, 100, &room, &created,
                             &e) == XMP_OK);
    XMP_CHECK(created && room.has_config_deadline_ts &&
              room.config_deadline_ts == 100);
    xmp_room_free(&room);

    xmp_string_list removed;
    memset(&removed, 0xAB, sizeof(removed));
    XMP_CHECK(xmp_room_sweep_expired(tx, 100, &removed, &e) == XMP_OK);
    XMP_CHECK(removed.count == 1 && removed.items != NULL &&
              strcmp(removed.items[0], "s@muc") == 0);
    xmp_string_list_free(&removed);

    XMP_CHECK(xmp_room_claim(tx, "s@muc", "owner@x", 200, 100, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "s@muc#2") == 0);
    xmp_room_free(&room);

    destroyed = false;
    XMP_CHECK(xmp_room_destroy(tx, "s@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);
    XMP_CHECK(xmp_room_claim(tx, "s@muc", "owner@x", 400, 100, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "s@muc#3") == 0);
    xmp_room_free(&room);

    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list(tx, true, XMP_ROOM_ACTIVE, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 0);
    xmp_room_list_free(&list);
    memset(&room, 0xAB, sizeof(room));
    found = true;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.archive != NULL &&
              strcmp(room.archive, "r@muc#2") == 0);
    xmp_room_free(&room);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_set_config_activates_and_replaces(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_fields config;
    bool created = false;

    static const xmp_room_field fields[] = {
        { "FORM_TYPE", "http://jabber.org/protocol/muc#roomconfig" },
        { "FORM_TYPE", "ignored-repeat" },
        { "muc#roomconfig_persistentroom", "1" },
        { "muc#roomconfig_roomname", "Harfleur" },
    };

    XMP_CHECK(xmp_test_open(b, "room-set-config", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 50, &room, &created,
                             &e) == XMP_OK);
    XMP_CHECK(created && room.state == XMP_ROOM_LOCKED);
    xmp_room_free(&room);

    XMP_CHECK(xmp_room_set_config(tx, "r@muc", fields, 4, &room, &e) ==
              XMP_OK);
    XMP_CHECK(room.state == XMP_ROOM_ACTIVE);
    XMP_CHECK(!room.has_config_deadline_ts && room.config_deadline_ts == 0);
    XMP_CHECK(!room.has_subject_changed_ts && room.created_ts == 100);
    XMP_CHECK(room.archive != NULL && strcmp(room.archive, "r@muc#1") == 0);
    xmp_room_free(&room);

    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 2 && config.items != NULL);
    XMP_CHECK(config.items[0].var != NULL &&
              strcmp(config.items[0].var, "muc#roomconfig_persistentroom") ==
                  0);
    XMP_CHECK(config.items[0].value != NULL &&
              strcmp(config.items[0].value, "1") == 0);
    XMP_CHECK(config.items[1].var != NULL &&
              strcmp(config.items[1].var, "muc#roomconfig_roomname") == 0);
    XMP_CHECK(config.items[1].value != NULL &&
              strcmp(config.items[1].value, "Harfleur") == 0);
    xmp_room_fields_free(&config);
    XMP_CHECK(fields_is_zeroed(&config));

    XMP_CHECK(xmp_room_claim(tx, "fresh@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    xmp_room_free(&room);
    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "fresh@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 0 && fields_is_zeroed(&config));
    xmp_room_fields_free(&config);

    static const xmp_room_field empty_value[] = { { "note", "" } };
    XMP_CHECK(xmp_room_claim(tx, "empty@muc", "owner@x", 100, 50, &room,
                             &created, &e) == XMP_OK);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_set_config(tx, "empty@muc", empty_value, 1, &room,
                                  &e) == XMP_OK);
    xmp_room_free(&room);
    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "empty@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 1 && config.items != NULL &&
              strcmp(config.items[0].var, "note") == 0 &&
              config.items[0].value != NULL &&
              strcmp(config.items[0].value, "") == 0);
    xmp_room_fields_free(&config);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_configure_replaces_active_sheet(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_fields config;
    bool created = false;

    static const xmp_room_field initial[] = { { "a", "1" }, { "b", "2" } };
    static const xmp_room_field replacement[] = { { "b", "3" },
                                                  { "c", "4" } };

    XMP_CHECK(xmp_test_open(b, "room-configure", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 50, &room, &created,
                             &e) == XMP_OK);
    xmp_room_free(&room);

    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 0 && fields_is_zeroed(&config));
    xmp_room_fields_free(&config);

    XMP_CHECK(xmp_room_set_config(tx, "r@muc", initial, 2, &room, &e) ==
              XMP_OK);
    XMP_CHECK(room.state == XMP_ROOM_ACTIVE && room.created_ts == 100);
    xmp_room_free(&room);

    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 2 && strcmp(config.items[0].var, "a") == 0 &&
              strcmp(config.items[1].var, "b") == 0);
    xmp_room_fields_free(&config);

    XMP_CHECK(xmp_room_configure(tx, "r@muc", replacement, 2, &room, &e) ==
              XMP_OK);
    XMP_CHECK(room.state == XMP_ROOM_ACTIVE);
    XMP_CHECK(!room.has_config_deadline_ts && room.created_ts == 100);
    XMP_CHECK(room.archive != NULL && strcmp(room.archive, "r@muc#1") == 0);
    xmp_room_free(&room);

    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 2 && config.items != NULL);
    XMP_CHECK(strcmp(config.items[0].var, "b") == 0 &&
              strcmp(config.items[0].value, "3") == 0);
    XMP_CHECK(strcmp(config.items[1].var, "c") == 0 &&
              strcmp(config.items[1].value, "4") == 0);
    xmp_room_fields_free(&config);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_set_config_invalid_fields_leave_room_locked(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_fields config;
    bool created = false;
    bool found = false;

    static const xmp_room_field dup[] = { { "name", "A" },
                                          { "name", "B" } };
    static const xmp_room_field empty_var[] = { { "", "x" } };
    static const xmp_room_field null_var[] = { { NULL, "x" } };
    static const xmp_room_field null_value[] = { { "name", NULL } };
    static const xmp_room_field activate[] = { { "a", "1" } };
    static const xmp_room_field second[] = { { "b", "2" } };

    XMP_CHECK(xmp_test_open(b, "room-set-config-invalid", &db, &p) ==
              XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    xmp_room_free(&room);

    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_set_config(tx, "r@muc", dup, 2, &room, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT && room_is_zeroed(&room));

    memset(&room, 0xAB, sizeof(room));
    found = false;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.state == XMP_ROOM_LOCKED &&
              room.created_ts == 100 && room.has_config_deadline_ts &&
              room.config_deadline_ts == 600);
    xmp_room_free(&room);

    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 0 && fields_is_zeroed(&config));
    xmp_room_fields_free(&config);

    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_set_config(tx, "missing@muc", NULL, 0, &room, &e) ==
              XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ROOM &&
              strcmp(e.id, "missing@muc") == 0 && room_is_zeroed(&room));

    XMP_CHECK(xmp_room_claim(tx, "v@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    xmp_room_free(&room);

    XMP_CHECK(xmp_room_set_config(tx, "v@muc", NULL, 1, &room, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_config(tx, "v@muc", empty_var, 1, &room, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_config(tx, "v@muc", null_var, 1, &room, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_config(tx, "v@muc", null_value, 1, &room, &e) ==
              XMP_INVALID_ARGUMENT);

    memset(&room, 0xAB, sizeof(room));
    found = false;
    XMP_CHECK(xmp_room_get(tx, "v@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.state == XMP_ROOM_LOCKED &&
              room.has_config_deadline_ts && room.config_deadline_ts == 600);
    xmp_room_free(&room);
    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "v@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 0 && fields_is_zeroed(&config));
    xmp_room_fields_free(&config);

    XMP_CHECK(xmp_room_set_config(tx, "r@muc", activate, 1, &room, &e) ==
              XMP_OK);
    XMP_CHECK(room.state == XMP_ROOM_ACTIVE &&
              !room.has_config_deadline_ts);
    xmp_room_free(&room);

    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_set_config(tx, "r@muc", second, 1, &room, &e) ==
              XMP_WRONG_STATE);
    XMP_CHECK(e.code == XMP_WRONG_STATE && room_is_zeroed(&room));
    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 1 && strcmp(config.items[0].var, "a") == 0 &&
              strcmp(config.items[0].value, "1") == 0);
    xmp_room_fields_free(&config);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_configure_invalid_fields_keep_old_sheet(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_fields config;
    bool created = false;

    static const xmp_room_field initial[] = { { "a", "1" } };
    static const xmp_room_field dup[] = { { "x", "1" }, { "x", "2" } };
    static const xmp_room_field other[] = { { "b", "2" } };

    XMP_CHECK(xmp_test_open(b, "room-configure-invalid", &db, &p) ==
              XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_set_config(tx, "r@muc", initial, 1, &room, &e) ==
              XMP_OK);
    xmp_room_free(&room);

    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_configure(tx, "r@muc", dup, 2, &room, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT && room_is_zeroed(&room));
    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 1 && strcmp(config.items[0].var, "a") == 0 &&
              strcmp(config.items[0].value, "1") == 0);
    xmp_room_fields_free(&config);
    bool found = false;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.state == XMP_ROOM_ACTIVE &&
              !room.has_config_deadline_ts);
    xmp_room_free(&room);

    XMP_CHECK(xmp_room_claim(tx, "l@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    xmp_room_free(&room);
    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_configure(tx, "l@muc", NULL, 0, &room, &e) ==
              XMP_WRONG_STATE);
    XMP_CHECK(e.code == XMP_WRONG_STATE && room_is_zeroed(&room));

    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_configure(tx, "missing@muc", NULL, 0, &room, &e) ==
              XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ROOM &&
              strcmp(e.id, "missing@muc") == 0 && room_is_zeroed(&room));

    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_set_config(tx, "r@muc", other, 1, &room, &e) ==
              XMP_WRONG_STATE);
    XMP_CHECK(e.code == XMP_WRONG_STATE && room_is_zeroed(&room));

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_set_subject(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    bool created = false;
    bool changed = true;
    bool found = false;

    XMP_CHECK(xmp_test_open(b, "room-subject", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    XMP_CHECK(xmp_room_set_subject(tx, "missing@muc", "x", 1, &changed, &e) ==
              XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ROOM &&
              strcmp(e.id, "missing@muc") == 0 && !changed);

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    xmp_room_free(&room);

    changed = false;
    XMP_CHECK(xmp_room_set_subject(tx, "r@muc", "hello", 500, &changed, &e) ==
              XMP_OK);
    XMP_CHECK(changed);
    memset(&room, 0xAB, sizeof(room));
    found = false;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.subject != NULL &&
              strcmp(room.subject, "hello") == 0);
    XMP_CHECK(room.has_subject_changed_ts && room.subject_changed_ts == 500);
    xmp_room_free(&room);

    changed = true;
    XMP_CHECK(xmp_room_set_subject(tx, "r@muc", "hello", 600, &changed, &e) ==
              XMP_OK);
    XMP_CHECK(!changed);
    memset(&room, 0xAB, sizeof(room));
    found = false;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.subject != NULL &&
              strcmp(room.subject, "hello") == 0);
    XMP_CHECK(room.has_subject_changed_ts && room.subject_changed_ts == 600);
    xmp_room_free(&room);

    changed = false;
    XMP_CHECK(xmp_room_set_subject(tx, "r@muc", "new", 700, &changed, &e) ==
              XMP_OK);
    XMP_CHECK(changed);
    memset(&room, 0xAB, sizeof(room));
    found = false;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.subject != NULL &&
              strcmp(room.subject, "new") == 0);
    XMP_CHECK(room.has_subject_changed_ts && room.subject_changed_ts == 700);
    xmp_room_free(&room);

    XMP_CHECK(xmp_room_set_config(tx, "r@muc", NULL, 0, &room, &e) == XMP_OK);
    XMP_CHECK(room.state == XMP_ROOM_ACTIVE);
    xmp_room_free(&room);
    changed = false;
    XMP_CHECK(xmp_room_set_subject(tx, "r@muc", "after", 800, &changed, &e) ==
              XMP_OK);
    XMP_CHECK(changed);
    memset(&room, 0xAB, sizeof(room));
    found = false;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.subject != NULL &&
              strcmp(room.subject, "after") == 0);
    XMP_CHECK(room.has_subject_changed_ts && room.subject_changed_ts == 800);
    xmp_room_free(&room);

    changed = true;
    XMP_CHECK(xmp_room_set_subject(tx, "r@muc", NULL, 900, &changed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!changed);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_destroy_missing_and_keeps_messages(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_fields config;
    xmp_archive_bounds bounds;
    bool created = false;
    bool destroyed = true;
    bool found = true;
    bool has_bounds = false;
    char uid[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "room-destroy", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    destroyed = true;
    XMP_CHECK(xmp_room_destroy(tx, "missing@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(!destroyed);

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#1") == 0);
    xmp_room_free(&room);

    XMP_CHECK(append_exact(tx, "r@muc#1", uid, 2101, "sender@x", 100,
                           XMP_KIND_GROUPCHAT, "<message>M</message>", "m",
                           NULL, NULL) == 0);
    static const xmp_room_field cfg[] = { { "a", "1" } };
    XMP_CHECK(xmp_room_set_config(tx, "r@muc", cfg, 1, &room, &e) == XMP_OK);
    xmp_room_free(&room);

    destroyed = false;
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);

    memset(&room, 0xAB, sizeof(room));
    found = true;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(!found && room_is_zeroed(&room));
    xmp_room_free(&room);

    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ROOM &&
              strcmp(e.id, "r@muc") == 0 && fields_is_zeroed(&config));

    has_bounds = false;
    XMP_CHECK(xmp_bounds(tx, "r@muc#1", &bounds, &has_bounds, &e) == XMP_OK);
    XMP_CHECK(has_bounds && strcmp(bounds.first_uid, uid) == 0 &&
              bounds.first_ts == 100 && strcmp(bounds.last_uid, uid) == 0 &&
              bounds.last_ts == 100);

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 200, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#2") == 0);
    XMP_CHECK(room.state == XMP_ROOM_LOCKED);
    xmp_room_free(&room);

    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 0 && fields_is_zeroed(&config));
    xmp_room_fields_free(&config);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_sweep_expired_only_locked_past_deadline(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_string_list removed;
    bool created = false;
    bool found = true;

    XMP_CHECK(xmp_test_open(b, "room-sweep", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    XMP_CHECK(xmp_room_claim(tx, "a@muc", "owner@x", 0, 100, &room, &created,
                             &e) == XMP_OK);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_claim(tx, "b@muc", "owner@x", 0, 200, &room, &created,
                             &e) == XMP_OK);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_claim(tx, "c@muc", "owner@x", 0, 100, &room, &created,
                             &e) == XMP_OK);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_set_config(tx, "c@muc", NULL, 0, &room, &e) == XMP_OK);
    XMP_CHECK(room.state == XMP_ROOM_ACTIVE &&
              !room.has_config_deadline_ts);
    xmp_room_free(&room);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&removed, 0xAB, sizeof(removed));
    XMP_CHECK(xmp_room_sweep_expired(tx, 100, &removed, &e) == XMP_OK);
    XMP_CHECK(removed.count == 1 && removed.items != NULL &&
              strcmp(removed.items[0], "a@muc") == 0);
    xmp_string_list_free(&removed);
    XMP_CHECK(string_list_is_zeroed(&removed));

    memset(&room, 0xAB, sizeof(room));
    found = true;
    XMP_CHECK(xmp_room_get(tx, "a@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(!found && room_is_zeroed(&room));
    memset(&room, 0xAB, sizeof(room));
    found = false;
    XMP_CHECK(xmp_room_get(tx, "b@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.state == XMP_ROOM_LOCKED &&
              room.has_config_deadline_ts && room.config_deadline_ts == 200);
    xmp_room_free(&room);
    memset(&room, 0xAB, sizeof(room));
    found = false;
    XMP_CHECK(xmp_room_get(tx, "c@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(found && room.state == XMP_ROOM_ACTIVE &&
              !room.has_config_deadline_ts);
    xmp_room_free(&room);

    memset(&removed, 0xAB, sizeof(removed));
    XMP_CHECK(xmp_room_sweep_expired(tx, 100, &removed, &e) == XMP_OK);
    XMP_CHECK(removed.count == 0 && string_list_is_zeroed(&removed));
    xmp_string_list_free(&removed);

    memset(&removed, 0xAB, sizeof(removed));
    XMP_CHECK(xmp_room_sweep_expired(tx, 200, &removed, &e) == XMP_OK);
    XMP_CHECK(removed.count == 1 && removed.items != NULL &&
              strcmp(removed.items[0], "b@muc") == 0);
    xmp_string_list_free(&removed);

    XMP_CHECK(xmp_room_claim(tx, "a@muc", "owner@x", 300, 100, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "a@muc#2") == 0);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_claim(tx, "b@muc", "owner@x", 300, 100, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "b@muc#2") == 0);
    xmp_room_free(&room);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_write_ops_reject_read_txn_and_invalid_args(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_list list;
    xmp_room_fields config;
    xmp_string_list removed;
    bool created = true;
    bool changed = true;
    bool destroyed = true;
    bool found = true;
    bool has_bounds = false;
    xmp_archive_bounds bounds;

    XMP_CHECK(xmp_test_open(b, "room-invalid", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);

    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 0, 100, &room, &created,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!created && room_is_zeroed(&room));
    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_set_config(tx, "r@muc", NULL, 0, &room, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(room_is_zeroed(&room));
    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_configure(tx, "r@muc", NULL, 0, &room, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(room_is_zeroed(&room));
    changed = true;
    XMP_CHECK(xmp_room_set_subject(tx, "r@muc", "s", 1, &changed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!changed);
    destroyed = true;
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!destroyed);
    memset(&removed, 0xAB, sizeof(removed));
    XMP_CHECK(xmp_room_sweep_expired(tx, 1, &removed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(string_list_is_zeroed(&removed));

    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(!found && room_is_zeroed(&room));
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list(tx, false, XMP_ROOM_LOCKED, &list, &e) == XMP_OK);
    XMP_CHECK(list_is_zeroed(&list));
    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.kind == XMP_NF_ROOM && strcmp(e.id, "r@muc") == 0 &&
              fields_is_zeroed(&config));
    XMP_CHECK(xmp_room_list(tx, true, (xmp_room_state)9, &list, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(list_is_zeroed(&list));
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&room, 0xAB, sizeof(room));
    XMP_CHECK(xmp_room_claim(tx, "", "owner@x", 0, 100, &room, &created,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!created && room_is_zeroed(&room));
    XMP_CHECK(xmp_room_claim(tx, NULL, "owner@x", 0, 100, &room, &created,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", NULL, 0, 100, &room, &created,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "", 0, 100, &room, &created, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 0, -1, &room, &created,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", INT64_MAX, 1, &room,
                             &created, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", INT64_MAX - 10, 11,
                             &room, &created, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 0, 100, NULL, &created,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 0, 100, &room, NULL,
                             &e) == XMP_INVALID_ARGUMENT);
    memset(&room, 0xAB, sizeof(room));
    found = true;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(!found && room_is_zeroed(&room));

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", INT64_MAX - 10, 10,
                             &room, &created, &e) == XMP_OK);
    XMP_CHECK(created && room.has_config_deadline_ts &&
              room.config_deadline_ts == INT64_MAX);
    xmp_room_free(&room);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    has_bounds = false;
    XMP_CHECK(xmp_bounds(tx, "r@muc#1", &bounds, &has_bounds, &e) == XMP_OK);
    XMP_CHECK(!has_bounds);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_affiliations_set_get_list_and_nick_rules(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_affiliation aff = XMP_AFF_OWNER;
    xmp_affiliation_list list;
    bool created = false;

    XMP_CHECK(xmp_test_open(b, "room-affiliations", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);

    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "owner@x", &aff, &e) ==
              XMP_OK);
    XMP_CHECK(aff == XMP_AFF_OWNER);
    aff = XMP_AFF_OWNER;
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "nobody@x", &aff, &e) ==
              XMP_OK);
    XMP_CHECK(aff == XMP_AFF_NONE);
    aff = XMP_AFF_OWNER;
    XMP_CHECK(xmp_room_affiliation(tx, "missing@muc", "owner@x", &aff, &e) ==
              XMP_OK);
    XMP_CHECK(aff == XMP_AFF_NONE);

    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_KEEP, NULL, &e) == XMP_OK);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list_affiliations(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 2 && list.items != NULL);
    XMP_CHECK(list.items[0].jid != NULL &&
              strcmp(list.items[0].jid, "bob@x") == 0);
    XMP_CHECK(list.items[0].affiliation == XMP_AFF_MEMBER);
    XMP_CHECK(list.items[0].reserved_nick == NULL);
    XMP_CHECK(list.items[1].jid != NULL &&
              strcmp(list.items[1].jid, "owner@x") == 0);
    XMP_CHECK(list.items[1].affiliation == XMP_AFF_OWNER);
    XMP_CHECK(list.items[1].reserved_nick == NULL);
    xmp_affiliation_list_free(&list);
    XMP_CHECK(aff_list_is_zeroed(&list));

    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_SET, "Bobby", &e) == XMP_OK);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_ADMIN,
                                       XMP_NICK_KEEP, NULL, &e) == XMP_OK);
    aff = XMP_AFF_NONE;
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "bob@x", &aff, &e) == XMP_OK);
    XMP_CHECK(aff == XMP_AFF_ADMIN);
    XMP_CHECK(xmp_room_list_affiliations(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 2 && list.items != NULL);
    XMP_CHECK(strcmp(list.items[0].jid, "bob@x") == 0);
    XMP_CHECK(list.items[0].affiliation == XMP_AFF_ADMIN);
    XMP_CHECK(list.items[0].reserved_nick != NULL &&
              strcmp(list.items[0].reserved_nick, "Bobby") == 0);
    xmp_affiliation_list_free(&list);

    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_OUTCAST,
                                       XMP_NICK_SET, "Ignored", &e) == XMP_OK);
    aff = XMP_AFF_NONE;
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "bob@x", &aff, &e) == XMP_OK);
    XMP_CHECK(aff == XMP_AFF_OUTCAST);
    XMP_CHECK(xmp_room_list_affiliations(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 2 && list.items != NULL &&
              strcmp(list.items[0].jid, "bob@x") == 0 &&
              list.items[0].affiliation == XMP_AFF_OUTCAST &&
              list.items[0].reserved_nick == NULL);
    xmp_affiliation_list_free(&list);

    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_SET, "Bobby", &e) == XMP_OK);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_CLEAR, NULL, &e) == XMP_OK);
    XMP_CHECK(xmp_room_list_affiliations(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 2 && list.items != NULL &&
              strcmp(list.items[0].jid, "bob@x") == 0 &&
              list.items[0].affiliation == XMP_AFF_MEMBER &&
              list.items[0].reserved_nick == NULL);
    xmp_affiliation_list_free(&list);

    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_NONE,
                                       XMP_NICK_KEEP, NULL, &e) == XMP_OK);
    aff = XMP_AFF_OWNER;
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "bob@x", &aff, &e) == XMP_OK);
    XMP_CHECK(aff == XMP_AFF_NONE);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_NONE,
                                       XMP_NICK_KEEP, NULL, &e) == XMP_OK);

    XMP_CHECK(xmp_room_set_affiliation(tx, "missing@muc", "bob@x",
                                       XMP_AFF_MEMBER, XMP_NICK_KEEP, NULL,
                                       &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ROOM &&
              strcmp(e.id, "missing@muc") == 0);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_SET, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x",
                                       (xmp_affiliation)42, XMP_NICK_KEEP,
                                       NULL, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       (xmp_nick_action)42, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_affiliation(tx, NULL, "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_KEEP, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_affiliation(tx, "", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_KEEP, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", NULL, XMP_AFF_MEMBER,
                                       XMP_NICK_KEEP, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "", XMP_AFF_MEMBER,
                                       XMP_NICK_KEEP, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    aff = XMP_AFF_OWNER;
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "bob@x", &aff, &e) == XMP_OK);
    XMP_CHECK(aff == XMP_AFF_NONE);
    aff = XMP_AFF_OWNER;
    XMP_CHECK(xmp_room_affiliation(tx, NULL, "bob@x", &aff, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(aff == XMP_AFF_NONE);
    aff = XMP_AFF_OWNER;
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "", &aff, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(aff == XMP_AFF_NONE);
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "bob@x", NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list_affiliations(tx, "missing@muc", &list, &e) ==
              XMP_OK);
    XMP_CHECK(aff_list_is_zeroed(&list));
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list_affiliations(tx, "", &list, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(aff_list_is_zeroed(&list));
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list_affiliations(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL &&
              strcmp(list.items[0].jid, "owner@x") == 0 &&
              list.items[0].affiliation == XMP_AFF_OWNER);
    xmp_affiliation_list_free(&list);

    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_KEEP, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    aff = XMP_AFF_NONE;
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "owner@x", &aff, &e) ==
              XMP_OK);
    XMP_CHECK(aff == XMP_AFF_OWNER);
    XMP_CHECK(xmp_room_list_affiliations(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL &&
              strcmp(list.items[0].jid, "owner@x") == 0);
    xmp_affiliation_list_free(&list);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_roles_set_get_list(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_role role = XMP_ROLE_MODERATOR;
    xmp_role_list list;
    bool created = false;

    XMP_CHECK(xmp_test_open(b, "room-roles", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);

    role = XMP_ROLE_MODERATOR;
    XMP_CHECK(xmp_room_role(tx, "r@muc", "mod@x", &role, &e) == XMP_OK);
    XMP_CHECK(role == XMP_ROLE_NONE);
    role = XMP_ROLE_VISITOR;
    XMP_CHECK(xmp_room_role(tx, "missing@muc", "mod@x", &role, &e) == XMP_OK);
    XMP_CHECK(role == XMP_ROLE_NONE);

    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "mod@x", XMP_ROLE_MODERATOR,
                                &e) == XMP_OK);
    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "vis@x", XMP_ROLE_VISITOR, &e) ==
              XMP_OK);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list_roles(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 2 && list.items != NULL);
    XMP_CHECK(list.items[0].jid != NULL &&
              strcmp(list.items[0].jid, "mod@x") == 0);
    XMP_CHECK(list.items[0].role == XMP_ROLE_MODERATOR);
    XMP_CHECK(list.items[1].jid != NULL &&
              strcmp(list.items[1].jid, "vis@x") == 0);
    XMP_CHECK(list.items[1].role == XMP_ROLE_VISITOR);
    xmp_role_list_free(&list);
    XMP_CHECK(role_list_is_zeroed(&list));

    role = XMP_ROLE_NONE;
    XMP_CHECK(xmp_room_role(tx, "r@muc", "mod@x", &role, &e) == XMP_OK);
    XMP_CHECK(role == XMP_ROLE_MODERATOR);

    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "mod@x", XMP_ROLE_PARTICIPANT,
                                &e) == XMP_OK);
    role = XMP_ROLE_NONE;
    XMP_CHECK(xmp_room_role(tx, "r@muc", "mod@x", &role, &e) == XMP_OK);
    XMP_CHECK(role == XMP_ROLE_PARTICIPANT);
    XMP_CHECK(xmp_room_list_roles(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 2 && list.items != NULL &&
              strcmp(list.items[0].jid, "mod@x") == 0 &&
              list.items[0].role == XMP_ROLE_PARTICIPANT &&
              strcmp(list.items[1].jid, "vis@x") == 0 &&
              list.items[1].role == XMP_ROLE_VISITOR);
    xmp_role_list_free(&list);

    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "mod@x", XMP_ROLE_NONE, &e) ==
              XMP_OK);
    role = XMP_ROLE_MODERATOR;
    XMP_CHECK(xmp_room_role(tx, "r@muc", "mod@x", &role, &e) == XMP_OK);
    XMP_CHECK(role == XMP_ROLE_NONE);
    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "mod@x", XMP_ROLE_NONE, &e) ==
              XMP_OK);
    XMP_CHECK(xmp_room_list_roles(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL &&
              strcmp(list.items[0].jid, "vis@x") == 0 &&
              list.items[0].role == XMP_ROLE_VISITOR);
    xmp_role_list_free(&list);

    XMP_CHECK(xmp_room_set_role(tx, "missing@muc", "mod@x",
                                XMP_ROLE_MODERATOR, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ROOM &&
              strcmp(e.id, "missing@muc") == 0);
    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "mod@x", (xmp_role)42, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x",
                                       (xmp_affiliation)42, XMP_NICK_KEEP,
                                       NULL, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       (xmp_nick_action)42, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_role(tx, NULL, "mod@x", XMP_ROLE_MODERATOR, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_role(tx, "", "mod@x", XMP_ROLE_MODERATOR, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_role(tx, "r@muc", NULL, XMP_ROLE_MODERATOR, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "", XMP_ROLE_MODERATOR, &e) ==
              XMP_INVALID_ARGUMENT);
    role = XMP_ROLE_MODERATOR;
    XMP_CHECK(xmp_room_role(tx, NULL, "mod@x", &role, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(role == XMP_ROLE_NONE);
    role = XMP_ROLE_MODERATOR;
    XMP_CHECK(xmp_room_role(tx, "r@muc", "", &role, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(role == XMP_ROLE_NONE);
    XMP_CHECK(xmp_room_role(tx, "r@muc", "mod@x", NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list_roles(tx, "missing@muc", &list, &e) == XMP_OK);
    XMP_CHECK(role_list_is_zeroed(&list));
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list_roles(tx, "", &list, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(role_list_is_zeroed(&list));

    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "mod@x", XMP_ROLE_MODERATOR,
                                &e) == XMP_INVALID_ARGUMENT);
    role = XMP_ROLE_NONE;
    XMP_CHECK(xmp_room_role(tx, "r@muc", "vis@x", &role, &e) == XMP_OK);
    XMP_CHECK(role == XMP_ROLE_VISITOR);
    XMP_CHECK(xmp_room_list_roles(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL &&
              strcmp(list.items[0].jid, "vis@x") == 0);
    xmp_role_list_free(&list);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_destroy_cascades_config_affiliations_roles(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_fields config;
    xmp_affiliation_list affs;
    xmp_role_list roles;
    bool created = false;
    bool destroyed = false;
    bool found = true;

    static const xmp_room_field cfg[] = { { "a", "1" } };

    XMP_CHECK(xmp_test_open(b, "room-destroy-cascade", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_set_config(tx, "r@muc", cfg, 1, &room, &e) == XMP_OK);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_SET, "B", &e) == XMP_OK);
    XMP_CHECK(xmp_room_set_role(tx, "r@muc", "mod@x", XMP_ROLE_MODERATOR,
                                &e) == XMP_OK);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    destroyed = false;
    XMP_CHECK(xmp_room_destroy(tx, "r@muc", &destroyed, &e) == XMP_OK);
    XMP_CHECK(destroyed);

    memset(&room, 0xAB, sizeof(room));
    found = true;
    XMP_CHECK(xmp_room_get(tx, "r@muc", &room, &found, &e) == XMP_OK);
    XMP_CHECK(!found && room_is_zeroed(&room));
    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ROOM &&
              fields_is_zeroed(&config));
    memset(&affs, 0xAB, sizeof(affs));
    XMP_CHECK(xmp_room_list_affiliations(tx, "r@muc", &affs, &e) == XMP_OK);
    XMP_CHECK(aff_list_is_zeroed(&affs));
    memset(&roles, 0xAB, sizeof(roles));
    XMP_CHECK(xmp_room_list_roles(tx, "r@muc", &roles, &e) == XMP_OK);
    XMP_CHECK(role_list_is_zeroed(&roles));

    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 200, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#2") == 0);
    XMP_CHECK(room.state == XMP_ROOM_LOCKED);
    xmp_room_free(&room);

    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == 0 && fields_is_zeroed(&config));
    xmp_room_fields_free(&config);
    memset(&affs, 0xAB, sizeof(affs));
    XMP_CHECK(xmp_room_list_affiliations(tx, "r@muc", &affs, &e) == XMP_OK);
    XMP_CHECK(affs.count == 1 && affs.items != NULL);
    XMP_CHECK(affs.items[0].jid != NULL &&
              strcmp(affs.items[0].jid, "owner@x") == 0);
    XMP_CHECK(affs.items[0].affiliation == XMP_AFF_OWNER);
    XMP_CHECK(affs.items[0].reserved_nick == NULL);
    xmp_affiliation_list_free(&affs);
    memset(&roles, 0xAB, sizeof(roles));
    XMP_CHECK(xmp_room_list_roles(tx, "r@muc", &roles, &e) == XMP_OK);
    XMP_CHECK(role_list_is_zeroed(&roles));

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

typedef struct {
    xmp_persistence *p;
    const char *owner;
    xmp_status status;
    bool created;
    char archive[128];
} claim_thread_arg;

static void claim_room_thread(void *vp)
{
    claim_thread_arg *arg = vp;
    xmp_error e;
    xmp_error_clear(&e);
    xmp_txn *tx = NULL;
    arg->status = xmp_write_begin(arg->p, &tx, &e);
    if (arg->status != XMP_OK) {
        return;
    }
    xmp_room room;
    memset(&room, 0, sizeof(room));
    xmp_status status =
        xmp_room_claim(tx, "racer@muc", arg->owner, 1000, 100, &room,
                       &arg->created, &e);
    if (status == XMP_OK && room.archive) {
        snprintf(arg->archive, sizeof(arg->archive), "%s", room.archive);
    }
    xmp_room_free(&room);
    if (status != XMP_OK) {
        arg->status = status;
        xmp_rollback(tx);
        return;
    }
    xmp_status commit_status = xmp_commit(tx, &e);
    if (commit_status != XMP_OK) {
        arg->status = commit_status;
    }
}

static int test_concurrent_room_claim_creates_once(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room_list rooms;
    xmp_affiliation_list affs;

    XMP_CHECK(xmp_test_open(b, "room-claim-race", &db, &p) == XMP_OK);

    claim_thread_arg a = { p, "owner1@x", XMP_OK, false, "" };
    claim_thread_arg c = { p, "owner2@x", XMP_OK, false, "" };
    XMP_CHECK(xmp_test_run_two_threads(claim_room_thread, &a,
                                       claim_room_thread, &c) == 0);
    XMP_CHECK(a.status == XMP_OK && c.status == XMP_OK);
    XMP_CHECK(a.created != c.created);
    XMP_CHECK(strcmp(a.archive, "racer@muc#1") == 0);
    XMP_CHECK(strcmp(c.archive, "racer@muc#1") == 0);
    const char *winner = a.created ? a.owner : c.owner;

    xmp_txn *tx = xmp_test_read(p);
    memset(&rooms, 0xAB, sizeof(rooms));
    XMP_CHECK(xmp_room_list(tx, false, XMP_ROOM_LOCKED, &rooms, &e) == XMP_OK);
    XMP_CHECK(rooms.count == 1 && rooms.items != NULL &&
              rooms.items[0].jid != NULL &&
              strcmp(rooms.items[0].jid, "racer@muc") == 0);
    xmp_room_list_free(&rooms);
    memset(&affs, 0xAB, sizeof(affs));
    XMP_CHECK(xmp_room_list_affiliations(tx, "racer@muc", &affs, &e) ==
              XMP_OK);
    XMP_CHECK(affs.count == 1 && affs.items != NULL);
    XMP_CHECK(affs.items[0].jid != NULL &&
              strcmp(affs.items[0].jid, winner) == 0);
    XMP_CHECK(affs.items[0].affiliation == XMP_AFF_OWNER);
    XMP_CHECK(affs.items[0].reserved_nick == NULL);
    xmp_affiliation_list_free(&affs);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_room_set_config_rejects_too_many_fields(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_room_fields config;
    bool created = false;
    xmp_room_field fields[XMP_MAX_ROOM_FIELDS + 1];
    char vars[XMP_MAX_ROOM_FIELDS + 1][24];

    for (size_t i = 0; i < XMP_MAX_ROOM_FIELDS + 1; i++) {
        snprintf(vars[i], sizeof(vars[i]), "field-%03zu", i);
        fields[i].var = vars[i];
        fields[i].value = "v";
    }

    XMP_CHECK(xmp_test_open(b, "room-too-many-fields", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);

    XMP_CHECK(xmp_room_set_config(tx, "r@muc", fields,
                                  XMP_MAX_ROOM_FIELDS + 1, &room, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(room_is_zeroed(&room));

    XMP_CHECK(xmp_room_set_config(tx, "r@muc", fields,
                                  XMP_MAX_ROOM_FIELDS, &room, &e) == XMP_OK);
    XMP_CHECK(room.state == XMP_ROOM_ACTIVE);
    xmp_room_free(&room);

    memset(&config, 0xAB, sizeof(config));
    XMP_CHECK(xmp_room_get_config(tx, "r@muc", &config, &e) == XMP_OK);
    XMP_CHECK(config.count == XMP_MAX_ROOM_FIELDS);
    xmp_room_fields_free(&config);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_affiliation_delete_and_outcast_ignore_null_nick(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_room room;
    xmp_affiliation_list list;
    bool created = false;

    XMP_CHECK(xmp_test_open(b, "room-aff-null-nick", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 100, 500, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created);
    xmp_room_free(&room);

    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_SET, "Bobby", &e) == XMP_OK);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_OUTCAST,
                                       XMP_NICK_SET, NULL, &e) == XMP_OK);
    memset(&list, 0xAB, sizeof(list));
    XMP_CHECK(xmp_room_list_affiliations(tx, "r@muc", &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 2 && list.items != NULL);
    XMP_CHECK(list.items[0].affiliation == XMP_AFF_OUTCAST &&
              list.items[0].reserved_nick == NULL);
    xmp_affiliation_list_free(&list);

    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER,
                                       XMP_NICK_SET, "Bobby", &e) == XMP_OK);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_NONE,
                                       XMP_NICK_SET, NULL, &e) == XMP_OK);
    xmp_affiliation aff = XMP_AFF_OWNER;
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "bob@x", &aff, &e) == XMP_OK);
    XMP_CHECK(aff == XMP_AFF_NONE);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

int xmp_contract_room(const xmp_test_backend *b)
{
    if (!b || !b->open) {
        fprintf(stderr, "xmp_contract_room: invalid backend\n");
        return 1;
    }
    int failures = 0;
    failures += test_room_claim_new_and_idempotent(b) != 0;
    failures += test_room_get_and_list(b) != 0;
    failures += test_room_generations_across_destroy_and_sweep(b) != 0;
    failures += test_room_set_config_activates_and_replaces(b) != 0;
    failures += test_room_configure_replaces_active_sheet(b) != 0;
    failures += test_room_set_config_rejects_too_many_fields(b) != 0;
    failures +=
        test_room_set_config_invalid_fields_leave_room_locked(b) != 0;
    failures +=
        test_room_configure_invalid_fields_keep_old_sheet(b) != 0;
    failures += test_room_set_subject(b) != 0;
    failures += test_room_destroy_missing_and_keeps_messages(b) != 0;
    failures += test_room_sweep_expired_only_locked_past_deadline(b) != 0;
    failures +=
        test_room_write_ops_reject_read_txn_and_invalid_args(b) != 0;
    failures += test_affiliations_set_get_list_and_nick_rules(b) != 0;
    failures +=
        test_affiliation_delete_and_outcast_ignore_null_nick(b) != 0;
    failures += test_roles_set_get_list(b) != 0;
    failures +=
        test_room_destroy_cascades_config_affiliations_roles(b) != 0;
    failures += test_concurrent_room_claim_creates_once(b) != 0;
    if (failures != 0) {
        fprintf(stderr, "%s: %d room contract test(s) failed\n",
                b->name ? b->name : "backend", failures);
    }
    return failures;
}
