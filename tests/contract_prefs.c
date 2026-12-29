#include "contract.h"
#include "test_support.h"
#include "xmpp_persistence.h"

#include <stdio.h>
#include <string.h>

static int string_list_is_zeroed(const xmp_string_list *list)
{
    return list->items == NULL && list->count == 0;
}

static int prefs_is_zeroed(const xmp_mam_prefs *prefs)
{
    return prefs->default_pref == XMP_MAM_DEFAULT_ALWAYS &&
           string_list_is_zeroed(&prefs->always) &&
           string_list_is_zeroed(&prefs->never);
}

static int list_equals(const xmp_string_list *list,
                       const char *const *expected, size_t count)
{
    if (list->count != count) {
        return 0;
    }
    if (count == 0) {
        return 1;
    }
    if (!list->items) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        if (!list->items[i] || strcmp(list->items[i], expected[i]) != 0) {
            return 0;
        }
    }
    return 1;
}

static int test_prefs_default(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_mam_prefs prefs;
    bool found = true;

    XMP_CHECK(xmp_test_open(b, "prefs-default", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);

    memset(&prefs, 0xAB, sizeof(prefs));
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@example.test", &prefs, &found,
                                &e) == XMP_OK);
    XMP_CHECK(!found);
    XMP_CHECK(prefs.default_pref == XMP_MAM_DEFAULT_ALWAYS);
    XMP_CHECK(string_list_is_zeroed(&prefs.always));
    XMP_CHECK(string_list_is_zeroed(&prefs.never));
    xmp_mam_prefs_free(&prefs);
    XMP_CHECK(prefs_is_zeroed(&prefs));

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_prefs_roundtrip_replace(const xmp_test_backend *b)
{
    static const char *const expected_always[] = {"a@example.test",
                                                 "z@example.test"};
    static const char *const expected_never[] = {"b@example.test"};
    static const char *const expected_replaced_never[] = {"m@example.test"};
    char *always_items[] = {"z@example.test", "a@example.test"};
    char *never_items[] = {"b@example.test"};
    char *replaced_never[] = {"m@example.test"};
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_mam_prefs in;
    xmp_mam_prefs out;
    bool found = false;

    XMP_CHECK(xmp_test_open(b, "prefs-roundtrip", &db, &p) == XMP_OK);

    memset(&in, 0, sizeof(in));
    in.default_pref = XMP_MAM_DEFAULT_ROSTER;
    in.always.items = always_items;
    in.always.count = 2;
    in.never.items = never_items;
    in.never.count = 1;

    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &in, &e) == XMP_OK);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@example.test", &out, &found, &e) ==
              XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_ROSTER);
    XMP_CHECK(list_equals(&out.always, expected_always, 2));
    XMP_CHECK(list_equals(&out.never, expected_never, 1));
    xmp_mam_prefs_free(&out);
    xmp_test_commit(tx);

    memset(&in, 0, sizeof(in));
    in.default_pref = XMP_MAM_DEFAULT_NEVER;
    in.never.items = replaced_never;
    in.never.count = 1;
    tx = xmp_test_write(p);
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &in, &e) == XMP_OK);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@example.test", &out, &found, &e) ==
              XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_NEVER);
    XMP_CHECK(list_equals(&out.always, NULL, 0));
    XMP_CHECK(list_equals(&out.never, expected_replaced_never, 1));
    xmp_mam_prefs_free(&out);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_prefs_invalid_args(const xmp_test_backend *b)
{
    static const char *const baseline_always[] = {"orig@example.test"};
    static const char *const collapsed_always[] = {"dup@example.test",
                                                   "other@example.test"};
    static const char *const overlap_jids[] = {"same@example.test"};
    char *orig_items[] = {"orig@example.test"};
    char *dup_items[] = {"dup@example.test", "dup@example.test",
                         "other@example.test"};
    char *overlap_items[] = {"same@example.test"};
    char *null_item[] = {NULL};
    char *empty_item[] = {""};
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_mam_prefs valid;
    xmp_mam_prefs bad;
    xmp_mam_prefs out;
    bool found = false;

    XMP_CHECK(xmp_test_open(b, "prefs-invalid", &db, &p) == XMP_OK);

    memset(&valid, 0, sizeof(valid));
    valid.default_pref = XMP_MAM_DEFAULT_NEVER;
    valid.always.items = orig_items;
    valid.always.count = 1;

    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &valid, &e) ==
              XMP_OK);

    XMP_CHECK(xmp_mam_prefs_set(NULL, "alice@example.test", &valid, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_mam_prefs_set(tx, NULL, &valid, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_mam_prefs_set(tx, "", &valid, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", NULL, &e) ==
              XMP_INVALID_ARGUMENT);

    bad = valid;
    bad.default_pref = (xmp_mam_default)3;
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &bad, &e) ==
              XMP_INVALID_ARGUMENT);

    bad = valid;
    bad.always.items = null_item;
    bad.always.count = 1;
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &bad, &e) ==
              XMP_INVALID_ARGUMENT);

    bad = valid;
    bad.never.items = empty_item;
    bad.never.count = 1;
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &bad, &e) ==
              XMP_INVALID_ARGUMENT);

    bad = valid;
    bad.always.items = NULL;
    bad.always.count = 1;
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &bad, &e) ==
              XMP_INVALID_ARGUMENT);

    memset(&bad, 0, sizeof(bad));
    bad.default_pref = XMP_MAM_DEFAULT_ROSTER;
    bad.always.items = dup_items;
    bad.always.count = 3;
    XMP_CHECK(xmp_mam_prefs_set(tx, "bob@example.test", &bad, &e) == XMP_OK);

    memset(&bad, 0, sizeof(bad));
    bad.default_pref = XMP_MAM_DEFAULT_ALWAYS;
    bad.always.items = overlap_items;
    bad.always.count = 1;
    bad.never.items = overlap_items;
    bad.never.count = 1;
    XMP_CHECK(xmp_mam_prefs_set(tx, "carol@example.test", &bad, &e) == XMP_OK);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@example.test", &out, &found, &e) ==
              XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_NEVER);
    XMP_CHECK(list_equals(&out.always, baseline_always, 1));
    XMP_CHECK(list_equals(&out.never, NULL, 0));
    xmp_mam_prefs_free(&out);

    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "bob@example.test", &out, &found, &e) ==
              XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_ROSTER);
    XMP_CHECK(list_equals(&out.always, collapsed_always, 2));
    XMP_CHECK(list_equals(&out.never, NULL, 0));
    xmp_mam_prefs_free(&out);

    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "carol@example.test", &out, &found, &e) ==
              XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_ALWAYS);
    XMP_CHECK(list_equals(&out.always, overlap_jids, 1));
    XMP_CHECK(list_equals(&out.never, overlap_jids, 1));
    xmp_mam_prefs_free(&out);

    memset(&out, 0xAB, sizeof(out));
    found = true;
    XMP_CHECK(xmp_mam_prefs_get(NULL, "alice@example.test", &out, &found,
                                &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found && prefs_is_zeroed(&out));

    memset(&out, 0xAB, sizeof(out));
    found = true;
    XMP_CHECK(xmp_mam_prefs_get(tx, NULL, &out, &found, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found && prefs_is_zeroed(&out));

    memset(&out, 0xAB, sizeof(out));
    found = true;
    XMP_CHECK(xmp_mam_prefs_get(tx, "", &out, &found, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found && prefs_is_zeroed(&out));

    found = true;
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@example.test", NULL, &found, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!found);

    memset(&out, 0xAB, sizeof(out));
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@example.test", &out, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(prefs_is_zeroed(&out));

    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &valid, &e) ==
              XMP_INVALID_ARGUMENT);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_prefs_cascade_and_owner_isolation(const xmp_test_backend *b)
{
    static const char *const alice_v1_always[] = {"a1@example.test",
                                                 "a2@example.test"};
    static const char *const alice_v1_never[] = {"n1@example.test"};
    static const char *const bob_always[] = {"b1@example.test"};
    static const char *const alice_v2_always[] = {"z1@example.test"};
    char *a1_always[] = {"a2@example.test", "a1@example.test"};
    char *a1_never[] = {"n1@example.test"};
    char *b_always[] = {"b1@example.test"};
    char *a2_always[] = {"z1@example.test"};
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_mam_prefs in;
    xmp_mam_prefs out;
    bool found = false;
    memset(&db, 0, sizeof(db));

    XMP_CHECK(xmp_test_db_path(&db, "prefs-isolation") == 0);
    XMP_CHECK(b->open(db.path, &p, &e) == XMP_OK && p != NULL);

    memset(&in, 0, sizeof(in));
    in.default_pref = XMP_MAM_DEFAULT_ROSTER;
    in.always.items = a1_always;
    in.always.count = 2;
    in.never.items = a1_never;
    in.never.count = 1;

    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &in, &e) == XMP_OK);
    memset(&in, 0, sizeof(in));
    in.default_pref = XMP_MAM_DEFAULT_NEVER;
    in.always.items = b_always;
    in.always.count = 1;
    XMP_CHECK(xmp_mam_prefs_set(tx, "bob@example.test", &in, &e) == XMP_OK);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@example.test", &out, &found, &e) ==
              XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_ROSTER);
    XMP_CHECK(list_equals(&out.always, alice_v1_always, 2));
    XMP_CHECK(list_equals(&out.never, alice_v1_never, 1));
    xmp_mam_prefs_free(&out);

    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "bob@example.test", &out, &found, &e) ==
              XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_NEVER);
    XMP_CHECK(list_equals(&out.always, bob_always, 1));
    XMP_CHECK(list_equals(&out.never, NULL, 0));
    xmp_mam_prefs_free(&out);
    xmp_test_commit(tx);

    memset(&in, 0, sizeof(in));
    in.default_pref = XMP_MAM_DEFAULT_ROSTER;
    in.always.items = a2_always;
    in.always.count = 1;
    tx = xmp_test_write(p);
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@example.test", &in, &e) == XMP_OK);
    xmp_test_commit(tx);

    xmp_close(p);
    p = NULL;
    XMP_CHECK(b->open(db.path, &p, &e) == XMP_OK && p != NULL);

    tx = xmp_test_read(p);
    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@example.test", &out, &found, &e) ==
              XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_ROSTER);
    XMP_CHECK(list_equals(&out.always, alice_v2_always, 1));
    XMP_CHECK(list_equals(&out.never, NULL, 0));
    xmp_mam_prefs_free(&out);

    memset(&out, 0xAB, sizeof(out));
    found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "bob@example.test", &out, &found, &e) ==
              XMP_OK);
    XMP_CHECK(found);
    XMP_CHECK(out.default_pref == XMP_MAM_DEFAULT_NEVER);
    XMP_CHECK(list_equals(&out.always, bob_always, 1));
    XMP_CHECK(list_equals(&out.never, NULL, 0));
    xmp_mam_prefs_free(&out);
    xmp_test_commit(tx);

    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

int xmp_contract_prefs(const xmp_test_backend *b)
{
    if (!b || !b->open) {
        fprintf(stderr, "xmp_contract_prefs: invalid backend\n");
        return 1;
    }
    int failures = 0;
    failures += test_prefs_default(b) != 0;
    failures += test_prefs_roundtrip_replace(b) != 0;
    failures += test_prefs_invalid_args(b) != 0;
    failures += test_prefs_cascade_and_owner_isolation(b) != 0;
    if (failures != 0) {
        fprintf(stderr, "%s: %d prefs contract test(s) failed\n",
                b->name ? b->name : "backend", failures);
    }
    return failures;
}
