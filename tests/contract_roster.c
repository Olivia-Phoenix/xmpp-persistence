#include "contract.h"
#include "test_support.h"
#include "xmpp_persistence.h"

#include <stdio.h>
#include <string.h>

static int roster_item_is_zeroed(const xmp_roster_item *item)
{
    return item->jid == NULL && item->name == NULL && item->groups == NULL &&
           item->group_count == 0 &&
           item->subscription == XMP_ROSTER_NONE && !item->ask_subscribe;
}

static int roster_items_is_zeroed(const xmp_roster_items *items)
{
    return items->items == NULL && items->count == 0;
}

static int string_list_is_zeroed(const xmp_string_list *list)
{
    return list->items == NULL && list->count == 0;
}

static int check_item(const xmp_roster_item *item, const char *jid,
                      const char *name, xmp_roster_subscription subscription,
                      bool ask_subscribe)
{
    if (!item->jid || strcmp(item->jid, jid) != 0) {
        return 0;
    }
    if (name == NULL) {
        if (item->name != NULL) {
            return 0;
        }
    } else if (!item->name || strcmp(item->name, name) != 0) {
        return 0;
    }
    return item->subscription == subscription &&
           item->ask_subscribe == ask_subscribe;
}

static int groups_equal(const xmp_roster_item *item,
                        const char *const *expected, size_t count)
{
    if (item->group_count != count) {
        return 0;
    }
    if (count == 0) {
        return 1;
    }
    if (!item->groups) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        if (!item->groups[i] || strcmp(item->groups[i], expected[i]) != 0) {
            return 0;
        }
    }
    return 1;
}

static int test_roster_empty(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_roster_items items;
    xmp_roster_item item;
    xmp_string_list pending;
    bool found = true;

    XMP_CHECK(xmp_test_open(b, "roster-empty", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);

    memset(&items, 0xAB, sizeof(items));
    XMP_CHECK(xmp_roster_list(tx, "alice@example.test", &items, &e) == XMP_OK);
    XMP_CHECK(roster_items_is_zeroed(&items));
    xmp_roster_items_free(&items);

    memset(&item, 0xAB, sizeof(item));
    found = true;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(!found && roster_item_is_zeroed(&item));
    xmp_roster_item_free(&item);

    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(string_list_is_zeroed(&pending));
    xmp_string_list_free(&pending);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_roster_set_get_defaults(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_roster_item item;
    bool found = true;

    XMP_CHECK(xmp_test_open(b, "roster-defaults", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, NULL, 0, &item, &e) == XMP_OK);
    XMP_CHECK(check_item(&item, "bob@example.test", NULL, XMP_ROSTER_NONE,
                         false));
    XMP_CHECK(item.group_count == 0);
    xmp_roster_item_free(&item);
    XMP_CHECK(roster_item_is_zeroed(&item));
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", NULL,
                                  XMP_ROSTER_NONE, false));
    XMP_CHECK(item.group_count == 0);
    xmp_roster_item_free(&item);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_roster_groups_sorted_dedup(const xmp_test_backend *b)
{
    static const char *const input[] = {"Work", "Friends", "Work"};
    static const char *const expected[] = {"Friends", "Work"};
    static const char *const solo[] = {"Solo"};
    static const char *const solo_expected[] = {"Solo"};
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_roster_item item;
    bool found = false;

    XMP_CHECK(xmp_test_open(b, "roster-groups", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, input, 3, &item, &e) == XMP_OK);
    XMP_CHECK(groups_equal(&item, expected, 2));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && groups_equal(&item, expected, 2));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, solo, 1, &item, &e) == XMP_OK);
    XMP_CHECK(groups_equal(&item, solo_expected, 1));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && groups_equal(&item, solo_expected, 1));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, NULL, 0, &item, &e) == XMP_OK);
    XMP_CHECK(item.group_count == 0);
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && item.group_count == 0);
    xmp_roster_item_free(&item);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_roster_sixty_four_groups(const xmp_test_backend *b)
{
    enum { GROUP_COUNT = 64 };
    char names[GROUP_COUNT][4];
    const char *descending[GROUP_COUNT];
    const char *ascending[GROUP_COUNT];
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_roster_item item;
    bool found = false;

    XMP_CHECK(xmp_test_open(b, "roster-groups-64", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    for (size_t i = 0; i < GROUP_COUNT; i++) {
        snprintf(names[i], sizeof(names[i]), "g%02u", (unsigned)i);
        ascending[i] = names[i];
        descending[GROUP_COUNT - 1 - i] = names[i];
    }

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, descending, GROUP_COUNT, &item, &e) ==
              XMP_OK);
    XMP_CHECK(groups_equal(&item, ascending, GROUP_COUNT));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && groups_equal(&item, ascending, GROUP_COUNT));
    xmp_roster_item_free(&item);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_roster_name_and_removal(const xmp_test_backend *b)
{
    static const char *const work[] = {"Work"};
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_roster_item item;
    xmp_string_list pending;
    bool found = true;
    bool removed = true;

    XMP_CHECK(xmp_test_open(b, "roster-remove", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "Bob", NULL, 0, &item, &e) == XMP_OK);
    XMP_CHECK(check_item(&item, "bob@example.test", "Bob", XMP_ROSTER_NONE,
                         false));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "", NULL, 0, &item, &e) == XMP_OK);
    XMP_CHECK(check_item(&item, "bob@example.test", NULL, XMP_ROSTER_NONE,
                         false));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", NULL,
                                  XMP_ROSTER_NONE, false));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "Bob", NULL, 0, &item, &e) == XMP_OK);
    XMP_CHECK(check_item(&item, "bob@example.test", "Bob", XMP_ROSTER_NONE,
                         false));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, NULL, 0, &item, &e) == XMP_OK);
    XMP_CHECK(check_item(&item, "bob@example.test", NULL, XMP_ROSTER_NONE,
                         false));
    xmp_roster_item_free(&item);

    removed = false;
    XMP_CHECK(xmp_roster_remove(tx, "alice@example.test", "bob@example.test",
                                &removed, &e) == XMP_OK);
    XMP_CHECK(removed);
    found = true;
    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(!found && roster_item_is_zeroed(&item));
    xmp_roster_item_free(&item);

    removed = true;
    XMP_CHECK(xmp_roster_remove(tx, "alice@example.test", "bob@example.test",
                                &removed, &e) == XMP_OK);
    XMP_CHECK(!removed);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "Bob", NULL, 0, &item, &e) == XMP_OK);
    xmp_roster_item_free(&item);
    XMP_CHECK(xmp_roster_pending_add(tx, "alice@example.test",
                                      "bob@example.test", &e) == XMP_OK);
    removed = false;
    XMP_CHECK(xmp_roster_remove(tx, "alice@example.test", "bob@example.test",
                                &removed, &e) == XMP_OK);
    XMP_CHECK(removed);

    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(pending.count == 1 && pending.items != NULL &&
              strcmp(pending.items[0], "bob@example.test") == 0);
    xmp_string_list_free(&pending);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, work, 1, &item, &e) == XMP_OK);
    XMP_CHECK(groups_equal(&item, work, 1));
    xmp_roster_item_free(&item);
    removed = false;
    XMP_CHECK(xmp_roster_remove(tx, "alice@example.test", "bob@example.test",
                                &removed, &e) == XMP_OK);
    XMP_CHECK(removed);
    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, NULL, 0, &item, &e) == XMP_OK);
    XMP_CHECK(item.group_count == 0);
    xmp_roster_item_free(&item);
    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", NULL,
                                  XMP_ROSTER_NONE, false));
    XMP_CHECK(item.group_count == 0);
    xmp_roster_item_free(&item);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_roster_state_preserved(const xmp_test_backend *b)
{
    static const char *const work[] = {"Work"};
    static const char *const next_groups[] = {"Friends", "Work"};
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_roster_item item;
    bool found = false;

    XMP_CHECK(xmp_test_open(b, "roster-state", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "Bob", work, 1, &item, &e) == XMP_OK);
    xmp_roster_item_free(&item);

    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "bob@example.test", XMP_ROSTER_TO,
                                   true, &e) == XMP_OK);

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Bob",
                                  XMP_ROSTER_TO, true));
    XMP_CHECK(groups_equal(&item, work, 1));
    xmp_roster_item_free(&item);

    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "bob@example.test", XMP_ROSTER_TO, true,
                                   &e) == XMP_OK);
    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Bob",
                                  XMP_ROSTER_TO, true));
    XMP_CHECK(groups_equal(&item, work, 1));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "Robert", next_groups, 2, &item, &e) == XMP_OK);
    XMP_CHECK(check_item(&item, "bob@example.test", "Robert", XMP_ROSTER_TO,
                         true));
    XMP_CHECK(groups_equal(&item, next_groups, 2));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Robert",
                                  XMP_ROSTER_TO, true));
    XMP_CHECK(groups_equal(&item, next_groups, 2));
    xmp_roster_item_free(&item);

    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "bob@example.test", XMP_ROSTER_FROM,
                                   false, &e) == XMP_OK);
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Robert",
                                  XMP_ROSTER_FROM, false));
    xmp_roster_item_free(&item);

    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "bob@example.test", XMP_ROSTER_BOTH,
                                   true, &e) == XMP_OK);
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Robert",
                                  XMP_ROSTER_BOTH, true));
    xmp_roster_item_free(&item);

    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "bob@example.test", XMP_ROSTER_NONE,
                                   false, &e) == XMP_OK);
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Robert",
                                  XMP_ROSTER_NONE, false));
    xmp_roster_item_free(&item);

    xmp_error_clear(&e);
    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "ghost@example.test", XMP_ROSTER_TO,
                                   true, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_ITEM &&
              strcmp(e.id, "ghost@example.test") == 0);

    xmp_error_clear(&e);
    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "bob@example.test",
                                   (xmp_roster_subscription)9, false,
                                   &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);

    xmp_error_clear(&e);
    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "bob@example.test",
                                   (xmp_roster_subscription)-1, false,
                                   &e) == XMP_INVALID_ARGUMENT);

    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Robert",
                                  XMP_ROSTER_NONE, false));
    xmp_roster_item_free(&item);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_roster_pending(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_string_list pending;
    bool removed = true;

    XMP_CHECK(xmp_test_open(b, "roster-pending", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    XMP_CHECK(xmp_roster_pending_add(tx, "alice@example.test",
                                      "zed@example.test", &e) == XMP_OK);
    XMP_CHECK(xmp_roster_pending_add(tx, "alice@example.test",
                                      "amy@example.test", &e) == XMP_OK);

    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(pending.count == 2 && pending.items != NULL);
    XMP_CHECK(strcmp(pending.items[0], "amy@example.test") == 0);
    XMP_CHECK(strcmp(pending.items[1], "zed@example.test") == 0);
    xmp_string_list_free(&pending);

    XMP_CHECK(xmp_roster_pending_add(tx, "alice@example.test",
                                      "zed@example.test", &e) == XMP_OK);
    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(pending.count == 2 && pending.items != NULL);
    xmp_string_list_free(&pending);

    removed = false;
    XMP_CHECK(xmp_roster_pending_remove(tx, "alice@example.test",
                                         "amy@example.test", &removed,
                                         &e) == XMP_OK);
    XMP_CHECK(removed);
    removed = true;
    XMP_CHECK(xmp_roster_pending_remove(tx, "alice@example.test",
                                         "missing@example.test", &removed,
                                         &e) == XMP_OK);
    XMP_CHECK(!removed);

    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(pending.count == 1 && pending.items != NULL &&
              strcmp(pending.items[0], "zed@example.test") == 0);
    xmp_string_list_free(&pending);

    removed = false;
    XMP_CHECK(xmp_roster_pending_remove(tx, "alice@example.test",
                                         "zed@example.test", &removed,
                                         &e) == XMP_OK);
    XMP_CHECK(removed);
    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(string_list_is_zeroed(&pending));
    xmp_string_list_free(&pending);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_roster_owners_and_order(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_roster_item item;
    xmp_roster_items items;
    xmp_string_list pending;

    XMP_CHECK(xmp_test_open(b, "roster-owners", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);

    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "zed@example.test",
                             NULL, NULL, 0, &item, &e) == XMP_OK);
    xmp_roster_item_free(&item);
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "amy@example.test",
                             NULL, NULL, 0, &item, &e) == XMP_OK);
    xmp_roster_item_free(&item);
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "mike@example.test",
                             NULL, NULL, 0, &item, &e) == XMP_OK);
    xmp_roster_item_free(&item);
    XMP_CHECK(xmp_roster_set(tx, "bob@example.test", "alice@example.test",
                             NULL, NULL, 0, &item, &e) == XMP_OK);
    xmp_roster_item_free(&item);

    memset(&items, 0xAB, sizeof(items));
    XMP_CHECK(xmp_roster_list(tx, "alice@example.test", &items, &e) ==
              XMP_OK);
    XMP_CHECK(items.count == 3 && items.items != NULL);
    XMP_CHECK(strcmp(items.items[0].jid, "amy@example.test") == 0);
    XMP_CHECK(strcmp(items.items[1].jid, "mike@example.test") == 0);
    XMP_CHECK(strcmp(items.items[2].jid, "zed@example.test") == 0);
    xmp_roster_items_free(&items);

    memset(&items, 0xAB, sizeof(items));
    XMP_CHECK(xmp_roster_list(tx, "bob@example.test", &items, &e) == XMP_OK);
    XMP_CHECK(items.count == 1 && items.items != NULL &&
              strcmp(items.items[0].jid, "alice@example.test") == 0);
    xmp_roster_items_free(&items);

    XMP_CHECK(xmp_roster_pending_add(tx, "alice@example.test",
                                      "p1@example.test", &e) == XMP_OK);
    XMP_CHECK(xmp_roster_pending_add(tx, "bob@example.test",
                                      "p2@example.test", &e) == XMP_OK);

    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(pending.count == 1 && pending.items != NULL &&
              strcmp(pending.items[0], "p1@example.test") == 0);
    xmp_string_list_free(&pending);

    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "bob@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(pending.count == 1 && pending.items != NULL &&
              strcmp(pending.items[0], "p2@example.test") == 0);
    xmp_string_list_free(&pending);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_roster_reopen(const xmp_test_backend *b)
{
    static const char *const input[] = {"Work", "Friends", "Work"};
    static const char *const expected[] = {"Friends", "Work"};
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_roster_item item;
    xmp_roster_items items;
    xmp_string_list pending;
    bool found = false;
    memset(&db, 0, sizeof(db));

    XMP_CHECK(xmp_test_db_path(&db, "roster-reopen") == 0);
    XMP_CHECK(b->open(db.path, &p, &e) == XMP_OK && p != NULL);

    xmp_txn *tx = xmp_test_write(p);
    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "Bobby", input, 3, &item, &e) == XMP_OK);
    xmp_roster_item_free(&item);
    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "bob@example.test", XMP_ROSTER_TO,
                                   true, &e) == XMP_OK);
    XMP_CHECK(xmp_roster_pending_add(tx, "alice@example.test",
                                      "carol@example.test", &e) == XMP_OK);
    xmp_test_commit(tx);
    xmp_close(p);
    p = NULL;

    XMP_CHECK(b->open(db.path, &p, &e) == XMP_OK && p != NULL);
    tx = xmp_test_read(p);

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Bobby",
                                  XMP_ROSTER_TO, true));
    XMP_CHECK(groups_equal(&item, expected, 2));
    xmp_roster_item_free(&item);

    memset(&items, 0xAB, sizeof(items));
    XMP_CHECK(xmp_roster_list(tx, "alice@example.test", &items, &e) ==
              XMP_OK);
    XMP_CHECK(items.count == 1 && items.items != NULL);
    XMP_CHECK(check_item(&items.items[0], "bob@example.test", "Bobby",
                         XMP_ROSTER_TO, true));
    XMP_CHECK(groups_equal(&items.items[0], expected, 2));
    xmp_roster_items_free(&items);

    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(pending.count == 1 && pending.items != NULL &&
              strcmp(pending.items[0], "carol@example.test") == 0);
    xmp_string_list_free(&pending);

    xmp_test_commit(tx);
    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_roster_read_tx_and_invalid_args(const xmp_test_backend *b)
{
    static const char *const bad_groups_null[] = {NULL};
    static const char *const bad_groups_empty[] = {""};
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_roster_item item;
    xmp_roster_items items;
    xmp_string_list pending;
    bool found = true;
    bool removed = true;

    XMP_CHECK(xmp_test_open(b, "roster-invalid", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "Original", NULL, 0, &item, &e) == XMP_OK);
    xmp_roster_item_free(&item);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "carol@example.test",
                             "Changed", NULL, 0, &item, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(roster_item_is_zeroed(&item));
    removed = true;
    XMP_CHECK(xmp_roster_remove(tx, "alice@example.test", "bob@example.test",
                                &removed, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test",
                                   "bob@example.test", XMP_ROSTER_TO,
                                   true, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_pending_add(tx, "alice@example.test",
                                      "bob@example.test", &e) ==
              XMP_INVALID_ARGUMENT);
    removed = true;
    XMP_CHECK(xmp_roster_pending_remove(tx, "alice@example.test",
                                         "bob@example.test", &removed,
                                         &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Original",
                                  XMP_ROSTER_NONE, false));
    xmp_roster_item_free(&item);

    memset(&items, 0xAB, sizeof(items));
    XMP_CHECK(xmp_roster_list(tx, "alice@example.test", &items, &e) ==
              XMP_OK);
    XMP_CHECK(items.count == 1 && items.items != NULL);
    xmp_roster_items_free(&items);

    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", &pending,
                                      &e) == XMP_OK);
    XMP_CHECK(string_list_is_zeroed(&pending));
    xmp_string_list_free(&pending);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&item, 0xAB, sizeof(item));
    XMP_CHECK(xmp_roster_set(NULL, "alice@example.test", "bob@example.test",
                             NULL, NULL, 0, &item, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(roster_item_is_zeroed(&item));
    XMP_CHECK(xmp_roster_set(tx, NULL, "bob@example.test", NULL, NULL, 0,
                             &item, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(roster_item_is_zeroed(&item));
    XMP_CHECK(xmp_roster_set(tx, "", "bob@example.test", NULL, NULL, 0,
                             &item, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", NULL, NULL, NULL, 0,
                             &item, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "", NULL, NULL, 0,
                             &item, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, NULL, 0, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             NULL, NULL, 1, &item, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(roster_item_is_zeroed(&item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "Changed", bad_groups_null, 1, &item, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(roster_item_is_zeroed(&item));
    XMP_CHECK(xmp_roster_set(tx, "alice@example.test", "bob@example.test",
                             "Changed", bad_groups_empty, 1, &item, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(roster_item_is_zeroed(&item));

    memset(&item, 0xAB, sizeof(item));
    found = false;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_OK);
    XMP_CHECK(found && check_item(&item, "bob@example.test", "Original",
                                  XMP_ROSTER_NONE, false));
    xmp_roster_item_free(&item);

    memset(&item, 0xAB, sizeof(item));
    found = true;
    XMP_CHECK(xmp_roster_get(NULL, "alice@example.test", "bob@example.test",
                             &item, &found, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found && roster_item_is_zeroed(&item));
    found = true;
    XMP_CHECK(xmp_roster_get(tx, NULL, "bob@example.test", &item, &found,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found && roster_item_is_zeroed(&item));
    found = true;
    XMP_CHECK(xmp_roster_get(tx, "", "bob@example.test", &item, &found,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found && roster_item_is_zeroed(&item));
    found = true;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", NULL, &item, &found,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found && roster_item_is_zeroed(&item));
    found = true;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "", &item, &found,
                             &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found && roster_item_is_zeroed(&item));
    found = true;
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             NULL, &found, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found);
    XMP_CHECK(xmp_roster_get(tx, "alice@example.test", "bob@example.test",
                             &item, NULL, &e) == XMP_INVALID_ARGUMENT);

    memset(&items, 0xAB, sizeof(items));
    XMP_CHECK(xmp_roster_list(NULL, "alice@example.test", &items, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(roster_items_is_zeroed(&items));
    XMP_CHECK(xmp_roster_list(tx, NULL, &items, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(roster_items_is_zeroed(&items));
    XMP_CHECK(xmp_roster_list(tx, "", &items, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(roster_items_is_zeroed(&items));
    XMP_CHECK(xmp_roster_list(tx, "alice@example.test", NULL, &e) ==
              XMP_INVALID_ARGUMENT);

    removed = true;
    XMP_CHECK(xmp_roster_remove(NULL, "alice@example.test", "bob@example.test",
                                &removed, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    removed = true;
    XMP_CHECK(xmp_roster_remove(tx, NULL, "bob@example.test", &removed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    removed = true;
    XMP_CHECK(xmp_roster_remove(tx, "", "bob@example.test", &removed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    removed = true;
    XMP_CHECK(xmp_roster_remove(tx, "alice@example.test", NULL, &removed,
                                &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    removed = true;
    XMP_CHECK(xmp_roster_remove(tx, "alice@example.test", "", &removed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    XMP_CHECK(xmp_roster_remove(tx, "alice@example.test", "bob@example.test",
                                NULL, &e) == XMP_INVALID_ARGUMENT);

    XMP_CHECK(xmp_roster_set_state(NULL, "alice@example.test",
                                   "bob@example.test", XMP_ROSTER_TO, true,
                                   &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_set_state(tx, NULL, "bob@example.test",
                                   XMP_ROSTER_TO, true, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_set_state(tx, "", "bob@example.test", XMP_ROSTER_TO,
                                   true, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test", NULL,
                                   XMP_ROSTER_TO, true, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_set_state(tx, "alice@example.test", "", XMP_ROSTER_TO,
                                   true, &e) == XMP_INVALID_ARGUMENT);

    XMP_CHECK(xmp_roster_pending_add(NULL, "alice@example.test",
                                      "bob@example.test", &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_pending_add(tx, NULL, "bob@example.test", &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_pending_add(tx, "", "bob@example.test", &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_pending_add(tx, "alice@example.test", NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_roster_pending_add(tx, "alice@example.test", "", &e) ==
              XMP_INVALID_ARGUMENT);

    removed = true;
    XMP_CHECK(xmp_roster_pending_remove(NULL, "alice@example.test",
                                         "bob@example.test", &removed,
                                         &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    removed = true;
    XMP_CHECK(xmp_roster_pending_remove(tx, NULL, "bob@example.test",
                                         &removed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    removed = true;
    XMP_CHECK(xmp_roster_pending_remove(tx, "", "bob@example.test",
                                         &removed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    removed = true;
    XMP_CHECK(xmp_roster_pending_remove(tx, "alice@example.test", NULL,
                                         &removed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    removed = true;
    XMP_CHECK(xmp_roster_pending_remove(tx, "alice@example.test", "",
                                         &removed, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!removed);
    XMP_CHECK(xmp_roster_pending_remove(tx, "alice@example.test",
                                         "bob@example.test", NULL, &e) ==
              XMP_INVALID_ARGUMENT);

    memset(&pending, 0xAB, sizeof(pending));
    XMP_CHECK(xmp_roster_pending_list(NULL, "alice@example.test", &pending,
                                      &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(string_list_is_zeroed(&pending));
    XMP_CHECK(xmp_roster_pending_list(tx, NULL, &pending, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(string_list_is_zeroed(&pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "", &pending, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(string_list_is_zeroed(&pending));
    XMP_CHECK(xmp_roster_pending_list(tx, "alice@example.test", NULL, &e) ==
              XMP_INVALID_ARGUMENT);

    xmp_roster_item_free(NULL);
    xmp_roster_items_free(NULL);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

int xmp_contract_roster(const xmp_test_backend *b)
{
    if (!b || !b->open) {
        fprintf(stderr, "xmp_contract_roster: invalid backend\n");
        return 1;
    }
    int failures = 0;
    failures += test_roster_empty(b) != 0;
    failures += test_roster_set_get_defaults(b) != 0;
    failures += test_roster_groups_sorted_dedup(b) != 0;
    failures += test_roster_sixty_four_groups(b) != 0;
    failures += test_roster_name_and_removal(b) != 0;
    failures += test_roster_state_preserved(b) != 0;
    failures += test_roster_pending(b) != 0;
    failures += test_roster_owners_and_order(b) != 0;
    failures += test_roster_reopen(b) != 0;
    failures += test_roster_read_tx_and_invalid_args(b) != 0;
    if (failures != 0) {
        fprintf(stderr, "%s: %d roster contract test(s) failed\n",
                b->name ? b->name : "backend", failures);
    }
    return failures;
}
