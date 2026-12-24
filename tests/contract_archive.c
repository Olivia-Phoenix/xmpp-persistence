#include "contract.h"
#include "test_support.h"
#include "xmp_internal.h"
#include "xmpp_persistence.h"

#include <stdio.h>
#include <string.h>

static int test_uid_format_and_uniqueness(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char uids[1000][XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "uid-format", &db, &p) == XMP_OK);
    for (size_t i = 0; i < 1000; i++) {
        XMP_CHECK(xmp_new_uid(p, uids[i], &e) == XMP_OK);
        XMP_CHECK(strlen(uids[i]) == XMP_UID_LEN);
        XMP_CHECK(xmp_uid_valid(uids[i]));
        XMP_CHECK(uids[i][14] == '4');
        XMP_CHECK(strchr("89ab", uids[i][19]) != NULL);
    }
    for (size_t i = 0; i < 1000; i++) {
        for (size_t j = i + 1; j < 1000; j++) {
            XMP_CHECK(strcmp(uids[i], uids[j]) != 0);
        }
    }
    XMP_CHECK(xmp_new_uid(p, NULL, &e) == XMP_INVALID_ARGUMENT);
    char zeroed[XMP_UID_BUF];
    memset(zeroed, 'x', sizeof(zeroed));
    XMP_CHECK(xmp_new_uid(NULL, zeroed, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(zeroed[0] == '\0');
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_append_idempotent_same_archive(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char u1[XMP_UID_BUF];
    xmp_test_uid(u1, 1);

    XMP_CHECK(xmp_test_open(b, "append-idem", &db, &p) == XMP_OK);
    xmp_new_message m =
        xmp_test_msg("bob@x", 1000, "<message>one</message>", "one");
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 1000);
    m.ts = 2000;
    m.body = "two";
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == false && r.ts == 1000);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool has = true;
    bool ex = false;
    xmp_archive_bounds bd;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, u1) == 0 &&
              strcmp(bd.last_uid, u1) == 0 && bd.first_ts == 1000 &&
              bd.last_ts == 1000);
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && ex);
    XMP_CHECK(xmp_exists(tx, "other@x", u1, &ex, &e) == XMP_OK && !ex);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_append_same_uid_other_archive_invalid(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char u1[XMP_UID_BUF];
    xmp_test_uid(u1, 2);

    XMP_CHECK(xmp_test_open(b, "append-other-archive", &db, &p) == XMP_OK);
    xmp_new_message m =
        xmp_test_msg("bob@x", 500, "<message>a</message>", "a");
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 500);
    r.stored = true;
    r.ts = 77;
    XMP_CHECK(xmp_append(tx, "bob@x", u1, &m, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    memset(&bd, 0xAB, sizeof(bd));
    bool has = true;
    XMP_CHECK(xmp_bounds(tx, "bob@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "bob@x", u1, &ex, &e) == XMP_OK && !ex);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_append_clamps_timestamps_backwards(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char ua[XMP_UID_BUF], ub[XMP_UID_BUF], uc[XMP_UID_BUF],
        un[XMP_UID_BUF];
    xmp_test_uid(ua, 3);
    xmp_test_uid(ub, 4);
    xmp_test_uid(uc, 5);
    xmp_test_uid(un, 6);

    XMP_CHECK(xmp_test_open(b, "append-clamp", &db, &p) == XMP_OK);
    xmp_new_message ma =
        xmp_test_msg("bob@x", 2000, "<message>A</message>", "A");
    xmp_new_message mb =
        xmp_test_msg("bob@x", 1500, "<message>B</message>", "B");
    xmp_new_message mc =
        xmp_test_msg("bob@x", 2500, "<message>C</message>", "C");
    xmp_new_message mn =
        xmp_test_msg("bob@x", -5, "<message>N</message>", "N");
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_append(tx, "alice@x", ua, &ma, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 2000);
    XMP_CHECK(xmp_append(tx, "alice@x", ub, &mb, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 2000);
    xmp_archive_bounds wbd;
    bool whas = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &wbd, &whas, &e) == XMP_OK);
    XMP_CHECK(whas && strcmp(wbd.first_uid, ua) == 0 &&
              wbd.first_ts == 2000 && strcmp(wbd.last_uid, ub) == 0 &&
              wbd.last_ts == 2000);
    XMP_CHECK(xmp_append(tx, "alice@x", uc, &mc, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 2500);
    XMP_CHECK(xmp_append(tx, "neg@x", un, &mn, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, ua) == 0 && bd.first_ts == 2000 &&
              strcmp(bd.last_uid, uc) == 0 && bd.last_ts == 2500);
    XMP_CHECK(xmp_bounds(tx, "neg@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, un) == 0 && bd.first_ts == 0 &&
              strcmp(bd.last_uid, un) == 0 && bd.last_ts == 0);
    memset(&bd, 0xAB, sizeof(bd));
    has = true;
    XMP_CHECK(xmp_bounds(tx, "hole@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_append_rejects_invalid_arguments(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char good[XMP_UID_BUF];
    xmp_test_uid(good, 42);

    XMP_CHECK(xmp_test_open(b, "append-invalid", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    xmp_new_message m =
        xmp_test_msg("bob@x", 100, "<message>x</message>", "x");
    xmp_append_result r;

    static const char *const bad_uids[] = {
        "",
        "not-a-uid",
        "00000000-0000-4000-8000-00000000000A",
        "00000000-0000-5000-8000-000000000001",
        "00000000-0000-4000-c000-000000000001",
        "00000000-0000-4000-8000-000000000001x",
    };
    for (size_t i = 0; i < sizeof(bad_uids) / sizeof(bad_uids[0]); i++) {
        r.stored = true;
        r.ts = 99;
        XMP_CHECK(xmp_append(tx, "alice@x", bad_uids[i], &m, &r, &e) ==
                  XMP_INVALID_ARGUMENT);
        XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
        XMP_CHECK(r.stored == false && r.ts == 0);
    }
    r.stored = true;
    r.ts = 99;
    XMP_CHECK(xmp_append(tx, "alice@x", NULL, &m, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);

    r.stored = true;
    r.ts = 99;
    XMP_CHECK(xmp_append(tx, "", good, &m, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);
    r.stored = true;
    r.ts = 99;
    XMP_CHECK(xmp_append(tx, NULL, good, &m, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);

    r.stored = true;
    r.ts = 99;
    XMP_CHECK(xmp_append(tx, "alice@x", good, NULL, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);

    r.stored = true;
    r.ts = 99;
    XMP_CHECK(xmp_append(NULL, "alice@x", good, &m, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);

    xmp_new_message bad = m;
    bad.kind = (xmp_kind)7;
    r.stored = true;
    r.ts = 99;
    XMP_CHECK(xmp_append(tx, "alice@x", good, &bad, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);

    bad = m;
    bad.with_jid = "";
    XMP_CHECK(xmp_append(tx, "alice@x", good, &bad, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    bad = m;
    bad.with_jid = NULL;
    XMP_CHECK(xmp_append(tx, "alice@x", good, &bad, &r, &e) ==
              XMP_INVALID_ARGUMENT);

    bad = m;
    bad.stanza.data = NULL;
    bad.stanza.len = 0;
    XMP_CHECK(xmp_append(tx, "alice@x", good, &bad, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    bad = m;
    bad.stanza.data = (const uint8_t *)"";
    bad.stanza.len = 0;
    XMP_CHECK(xmp_append(tx, "alice@x", good, &bad, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    bad = m;
    bad.stanza.data = NULL;
    bad.stanza.len = 3;
    XMP_CHECK(xmp_append(tx, "alice@x", good, &bad, &r, &e) ==
              XMP_INVALID_ARGUMENT);

    xmp_mirror_ref mr;
    memset(&mr, 0, sizeof(mr));
    snprintf(mr.uid, sizeof(mr.uid), "%s", good);
    mr.archive = "";
    bad = m;
    bad.mirror_of = &mr;
    r.stored = true;
    r.ts = 99;
    XMP_CHECK(xmp_append(tx, "alice@x", good, &bad, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);
    mr.archive = "room@muc#1";
    snprintf(mr.uid, sizeof(mr.uid), "bad");
    XMP_CHECK(xmp_append(tx, "alice@x", good, &bad, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    mr.archive = NULL;
    snprintf(mr.uid, sizeof(mr.uid), "%s", good);
    XMP_CHECK(xmp_append(tx, "alice@x", good, &bad, &r, &e) ==
              XMP_INVALID_ARGUMENT);

    r.stored = true;
    r.ts = 99;
    XMP_CHECK(xmp_append(tx, "alice@x", "not-a-uid", &m, &r, NULL) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);

    xmp_new_message valid =
        xmp_test_msg("bob@x", 100, "<message>ok</message>", NULL);
    r.stored = false;
    r.ts = 0;
    XMP_CHECK(xmp_append(tx, "alice@x", good, &valid, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 100);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, good) == 0 &&
              bd.first_ts == 100 && strcmp(bd.last_uid, good) == 0 &&
              bd.last_ts == 100);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_append_in_read_txn_is_invalid_argument(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char u1[XMP_UID_BUF];
    xmp_test_uid(u1, 7);

    XMP_CHECK(xmp_test_open(b, "append-read-txn", &db, &p) == XMP_OK);
    xmp_new_message m =
        xmp_test_msg("bob@x", 100, "<message>r</message>", "r");
    xmp_txn *tx = xmp_test_read(p);
    r.stored = true;
    r.ts = 88;
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);

    xmp_archive_bounds bd;
    memset(&bd, 0xAB, sizeof(bd));
    bool has = true;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    has = true;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK && !has);
    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && !ex);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_rollback_leaves_nothing(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char u1[XMP_UID_BUF];
    xmp_test_uid(u1, 8);

    XMP_CHECK(xmp_test_open(b, "rollback", &db, &p) == XMP_OK);
    xmp_new_message m =
        xmp_test_msg("bob@x", 123, "<message>z</message>", "z");
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 123);
    xmp_test_rollback(tx);

    tx = xmp_test_read(p);
    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && !ex);
    xmp_archive_bounds bd;
    bool has = true;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int reopen_same_db(const xmp_test_backend *b, const xmp_test_db *db,
                          xmp_persistence **out, xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    return (int)b->open(db->path, out, err);
}

static int test_commit_persists_across_reopen(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char u1[XMP_UID_BUF];
    xmp_test_uid(u1, 9);

    XMP_CHECK(xmp_test_open(b, "reopen", &db, &p) == XMP_OK);
    xmp_new_message m =
        xmp_test_msg("bob@x", 700, "<message>p</message>", "p");
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 700);
    xmp_test_commit(tx);

    xmp_persistence *p2 = (xmp_persistence *)1;
    XMP_CHECK(reopen_same_db(b, &db, &p2, &e) == XMP_UNAVAILABLE);
    XMP_CHECK(p2 == NULL);

    xmp_close(p);
    p = NULL;
    XMP_CHECK(reopen_same_db(b, &db, &p, &e) == XMP_OK);
    XMP_CHECK(p != NULL);

    tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, u1) == 0 && bd.first_ts == 700 &&
              strcmp(bd.last_uid, u1) == 0 && bd.last_ts == 700);
    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && ex);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_read_snapshot_ignores_later_commit(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char u1[XMP_UID_BUF];
    xmp_test_uid(u1, 10);

    XMP_CHECK(xmp_test_open(b, "snapshot", &db, &p) == XMP_OK);
    xmp_txn *rtx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = true;
    XMP_CHECK(xmp_bounds(rtx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has);

    xmp_new_message m =
        xmp_test_msg("bob@x", 400, "<message>s</message>", "s");
    xmp_txn *wtx = xmp_test_write(p);
    XMP_CHECK(xmp_append(wtx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 400);
    xmp_test_commit(wtx);

    has = true;
    XMP_CHECK(xmp_bounds(rtx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    bool ex = true;
    XMP_CHECK(xmp_exists(rtx, "alice@x", u1, &ex, &e) == XMP_OK && !ex);
    xmp_test_commit(rtx);

    rtx = xmp_test_read(p);
    has = false;
    XMP_CHECK(xmp_bounds(rtx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, u1) == 0 && bd.first_ts == 400 &&
              strcmp(bd.last_uid, u1) == 0 && bd.last_ts == 400);
    xmp_test_commit(rtx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_bounds_tracks_first_and_last(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char ua[XMP_UID_BUF], ub[XMP_UID_BUF], uc[XMP_UID_BUF];
    xmp_test_uid(ua, 11);
    xmp_test_uid(ub, 12);
    xmp_test_uid(uc, 13);

    XMP_CHECK(xmp_test_open(b, "bounds-order", &db, &p) == XMP_OK);
    xmp_new_message ma =
        xmp_test_msg("bob@x", 100, "<message>A</message>", "A");
    xmp_new_message mb =
        xmp_test_msg("bob@x", 200, "<message>B</message>", "B");
    xmp_new_message mc =
        xmp_test_msg("bob@x", 300, "<message>C</message>", "C");
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_append(tx, "alice@x", ua, &ma, &r, &e) == XMP_OK);
    XMP_CHECK(xmp_append(tx, "alice@x", ub, &mb, &r, &e) == XMP_OK);
    XMP_CHECK(xmp_append(tx, "alice@x", uc, &mc, &r, &e) == XMP_OK);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, ua) == 0 && bd.first_ts == 100 &&
              strcmp(bd.last_uid, uc) == 0 && bd.last_ts == 300);
    memset(&bd, 0xAB, sizeof(bd));
    has = true;
    XMP_CHECK(xmp_bounds(tx, "unknown@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "unknown@x", ua, &ex, &e) == XMP_OK && !ex);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_bounds_exists_reject_invalid_arguments(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char good[XMP_UID_BUF];
    xmp_test_uid(good, 14);

    XMP_CHECK(xmp_test_open(b, "bounds-invalid", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = true;
    memset(&bd, 0xAB, sizeof(bd));
    XMP_CHECK(xmp_bounds(tx, "", &bd, &has, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    memset(&bd, 0xAB, sizeof(bd));
    has = true;
    XMP_CHECK(xmp_bounds(tx, NULL, &bd, &has, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_ts == 0);
    XMP_CHECK(xmp_bounds(tx, "alice@x", NULL, &has, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    memset(&bd, 0xAB, sizeof(bd));
    has = true;
    XMP_CHECK(xmp_bounds(NULL, "alice@x", &bd, &has, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.first_ts == 0);

    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "", good, &ex, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!ex);
    ex = true;
    XMP_CHECK(xmp_exists(tx, NULL, good, &ex, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(!ex);
    ex = true;
    XMP_CHECK(xmp_exists(tx, "alice@x", "not-a-uid", &ex, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!ex);
    ex = true;
    XMP_CHECK(xmp_exists(tx, "alice@x", NULL, &ex, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!ex);
    XMP_CHECK(xmp_exists(tx, "alice@x", good, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    ex = true;
    XMP_CHECK(xmp_exists(NULL, "alice@x", good, &ex, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!ex);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

int xmp_contract_archive(const xmp_test_backend *b)
{
    if (!b || !b->open) {
        fprintf(stderr, "xmp_contract_archive: invalid backend\n");
        return 1;
    }
    int failures = 0;
    failures += test_uid_format_and_uniqueness(b) != 0;
    failures += test_append_idempotent_same_archive(b) != 0;
    failures += test_append_same_uid_other_archive_invalid(b) != 0;
    failures += test_append_clamps_timestamps_backwards(b) != 0;
    failures += test_append_rejects_invalid_arguments(b) != 0;
    failures += test_append_in_read_txn_is_invalid_argument(b) != 0;
    failures += test_rollback_leaves_nothing(b) != 0;
    failures += test_commit_persists_across_reopen(b) != 0;
    failures += test_read_snapshot_ignores_later_commit(b) != 0;
    failures += test_bounds_tracks_first_and_last(b) != 0;
    failures += test_bounds_exists_reject_invalid_arguments(b) != 0;
    if (failures != 0) {
        fprintf(stderr, "%s: %d archive contract test(s) failed\n",
                b->name ? b->name : "backend", failures);
    }
    return failures;
}
