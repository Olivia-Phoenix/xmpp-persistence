#include "contract.h"
#include "test_support.h"
#include "xmpp_persistence.h"

#include <stdio.h>
#include <string.h>

static int uid_valid(const char *uid)
{
    if (strlen(uid) != XMP_UID_LEN) {
        return 0;
    }
    for (size_t i = 0; i < XMP_UID_LEN; i++) {
        char c = uid[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') {
                return 0;
            }
            continue;
        }
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return 0;
        }
    }
    return 1;
}

static int test_uid_format_and_uniqueness(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char uids[1000][XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "uid-format", &db, &p) == XMP_OK);
    XMP_CHECK(uid_valid("00000000-0000-4000-8000-000000000000"));
    XMP_CHECK(!uid_valid("00000000-0000-4000-8000-00000000000"));
    XMP_CHECK(!uid_valid("00000000-0000-4000-8000-00000000000A"));
    XMP_CHECK(!uid_valid("00000000_0000-4000-8000-000000000000"));
    XMP_CHECK(!uid_valid("00000000-0000-4000-8000-00000000000g"));
    for (size_t i = 0; i < 1000; i++) {
        XMP_CHECK(xmp_new_uid(p, uids[i], &e) == XMP_OK);
        XMP_CHECK(strlen(uids[i]) == XMP_UID_LEN);
        XMP_CHECK(uid_valid(uids[i]));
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

static int append_row(xmp_txn *tx, const char *archive,
                      char uid_out[XMP_UID_BUF], unsigned uid_n,
                      const char *with_jid, int64_t ts, xmp_kind kind)
{
    char stanza[64];
    char body[32];
    snprintf(stanza, sizeof(stanza), "<message id='%u'/>", uid_n);
    snprintf(body, sizeof(body), "body %u", uid_n);
    xmp_test_uid(uid_out, uid_n);
    xmp_new_message m = xmp_test_msg(with_jid, ts, stanza, body);
    m.kind = kind;
    xmp_append_result r;
    xmp_error e;
    xmp_status status = xmp_append(tx, archive, uid_out, &m, &r, &e);
    if (status != XMP_OK || !r.stored) {
        return 1;
    }
    return 0;
}

static int page_has(const xmp_archive_page *pg, size_t i, const char *uid,
                    int64_t ts, const char *with_jid)
{
    if (!pg || i >= pg->count) {
        return 0;
    }
    const xmp_archived_message *m = &pg->items[i];
    return strcmp(m->uid, uid) == 0 && m->ts == ts &&
           m->with_jid != NULL && strcmp(m->with_jid, with_jid) == 0;
}

static int page_is_zeroed(const xmp_archive_page *pg)
{
    return pg->items == NULL && pg->count == 0 && !pg->complete &&
           !pg->has_items && pg->first_uid[0] == '\0' &&
           pg->last_uid[0] == '\0';
}

static int test_page_rejects_too_many_filter_ids(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char uid[XMP_UID_BUF];
    xmp_test_uid(uid, 950);
    const char *ids[XMP_MAX_PAGE + 1];

    for (size_t i = 0; i < XMP_MAX_PAGE + 1; i++) {
        ids[i] = uid;
    }

    XMP_CHECK(xmp_test_open(b, "page-too-many-ids", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "alice@x", uid, 950, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_ids = ids;
    q.filter_id_count = XMP_MAX_PAGE + 1;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    q.filter_id_count = XMP_MAX_PAGE;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && strcmp(pg.items[0].uid, uid) == 0);
    xmp_archive_page_free(&pg);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_forward_pagination(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u[5][XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "page-forward", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    for (size_t i = 0; i < 5; i++) {
        XMP_CHECK(append_row(tx, "alice@x", u[i], (unsigned)(100 + i),
                             "bob@x", (int64_t)(100 * (i + 1)),
                             XMP_KIND_CHAT) == 0);
    }
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;

    memset(&q, 0, sizeof(q));
    q.limit = 2;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && !pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u[0]) == 0 &&
              strcmp(pg.last_uid, u[1]) == 0);
    XMP_CHECK(page_has(&pg, 0, u[0], 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, u[1], 200, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 2;
    q.rsm_after = u[1];
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && !pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u[2]) == 0 &&
              strcmp(pg.last_uid, u[3]) == 0);
    XMP_CHECK(page_has(&pg, 0, u[2], 300, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, u[3], 400, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 2;
    q.rsm_after = u[3];
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u[4]) == 0 &&
              strcmp(pg.last_uid, u[4]) == 0);
    XMP_CHECK(page_has(&pg, 0, u[4], 500, "bob@x"));
    xmp_archive_page_free(&pg);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_backward_and_last_page(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u[5][XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "page-backward", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    for (size_t i = 0; i < 5; i++) {
        XMP_CHECK(append_row(tx, "alice@x", u[i], (unsigned)(200 + i),
                             "bob@x", (int64_t)(100 * (i + 1)),
                             XMP_KIND_CHAT) == 0);
    }
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;

    memset(&q, 0, sizeof(q));
    q.limit = 2;
    q.rsm_before = u[4];
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && !pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u[2]) == 0 &&
              strcmp(pg.last_uid, u[3]) == 0);
    XMP_CHECK(page_has(&pg, 0, u[2], 300, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, u[3], 400, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 2;
    q.rsm_last_page = true;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && !pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u[3]) == 0 &&
              strcmp(pg.last_uid, u[4]) == 0);
    XMP_CHECK(page_has(&pg, 0, u[3], 400, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, u[4], 500, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 2;
    q.rsm_before = u[2];
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u[0]) == 0 &&
              strcmp(pg.last_uid, u[1]) == 0);
    XMP_CHECK(page_has(&pg, 0, u[0], 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, u[1], 200, "bob@x"));
    xmp_archive_page_free(&pg);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_empty_is_complete(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;

    XMP_CHECK(xmp_test_open(b, "page-empty", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);
    xmp_archive_query q;
    memset(&q, 0, sizeof(q));
    q.limit = 10;

    xmp_archive_page pg;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "nobody@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    XMP_CHECK(pg.items == NULL);
    XMP_CHECK(pg.first_uid[0] == '\0' && pg.last_uid[0] == '\0');
    xmp_archive_page_free(&pg);
    XMP_CHECK(page_is_zeroed(&pg));

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_filters_with_jid_and_time_range(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char a1[XMP_UID_BUF], a2[XMP_UID_BUF], a3[XMP_UID_BUF], a4[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "page-filters", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "alice@x", a1, 300, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", a2, 301, "carol@x", 200,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", a3, 302, "bob@x", 300,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", a4, 303, "bob@x", 400,
                         XMP_KIND_CHAT) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.with_jid = "bob@x";
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, a3, 300, "bob@x"));
    XMP_CHECK(page_has(&pg, 2, a4, 400, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.has_start = true;
    q.start = 200;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a2, 200, "carol@x"));
    XMP_CHECK(page_has(&pg, 1, a3, 300, "bob@x"));
    XMP_CHECK(page_has(&pg, 2, a4, 400, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.has_end = true;
    q.end = 300;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, a2, 200, "carol@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.has_start = true;
    q.start = 200;
    q.has_end = true;
    q.end = 400;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a2, 200, "carol@x"));
    XMP_CHECK(page_has(&pg, 1, a3, 300, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.with_jid = "bob@x";
    q.has_start = true;
    q.start = 300;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a3, 300, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, a4, 400, "bob@x"));
    xmp_archive_page_free(&pg);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_include_groupchat_and_resolution(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char c[XMP_UID_BUF], g[XMP_UID_BUF], h[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "page-groupchat", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "alice@x", c, 400, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", g, 401, "room@muc", 200,
                         XMP_KIND_GROUPCHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", h, 402, "bob@x", 300,
                         XMP_KIND_CHAT) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.include_groupchat = XMP_GC_EXCLUDE;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, c, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, h, 300, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.include_groupchat = XMP_GC_INCLUDE;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, c, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, g, 200, "room@muc"));
    XMP_CHECK(page_has(&pg, 2, h, 300, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.include_groupchat = XMP_GC_NONE;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, c, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, g, 200, "room@muc"));
    XMP_CHECK(page_has(&pg, 2, h, 300, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.include_groupchat = XMP_GC_EXCLUDE;
    q.rsm_after = g;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, h, 300, "bob@x"));
    XMP_CHECK(strcmp(pg.first_uid, h) == 0 &&
              strcmp(pg.last_uid, h) == 0);
    xmp_archive_page_free(&pg);

    const char *ids_g[1] = {g};
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.include_groupchat = XMP_GC_EXCLUDE;
    q.filter_ids = ids_g;
    q.filter_id_count = 1;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    XMP_CHECK(pg.first_uid[0] == '\0' && pg.last_uid[0] == '\0');
    xmp_archive_page_free(&pg);

    const char *ids_gc[2] = {g, c};
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.include_groupchat = XMP_GC_EXCLUDE;
    q.filter_ids = ids_gc;
    q.filter_id_count = 2;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, c, 100, "bob@x"));
    xmp_archive_page_free(&pg);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_unknown_ids_raise_not_found(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char a1[XMP_UID_BUF], a2[XMP_UID_BUF], unknown[XMP_UID_BUF];
    xmp_test_uid(unknown, 199);

    XMP_CHECK(xmp_test_open(b, "page-unknown", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "alice@x", a1, 500, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", a2, 501, "bob@x", 200,
                         XMP_KIND_CHAT) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_after = unknown;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_CURSOR);
    XMP_CHECK(strcmp(e.id, unknown) == 0);
    XMP_CHECK(pg.count == 0 && pg.items == NULL && !pg.has_items);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);
    XMP_CHECK(page_is_zeroed(&pg));

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_before = unknown;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_CURSOR);
    XMP_CHECK(strcmp(e.id, unknown) == 0);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_after_id = unknown;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_FILTER);
    XMP_CHECK(strcmp(e.id, unknown) == 0);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_before_id = unknown;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_FILTER);
    XMP_CHECK(strcmp(e.id, unknown) == 0);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    const char *ids[2] = {a1, unknown};
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_ids = ids;
    q.filter_id_count = 2;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_FILTER);
    XMP_CHECK(strcmp(e.id, unknown) == 0);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_filter_ids_and_bounds(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char a1[XMP_UID_BUF], a2[XMP_UID_BUF], a3[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "page-filter-ids", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "alice@x", a1, 600, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", a2, 601, "bob@x", 200,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", a3, 602, "bob@x", 300,
                         XMP_KIND_CHAT) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;
    const char *all_ids[3] = {a1, a2, a3};
    const char *sparse_ids[2] = {a1, a3};
    const char *two_ids[2] = {a1, a2};

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_ids = all_ids;
    q.filter_id_count = 3;
    q.filter_after_id = a1;
    q.filter_before_id = a3;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a2, 200, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_ids = sparse_ids;
    q.filter_id_count = 2;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, a3, 300, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 1;
    q.filter_ids = two_ids;
    q.filter_id_count = 2;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && !pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    XMP_CHECK(strcmp(pg.first_uid, a1) == 0 &&
              strcmp(pg.last_uid, a1) == 0);
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_ids = NULL;
    q.filter_id_count = 0;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, a2, 200, "bob@x"));
    XMP_CHECK(page_has(&pg, 2, a3, 300, "bob@x"));
    xmp_archive_page_free(&pg);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_invalid_arguments(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char a1[XMP_UID_BUF], a2[XMP_UID_BUF];
    xmp_test_uid(a1, 700);
    xmp_test_uid(a2, 701);

    XMP_CHECK(xmp_test_open(b, "page-invalid", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "alice@x", a1, 700, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;

    memset(&q, 0, sizeof(q));
    q.limit = 0;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_after = a1;
    q.rsm_before = a2;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_before = a2;
    q.rsm_last_page = true;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_after = "not-a-uid";
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_after_id = "not-a-uid";
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.include_groupchat = (xmp_groupchat_filter)99;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));

    const char *bad_ids[1] = {"not-a-uid"};
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_ids = bad_ids;
    q.filter_id_count = 1;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));

    const char *ok_ids[1] = {a1};
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_ids = ok_ids;
    q.filter_id_count = 1;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "", &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, NULL, &q, &pg, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", NULL, &pg, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(NULL, "alice@x", &q, &pg, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, NULL, &e) ==
              XMP_INVALID_ARGUMENT);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_clamps_limit_to_1000(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char first[XMP_UID_BUF], u999[XMP_UID_BUF], u1000[XMP_UID_BUF],
        u1001[XMP_UID_BUF], tmp[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "page-clamp", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    for (size_t i = 0; i < 1002; i++) {
        XMP_CHECK(append_row(tx, "big@x", tmp, (unsigned)(2000 + i),
                             "bob@x", (int64_t)(1000 + i),
                             XMP_KIND_CHAT) == 0);
        if (i == 0) {
            memcpy(first, tmp, sizeof(first));
        } else if (i == 999) {
            memcpy(u999, tmp, sizeof(u999));
        } else if (i == 1000) {
            memcpy(u1000, tmp, sizeof(u1000));
        } else if (i == 1001) {
            memcpy(u1001, tmp, sizeof(u1001));
        }
    }
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;

    memset(&q, 0, sizeof(q));
    q.limit = 5000;
    XMP_CHECK(xmp_page(tx, "big@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1000 && !pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, first) == 0 &&
              strcmp(pg.last_uid, u999) == 0);
    XMP_CHECK(strcmp(pg.items[0].uid, first) == 0 &&
              strcmp(pg.items[999].uid, u999) == 0);
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 5000;
    q.rsm_after = u999;
    XMP_CHECK(xmp_page(tx, "big@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u1000) == 0 &&
              strcmp(pg.last_uid, u1001) == 0);
    XMP_CHECK(strcmp(pg.items[0].uid, u1000) == 0 &&
              strcmp(pg.items[1].uid, u1001) == 0);
    xmp_archive_page_free(&pg);

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_preserves_binary_blob_and_null_body(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char uid[XMP_UID_BUF];
    xmp_test_uid(uid, 800);
    static const uint8_t bytes[5] = {'<', 'm', 0x00, 0xff, '>'};

    XMP_CHECK(xmp_test_open(b, "page-binary", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    xmp_new_message m;
    memset(&m, 0, sizeof(m));
    m.kind = XMP_KIND_CHAT;
    m.with_jid = "bob@x";
    m.ts = 123;
    m.stanza.data = bytes;
    m.stanza.len = sizeof(bytes);
    m.body = NULL;
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", uid, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored && r.ts == 123);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    xmp_archive_page pg;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, uid) == 0 &&
              strcmp(pg.last_uid, uid) == 0);
    XMP_CHECK(strcmp(pg.items[0].uid, uid) == 0);
    XMP_CHECK(pg.items[0].ts == 123);
    XMP_CHECK(pg.items[0].with_jid != NULL &&
              strcmp(pg.items[0].with_jid, "bob@x") == 0);
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.len == 5);
    XMP_CHECK(pg.items[0].stanza.data != NULL &&
              memcmp(pg.items[0].stanza.data, bytes, 5) == 0);
    xmp_archive_page_free(&pg);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);
    XMP_CHECK(page_is_zeroed(&pg));

    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_page_works_in_read_txn_and_write_txn(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char a1[XMP_UID_BUF], a2[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "page-txns", &db, &p) == XMP_OK);
    xmp_archive_query q;
    memset(&q, 0, sizeof(q));
    q.limit = 10;

    xmp_archive_page pg;
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "alice@x", a1, 900, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    xmp_archive_page_free(&pg);

    XMP_CHECK(append_row(tx, "alice@x", a2, 901, "bob@x", 200,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, a2, 200, "bob@x"));
    xmp_archive_page_free(&pg);

    q.with_jid = "nobody@x";
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete);
    xmp_archive_page_free(&pg);

    q.with_jid = NULL;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, a2, 200, "bob@x"));
    xmp_archive_page_free(&pg);

    q.rsm_last_page = true;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, a2, 200, "bob@x"));
    xmp_archive_page_free(&pg);
    q.rsm_last_page = false;
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, a1, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, a2, 200, "bob@x"));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int page_item_has_blob(const xmp_archived_message *m,
                              const char *blob)
{
    size_t n = strlen(blob);
    return m->stanza.data != NULL && m->stanza.len == n &&
           memcmp(m->stanza.data, blob, n) == 0;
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

static int test_redact_clears_content_keeps_row(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char ua[XMP_UID_BUF];
    xmp_test_uid(ua, 1000);

    XMP_CHECK(xmp_test_open(b, "redact-clears", &db, &p) == XMP_OK);
    xmp_new_message m =
        xmp_test_msg("bob@x", 100, "<message>secret</message>", "secret");
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_append(tx, "alice@x", ua, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored && r.ts == 100);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    bool redacted = false;
    XMP_CHECK(xmp_redact(tx, "alice@x", ua, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", ua, &ex, &e) == XMP_OK && ex);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, ua, 100, "bob@x"));
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_after = ua;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);

    const char *ids[1] = {ua};
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_ids = ids;
    q.filter_id_count = 1;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, ua) == 0);
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);

    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, ua) == 0 && bd.first_ts == 100 &&
              strcmp(bd.last_uid, ua) == 0 && bd.last_ts == 100);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_redact_unknown_returns_false(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u1[XMP_UID_BUF];
    xmp_test_uid(u1, 1001);

    XMP_CHECK(xmp_test_open(b, "redact-unknown", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    bool redacted = true;
    XMP_CHECK(xmp_redact(tx, "alice@x", u1, &redacted, &e) == XMP_OK);
    XMP_CHECK(!redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && !ex);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_groupchat_turn_room_row_and_mirrors_in_one_txn(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char ruid[XMP_UID_BUF], maid[XMP_UID_BUF], mbid[XMP_UID_BUF];
    char room_blob[256], ma_blob[384], mb_blob[384];
    xmp_test_uid(ruid, 1100);
    xmp_test_uid(maid, 1101);
    xmp_test_uid(mbid, 1102);
    snprintf(room_blob, sizeof(room_blob),
             "<message><stanza-id by=\"room@muc\" id=\"%s\"/>hi</message>",
             ruid);
    snprintf(ma_blob, sizeof(ma_blob),
             "<message><stanza-id by=\"room@muc\" id=\"%s\"/>"
             "<stanza-id by=\"alice@x\" id=\"%s\"/>hi</message>",
             ruid, maid);
    snprintf(mb_blob, sizeof(mb_blob),
             "<message><stanza-id by=\"room@muc\" id=\"%s\"/>"
             "<stanza-id by=\"bob@x\" id=\"%s\"/>hi</message>",
             ruid, mbid);

    XMP_CHECK(xmp_test_open(b, "groupchat-turn", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_exact(tx, "room@muc#1", ruid, 1100, "sender@x", 100,
                           XMP_KIND_GROUPCHAT, room_blob, "hi", NULL,
                           NULL) == 0);
    XMP_CHECK(append_exact(tx, "alice@x", maid, 1101, "room@muc", 100,
                           XMP_KIND_GROUPCHAT, ma_blob, "hi", "room@muc#1",
                           ruid) == 0);
    XMP_CHECK(append_exact(tx, "bob@x", mbid, 1102, "room@muc", 100,
                           XMP_KIND_GROUPCHAT, mb_blob, "hi", "room@muc#1",
                           ruid) == 0);
    xmp_test_commit(tx);

    XMP_CHECK(strcmp(ruid, maid) != 0 && strcmp(ruid, mbid) != 0 &&
              strcmp(maid, mbid) != 0);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "room@muc#1", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, ruid, 100, "sender@x"));
    XMP_CHECK(pg.items[0].body != NULL &&
              strcmp(pg.items[0].body, "hi") == 0);
    XMP_CHECK(page_item_has_blob(&pg.items[0], room_blob));
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, maid, 100, "room@muc"));
    XMP_CHECK(pg.items[0].body != NULL &&
              strcmp(pg.items[0].body, "hi") == 0);
    XMP_CHECK(page_item_has_blob(&pg.items[0], ma_blob));
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "bob@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, mbid, 100, "room@muc"));
    XMP_CHECK(pg.items[0].body != NULL &&
              strcmp(pg.items[0].body, "hi") == 0);
    XMP_CHECK(page_item_has_blob(&pg.items[0], mb_blob));
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "carol@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    bool redacted = false;
    XMP_CHECK(xmp_redact(tx, "room@muc#1", ruid, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "room@muc#1", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, ruid) == 0);
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, maid) == 0);
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "bob@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, mbid) == 0);
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "carol@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_redact_cascades_only_from_source(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char ruid[XMP_UID_BUF], m1[XMP_UID_BUF], m2[XMP_UID_BUF],
        xuid[XMP_UID_BUF], r2[XMP_UID_BUF], m3[XMP_UID_BUF];
    xmp_test_uid(ruid, 1200);
    xmp_test_uid(m1, 1201);
    xmp_test_uid(m2, 1202);
    xmp_test_uid(xuid, 1203);

    XMP_CHECK(xmp_test_open(b, "redact-cascade", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_exact(tx, "room@muc#1", ruid, 1200, "sender@x", 100,
                           XMP_KIND_GROUPCHAT, "<message>R</message>",
                           "roombody", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "alice@x", m1, 1201, "room@muc", 100,
                           XMP_KIND_GROUPCHAT, "mirror1", "m1", "room@muc#1",
                           ruid) == 0);
    XMP_CHECK(append_exact(tx, "bob@x", m2, 1202, "room@muc", 100,
                           XMP_KIND_GROUPCHAT, "mirror2", "m2", "room@muc#1",
                           ruid) == 0);
    XMP_CHECK(append_exact(tx, "bob@x", xuid, 1203, "carol@x", 200,
                           XMP_KIND_CHAT, "xblob", "x", NULL, NULL) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    bool redacted = false;
    XMP_CHECK(xmp_redact(tx, "room@muc#1", ruid, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "room@muc#1", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, ruid) == 0);
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, m1) == 0);
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "bob@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, m2) == 0);
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    XMP_CHECK(page_has(&pg, 1, xuid, 200, "carol@x"));
    XMP_CHECK(pg.items[1].body != NULL &&
              strcmp(pg.items[1].body, "x") == 0);
    XMP_CHECK(page_item_has_blob(&pg.items[1], "xblob"));
    xmp_archive_page_free(&pg);

    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "room@muc#1", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, ruid) == 0 && bd.first_ts == 100 &&
              strcmp(bd.last_uid, ruid) == 0 && bd.last_ts == 100);
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, m1) == 0 && bd.first_ts == 100 &&
              strcmp(bd.last_uid, m1) == 0 && bd.last_ts == 100);
    XMP_CHECK(xmp_bounds(tx, "bob@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, m2) == 0 && bd.first_ts == 100 &&
              strcmp(bd.last_uid, xuid) == 0 && bd.last_ts == 200);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    redacted = false;
    XMP_CHECK(xmp_redact(tx, "alice@x", m1, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "room@muc#1", ruid, &ex, &e) == XMP_OK && ex);
    XMP_CHECK(xmp_exists(tx, "bob@x", m2, &ex, &e) == XMP_OK && ex);
    XMP_CHECK(xmp_exists(tx, "bob@x", xuid, &ex, &e) == XMP_OK && ex);
    XMP_CHECK(xmp_exists(tx, "alice@x", m1, &ex, &e) == XMP_OK && ex);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "bob@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(pg.items[1].body != NULL &&
              strcmp(pg.items[1].body, "x") == 0);
    XMP_CHECK(page_item_has_blob(&pg.items[1], "xblob"));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    XMP_CHECK(append_exact(tx, "room@muc#1", r2, 1204, "sender@x", 300,
                           XMP_KIND_GROUPCHAT, "<message>R2</message>",
                           "roombody2", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "alice@x", m3, 1205, "room@muc", 300,
                           XMP_KIND_GROUPCHAT, "mirror3", "m3", "room@muc#1",
                           r2) == 0);
    redacted = false;
    XMP_CHECK(xmp_redact(tx, "alice@x", m3, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "room@muc#1", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 1, r2, 300, "sender@x"));
    XMP_CHECK(pg.items[1].body != NULL &&
              strcmp(pg.items[1].body, "roombody2") == 0);
    XMP_CHECK(page_item_has_blob(&pg.items[1], "<message>R2</message>"));
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(strcmp(pg.items[1].uid, m3) == 0);
    XMP_CHECK(pg.items[1].body == NULL);
    XMP_CHECK(pg.items[1].stanza.data == NULL && pg.items[1].stanza.len == 0);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_redact_after_source_trim_still_cascades(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char r1[XMP_UID_BUF], r2[XMP_UID_BUF], m[XMP_UID_BUF];
    xmp_test_uid(r1, 1300);
    xmp_test_uid(r2, 1301);
    xmp_test_uid(m, 1302);

    XMP_CHECK(xmp_test_open(b, "redact-after-trim", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_exact(tx, "room@muc#1", r1, 1300, "sender@x", 100,
                           XMP_KIND_GROUPCHAT, "<message>R1</message>",
                           "r1", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "room@muc#1", r2, 1301, "sender@x", 200,
                           XMP_KIND_GROUPCHAT, "<message>R2</message>",
                           "r2", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "alice@x", m, 1302, "room@muc", 100,
                           XMP_KIND_GROUPCHAT, "blob", "m", "room@muc#1",
                           r1) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    int64_t deleted = -1;
    XMP_CHECK(xmp_trim(tx, "room@muc#1", 150, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 1);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "room@muc#1", r1, &ex, &e) == XMP_OK && !ex);
    XMP_CHECK(xmp_exists(tx, "alice@x", m, &ex, &e) == XMP_OK && ex);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    bool redacted = true;
    XMP_CHECK(xmp_redact(tx, "room@muc#1", r1, &redacted, &e) == XMP_OK);
    XMP_CHECK(!redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "room@muc#1", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, r2, 200, "sender@x"));
    XMP_CHECK(pg.items[0].body != NULL &&
              strcmp(pg.items[0].body, "r2") == 0);
    XMP_CHECK(page_item_has_blob(&pg.items[0], "<message>R2</message>"));
    xmp_archive_page_free(&pg);

    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, m) == 0);
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);
    XMP_CHECK(xmp_exists(tx, "alice@x", m, &ex, &e) == XMP_OK && ex);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_trim_removes_oldest_prefix_and_invalidates_cursors(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char ua[XMP_UID_BUF], ub[XMP_UID_BUF], uc[XMP_UID_BUF], ud[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "trim-prefix", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "alice@x", ua, 1400, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", ub, 1401, "bob@x", 200,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", uc, 1402, "bob@x", 300,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "alice@x", ud, 1403, "bob@x", 400,
                         XMP_KIND_CHAT) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    int64_t deleted = -1;
    XMP_CHECK(xmp_trim(tx, "alice@x", 300, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 2);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, uc) == 0 && bd.first_ts == 300 &&
              strcmp(bd.last_uid, ud) == 0 && bd.last_ts == 400);

    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_after = ua;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_CURSOR &&
              strcmp(e.id, ua) == 0);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_before = ub;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_CURSOR &&
              strcmp(e.id, ub) == 0);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    const char *ids[1] = {ub};
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.filter_ids = ids;
    q.filter_id_count = 1;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_NOT_FOUND);
    XMP_CHECK(e.code == XMP_NOT_FOUND && e.kind == XMP_NF_FILTER &&
              strcmp(e.id, ub) == 0);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete);
    XMP_CHECK(page_has(&pg, 0, uc, 300, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, ud, 400, "bob@x"));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    deleted = -1;
    XMP_CHECK(xmp_trim(tx, "alice@x", 500, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 2);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    has = true;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    deleted = -1;
    XMP_CHECK(xmp_trim(tx, "alice@x", 500, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 0);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_trim_boundary_uses_stored_ts(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char ua[XMP_UID_BUF], ub[XMP_UID_BUF], uc[XMP_UID_BUF];
    char ux[XMP_UID_BUF], uy[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "trim-boundary", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "eq@x", ua, 1500, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "eq@x", ub, 1501, "bob@x", 150,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "eq@x", uc, 1502, "bob@x", 150,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "all@x", ux, 1503, "bob@x", 50,
                         XMP_KIND_CHAT) == 0);
    XMP_CHECK(append_row(tx, "all@x", uy, 1504, "bob@x", 50,
                         XMP_KIND_CHAT) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    int64_t deleted = -1;
    XMP_CHECK(xmp_trim(tx, "eq@x", 150, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 1);
    deleted = -1;
    XMP_CHECK(xmp_trim(tx, "all@x", 51, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 2);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "eq@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, ub) == 0 && bd.first_ts == 150 &&
              strcmp(bd.last_uid, uc) == 0 && bd.last_ts == 150);
    has = true;
    XMP_CHECK(xmp_bounds(tx, "all@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_purge_archive_deletes_only_archive(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char r1[XMP_UID_BUF], r2[XMP_UID_BUF], m[XMP_UID_BUF];
    xmp_test_uid(r1, 1600);
    xmp_test_uid(r2, 1601);
    xmp_test_uid(m, 1602);

    XMP_CHECK(xmp_test_open(b, "purge-archive", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_exact(tx, "room@muc#1", r1, 1600, "sender@x", 100,
                           XMP_KIND_GROUPCHAT, "<message>R1</message>",
                           "r1", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "room@muc#1", r2, 1601, "sender@x", 200,
                           XMP_KIND_GROUPCHAT, "<message>R2</message>",
                           "r2", NULL, NULL) == 0);
    XMP_CHECK(append_exact(tx, "alice@x", m, 1602, "room@muc", 100,
                           XMP_KIND_GROUPCHAT, "mblob", "mbody", "room@muc#1",
                           r1) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    int64_t deleted = -1;
    XMP_CHECK(xmp_purge_archive(tx, "room@muc#1", &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 2);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_bounds bd;
    bool has = true;
    XMP_CHECK(xmp_bounds(tx, "room@muc#1", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "room@muc#1", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);

    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "room@muc#1", r1, &ex, &e) == XMP_OK && !ex);
    XMP_CHECK(xmp_exists(tx, "alice@x", m, &ex, &e) == XMP_OK && ex);
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, m, 100, "room@muc"));
    XMP_CHECK(pg.items[0].body != NULL &&
              strcmp(pg.items[0].body, "mbody") == 0);
    XMP_CHECK(page_item_has_blob(&pg.items[0], "mblob"));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    bool redacted = true;
    XMP_CHECK(xmp_redact(tx, "room@muc#1", r1, &redacted, &e) == XMP_OK);
    XMP_CHECK(!redacted);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, m, 100, "room@muc"));
    XMP_CHECK(pg.items[0].body == NULL);
    XMP_CHECK(pg.items[0].stanza.data == NULL && pg.items[0].stanza.len == 0);
    xmp_archive_page_free(&pg);
    has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, m) == 0 && bd.first_ts == 100 &&
              strcmp(bd.last_uid, m) == 0 && bd.last_ts == 100);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_redact_trim_purge_reject_invalid_arguments(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char ua[XMP_UID_BUF];
    xmp_test_uid(ua, 1700);

    XMP_CHECK(xmp_test_open(b, "mutate-invalid", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_row(tx, "alice@x", ua, 1700, "bob@x", 100,
                         XMP_KIND_CHAT) == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool redacted = true;
    XMP_CHECK(xmp_redact(tx, "alice@x", ua, &redacted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT && !redacted);
    int64_t deleted = 99;
    XMP_CHECK(xmp_trim(tx, "alice@x", 100, &deleted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT && deleted == 0);
    deleted = 99;
    XMP_CHECK(xmp_purge_archive(tx, "alice@x", &deleted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT && deleted == 0);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    redacted = true;
    XMP_CHECK(xmp_redact(tx, "", ua, &redacted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!redacted);
    redacted = true;
    XMP_CHECK(xmp_redact(tx, NULL, ua, &redacted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!redacted);
    redacted = true;
    XMP_CHECK(xmp_redact(tx, "alice@x", "not-a-uid", &redacted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!redacted);
    redacted = true;
    XMP_CHECK(xmp_redact(tx, "alice@x", NULL, &redacted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!redacted);
    XMP_CHECK(xmp_redact(tx, "alice@x", ua, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    redacted = true;
    XMP_CHECK(xmp_redact(NULL, "alice@x", ua, &redacted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(!redacted);

    deleted = 99;
    XMP_CHECK(xmp_trim(tx, "", 100, &deleted, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(deleted == 0);
    deleted = 99;
    XMP_CHECK(xmp_trim(tx, NULL, 100, &deleted, &e) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(deleted == 0);
    XMP_CHECK(xmp_trim(tx, "alice@x", 100, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    deleted = 99;
    XMP_CHECK(xmp_trim(NULL, "alice@x", 100, &deleted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(deleted == 0);

    deleted = 99;
    XMP_CHECK(xmp_purge_archive(tx, "", &deleted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(deleted == 0);
    deleted = 99;
    XMP_CHECK(xmp_purge_archive(tx, NULL, &deleted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(deleted == 0);
    XMP_CHECK(xmp_purge_archive(tx, "alice@x", NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    deleted = 99;
    XMP_CHECK(xmp_purge_archive(NULL, "alice@x", &deleted, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(deleted == 0);

    char unknown[XMP_UID_BUF];
    xmp_test_uid(unknown, 1701);
    redacted = true;
    deleted = 99;
    XMP_CHECK(xmp_redact(tx, "nobody@x", unknown, &redacted, &e) == XMP_OK);
    XMP_CHECK(!redacted);
    XMP_CHECK(xmp_trim(tx, "nobody@x", 100, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 0);
    deleted = 99;
    XMP_CHECK(xmp_purge_archive(tx, "nobody@x", &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 0);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int append_flagged(xmp_txn *tx, const char *archive,
                          char uid_out[XMP_UID_BUF], unsigned uid_n,
                          const char *with_jid, int64_t ts, bool offline,
                          const char *stanza, const char *body)
{
    xmp_test_uid(uid_out, uid_n);
    xmp_new_message m = xmp_test_msg(with_jid, ts, stanza, body);
    m.offline = offline;
    xmp_append_result r;
    xmp_error e;
    if (xmp_append(tx, archive, uid_out, &m, &r, &e) != XMP_OK || !r.stored) {
        return 1;
    }
    return 0;
}

static int append_flags(xmp_txn *tx, const char *archive,
                        char uid_out[XMP_UID_BUF], unsigned uid_n,
                        const char *with_jid, int64_t ts, bool offline,
                        bool hidden, const char *stanza, const char *body)
{
    xmp_test_uid(uid_out, uid_n);
    xmp_new_message m = xmp_test_msg(with_jid, ts, stanza, body);
    m.offline = offline;
    m.hidden = hidden;
    xmp_append_result r;
    xmp_error e;
    if (xmp_append(tx, archive, uid_out, &m, &r, &e) != XMP_OK || !r.stored) {
        return 1;
    }
    return 0;
}

static int item_has(const xmp_archived_message *m, const char *uid,
                    int64_t ts, const char *with_jid, const char *body,
                    const char *stanza)
{
    return strcmp(m->uid, uid) == 0 && m->ts == ts &&
           m->with_jid != NULL && strcmp(m->with_jid, with_jid) == 0 &&
           ((body == NULL && m->body == NULL) ||
            (body != NULL && m->body != NULL && strcmp(m->body, body) == 0)) &&
           page_item_has_blob(m, stanza);
}

static int test_offline_take_order_limits_and_complete(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u1[XMP_UID_BUF], u2[XMP_UID_BUF], u3[XMP_UID_BUF], u4[XMP_UID_BUF];
    static const char *const s1 = "<message id='u1'/>";
    static const char *const s2 = "<message id='u2'/>";
    static const char *const s3 = "<message id='u3'/>";
    static const char *const s4 = "<message id='u4'/>";

    XMP_CHECK(xmp_test_open(b, "offline-take-order", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_flagged(tx, "alice@x", u1, 2000, "bob@x", 1000, false,
                             s1, "u1") == 0);
    XMP_CHECK(append_flagged(tx, "alice@x", u2, 2001, "bob@x", 2000, true,
                             s2, "u2") == 0);
    XMP_CHECK(append_flagged(tx, "alice@x", u3, 2002, "bob@x", 3000, true,
                             s3, "u3") == 0);
    XMP_CHECK(append_flagged(tx, "bob@x", u4, 2003, "alice@x", 4000, true,
                             s4, "u4") == 0);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    xmp_archive_page pg;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u2) == 0 &&
              strcmp(pg.last_uid, u3) == 0);
    XMP_CHECK(item_has(&pg.items[0], u2, 2000, "bob@x", "u2", s2));
    XMP_CHECK(item_has(&pg.items[1], u3, 3000, "bob@x", "u3", s3));
    xmp_archive_page_free(&pg);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && !pg.has_items && pg.complete);
    XMP_CHECK(pg.items == NULL);
    XMP_CHECK(pg.first_uid[0] == '\0' && pg.last_uid[0] == '\0');
    xmp_archive_page_free(&pg);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "bob@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u4) == 0 &&
              strcmp(pg.last_uid, u4) == 0);
    XMP_CHECK(item_has(&pg.items[0], u4, 4000, "alice@x", "u4", s4));
    xmp_archive_page_free(&pg);

    xmp_archive_query q;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, u1, 1000, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, u2, 2000, "bob@x"));
    XMP_CHECK(page_has(&pg, 2, u3, 3000, "bob@x"));
    XMP_CHECK(item_has(&pg.items[0], u1, 1000, "bob@x", "u1", s1));
    XMP_CHECK(item_has(&pg.items[1], u2, 2000, "bob@x", "u2", s2));
    XMP_CHECK(item_has(&pg.items[2], u3, 3000, "bob@x", "u3", s3));
    xmp_archive_page_free(&pg);

    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, u1) == 0 && bd.first_ts == 1000 &&
              strcmp(bd.last_uid, u3) == 0 && bd.last_ts == 3000);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_offline_take_max_items_stops(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u[3][XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "offline-take-max-items", &db, &p) ==
              XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    for (size_t i = 0; i < 3; i++) {
        char body[16];
        snprintf(body, sizeof(body), "m%zu", i);
        XMP_CHECK(append_flagged(tx, "alice@x", u[i],
                                 (unsigned)(2100 + i), "bob@x",
                                 (int64_t)(100 * (i + 1)), true,
                                 "<message id='mi'/>", body) == 0);
    }
    xmp_test_commit(tx);

    xmp_archive_page pg;
    tx = xmp_test_write(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 2, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && !pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u[0]) == 0 &&
              strcmp(pg.last_uid, u[1]) == 0);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 2, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u[2]) == 0 &&
              strcmp(pg.last_uid, u[2]) == 0);
    XMP_CHECK(strcmp(pg.items[0].uid, u[2]) == 0);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 2, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    /* max_items above the page maximum clamps instead of failing. */
    char uc[XMP_UID_BUF];
    tx = xmp_test_write(p);
    XMP_CHECK(append_flagged(tx, "clamp@x", uc, 2201, "bob@x", 500, true,
                             "<m>c</m>", "c") == 0);
    xmp_test_commit(tx);
    tx = xmp_test_write(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "clamp@x", (size_t)-1, 1024, &pg, &e) ==
              XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.items[0].uid, uc) == 0);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_offline_take_max_bytes_and_oversize(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u[3][XMP_UID_BUF];
    static const char *const stanzas[3] = {
        "<m>one</m>", "<m>two</m>", "<m>six</m>"};
    XMP_CHECK(strlen(stanzas[0]) == 10 && strlen(stanzas[1]) == 10 &&
              strlen(stanzas[2]) == 10);

    XMP_CHECK(xmp_test_open(b, "offline-take-max-bytes", &db, &p) ==
              XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    for (size_t i = 0; i < 3; i++) {
        char body[16];
        snprintf(body, sizeof(body), "b%zu", i);
        XMP_CHECK(append_flagged(tx, "alice@x", u[i],
                                 (unsigned)(2200 + i), "bob@x",
                                 (int64_t)(100 * (i + 1)), true,
                                 stanzas[i], body) == 0);
    }
    xmp_test_commit(tx);

    xmp_archive_page pg;
    tx = xmp_test_write(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 15, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && !pg.complete && pg.has_items);
    XMP_CHECK(item_has(&pg.items[0], u[0], 100, "bob@x", "b0",
                       stanzas[0]));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && !pg.complete && pg.has_items);
    XMP_CHECK(item_has(&pg.items[0], u[1], 200, "bob@x", "b1",
                       stanzas[1]));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(item_has(&pg.items[0], u[2], 300, "bob@x", "b2",
                       stanzas[2]));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_offline_take_skips_redacted(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u1[XMP_UID_BUF], u2[XMP_UID_BUF], u3[XMP_UID_BUF], u4[XMP_UID_BUF];
    static const char *const s3 = "<message id='u3'/>";
    static const char *const s4 = "<message id='u4'/>";

    XMP_CHECK(xmp_test_open(b, "offline-take-redacted", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_flagged(tx, "alice@x", u1, 2300, "bob@x", 100, true,
                             "<message id='u1'/>", "u1") == 0);
    XMP_CHECK(append_flagged(tx, "alice@x", u2, 2301, "bob@x", 200, true,
                             "<message id='u2'/>", "u2") == 0);
    XMP_CHECK(append_flagged(tx, "alice@x", u3, 2302, "bob@x", 300, true,
                             s3, "u3") == 0);
    XMP_CHECK(append_flagged(tx, "carol@x", u4, 2303, "bob@x", 100, true,
                             s4, "u4") == 0);
    bool redacted = false;
    XMP_CHECK(xmp_redact(tx, "alice@x", u1, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    redacted = false;
    XMP_CHECK(xmp_redact(tx, "alice@x", u2, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    redacted = false;
    XMP_CHECK(xmp_redact(tx, "carol@x", u4, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    xmp_archive_page pg;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 1, 1, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u3) == 0 &&
              strcmp(pg.last_uid, u3) == 0);
    XMP_CHECK(item_has(&pg.items[0], u3, 300, "bob@x", "u3", s3));
    xmp_archive_page_free(&pg);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 1, 1, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "carol@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    XMP_CHECK(pg.items == NULL);
    xmp_archive_page_free(&pg);

    xmp_archive_query q;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 3 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, u1, 100, "bob@x"));
    XMP_CHECK(page_has(&pg, 1, u2, 200, "bob@x"));
    XMP_CHECK(page_has(&pg, 2, u3, 300, "bob@x"));
    XMP_CHECK(pg.items[0].stanza.data == NULL &&
              pg.items[0].stanza.len == 0 && pg.items[0].body == NULL);
    XMP_CHECK(pg.items[1].stanza.data == NULL &&
              pg.items[1].stanza.len == 0 && pg.items[1].body == NULL);
    xmp_archive_page_free(&pg);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, u1) == 0 &&
              strcmp(bd.last_uid, u3) == 0);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_offline_take_duplicate_append_keeps_flag(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u5[XMP_UID_BUF];
    xmp_test_uid(u5, 2400);

    XMP_CHECK(xmp_test_open(b, "offline-take-duplicate", &db, &p) ==
              XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    xmp_new_message orig =
        xmp_test_msg("bob@x", 100, "<message id='orig'/>", "orig");
    orig.offline = true;
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", u5, &orig, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 100);
    xmp_new_message dup =
        xmp_test_msg("bob@x", 200, "<message id='dup'/>", "dup");
    dup.offline = false;
    r.stored = true;
    r.ts = 0;
    XMP_CHECK(xmp_append(tx, "alice@x", u5, &dup, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == false && r.ts == 100);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    xmp_archive_page pg;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u5) == 0 &&
              strcmp(pg.last_uid, u5) == 0);
    XMP_CHECK(item_has(&pg.items[0], u5, 100, "bob@x", "orig",
                       "<message id='orig'/>"));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_offline_take_invalid_arguments(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char up[XMP_UID_BUF], uo[XMP_UID_BUF];

    XMP_CHECK(xmp_test_open(b, "offline-take-invalid", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_flagged(tx, "alice@x", up, 2600, "bob@x", 100, true,
                             "<message id='p'/>", "p") == 0);
    XMP_CHECK(append_flagged(tx, "has-online@x", uo, 2601, "bob@x", 100,
                             false, "<message id='o'/>", "o") == 0);
    xmp_test_commit(tx);

    xmp_archive_page pg;
    tx = xmp_test_read(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_archive_page_free(&pg);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(NULL, "alice@x", 10, 1024, &pg, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    static const struct {
        const char *archive;
        size_t max_items;
        size_t max_bytes;
    } bad[] = {
        {NULL, 10, 1024},
        {"", 10, 1024},
        {"alice@x", 0, 1024},
        {"alice@x", 10, 0},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        memset(&pg, 0xAB, sizeof(pg));
        XMP_CHECK(xmp_offline_take(tx, bad[i].archive, bad[i].max_items,
                                   bad[i].max_bytes, &pg, &e) ==
                  XMP_INVALID_ARGUMENT);
        XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
        XMP_CHECK(page_is_zeroed(&pg));
    }

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(NULL, "alice@x", 0, 0, &pg, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(page_is_zeroed(&pg));

    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, NULL, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "nobody@x", 10, 1024, &pg, &e) ==
              XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    XMP_CHECK(pg.items == NULL);
    XMP_CHECK(pg.first_uid[0] == '\0' && pg.last_uid[0] == '\0');
    xmp_archive_page_free(&pg);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "has-online@x", 10, 1024, &pg, &e) ==
              XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    XMP_CHECK(pg.items == NULL);
    xmp_archive_page_free(&pg);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, up) == 0);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_hidden_requires_offline(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_append_result r;
    char u1[XMP_UID_BUF];
    xmp_test_uid(u1, 2700);

    XMP_CHECK(xmp_test_open(b, "hidden-requires-offline", &db, &p) == XMP_OK);
    xmp_new_message m =
        xmp_test_msg("bob@x", 100, "<message id='h'/>", "h");
    m.offline = false;
    m.hidden = true;
    xmp_txn *tx = xmp_test_write(p);
    r.stored = true;
    r.ts = 99;
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) ==
              XMP_INVALID_ARGUMENT);
    XMP_CHECK(e.code == XMP_INVALID_ARGUMENT);
    XMP_CHECK(r.stored == false && r.ts == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && !ex);
    xmp_archive_bounds bd;
    memset(&bd, 0xAB, sizeof(bd));
    bool has = true;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_hidden_rows_invisible_to_mam(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char vis[XMP_UID_BUF], hid[XMP_UID_BUF], only[XMP_UID_BUF];
    static const char *const s_vis = "<message id='vis'/>";
    static const char *const s_hid = "<message id='hid'/>";
    static const char *const s_only = "<message id='only'/>";

    XMP_CHECK(xmp_test_open(b, "hidden-invisible", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_flagged(tx, "alice@x", vis, 2800, "bob@x", 100, false,
                             s_vis, "vis") == 0);
    XMP_CHECK(append_flags(tx, "alice@x", hid, 2801, "bob@x", 200, true,
                           true, s_hid, "hid") == 0);
    XMP_CHECK(append_flags(tx, "only@x", only, 2802, "bob@x", 300, true,
                           true, s_only, "only") == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, vis) == 0 &&
              strcmp(pg.last_uid, vis) == 0);
    XMP_CHECK(page_has(&pg, 0, vis, 100, "bob@x"));
    XMP_CHECK(item_has(&pg.items[0], vis, 100, "bob@x", "vis", s_vis));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.rsm_last_page = true;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, vis, 100, "bob@x"));
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.with_jid = "bob@x";
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, vis, 100, "bob@x"));
    xmp_archive_page_free(&pg);

    xmp_archive_bounds bd;
    memset(&bd, 0xAB, sizeof(bd));
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, vis) == 0 && bd.first_ts == 100 &&
              strcmp(bd.last_uid, vis) == 0 && bd.last_ts == 100);

    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", hid, &ex, &e) == XMP_OK && ex);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "only@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    XMP_CHECK(pg.first_uid[0] == '\0' && pg.last_uid[0] == '\0');
    xmp_archive_page_free(&pg);

    memset(&q, 0, sizeof(q));
    q.limit = 10;
    q.with_jid = "bob@x";
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "only@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);

    memset(&bd, 0xAB, sizeof(bd));
    has = true;
    XMP_CHECK(xmp_bounds(tx, "only@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_hidden_offline_take_delivers_and_deletes(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u1[XMP_UID_BUF], u2[XMP_UID_BUF], uh[XMP_UID_BUF];
    static const char *const s1 = "<message id='v1'/>";
    static const char *const s2 = "<message id='h1'/>";
    static const char *const sh = "<message id='only'/>";

    XMP_CHECK(xmp_test_open(b, "hidden-offline-take", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_flagged(tx, "alice@x", u1, 2900, "bob@x", 100, true,
                             s1, "v1") == 0);
    XMP_CHECK(append_flags(tx, "alice@x", u2, 2901, "bob@x", 200, true, true,
                           s2, "h1") == 0);
    XMP_CHECK(append_flags(tx, "only@x", uh, 2902, "bob@x", 300, true, true,
                           sh, "only") == 0);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    xmp_archive_page pg;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 2 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u1) == 0 &&
              strcmp(pg.last_uid, u2) == 0);
    XMP_CHECK(item_has(&pg.items[0], u1, 100, "bob@x", "v1", s1));
    XMP_CHECK(item_has(&pg.items[1], u2, 200, "bob@x", "h1", s2));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && ex);
    ex = true;
    XMP_CHECK(xmp_exists(tx, "alice@x", u2, &ex, &e) == XMP_OK && !ex);
    XMP_CHECK(xmp_exists(tx, "only@x", uh, &ex, &e) == XMP_OK && ex);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, u1) == 0 && bd.first_ts == 100 &&
              strcmp(bd.last_uid, u1) == 0 && bd.last_ts == 100);
    xmp_archive_query q;
    xmp_archive_page pg2;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg2, 0xAB, sizeof(pg2));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg2, &e) == XMP_OK);
    XMP_CHECK(pg2.count == 1 && pg2.complete && pg2.has_items);
    XMP_CHECK(page_has(&pg2, 0, u1, 100, "bob@x"));
    xmp_archive_page_free(&pg2);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "only@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, uh) == 0 &&
              strcmp(pg.last_uid, uh) == 0);
    XMP_CHECK(item_has(&pg.items[0], uh, 300, "bob@x", "only", sh));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    ex = true;
    XMP_CHECK(xmp_exists(tx, "only@x", uh, &ex, &e) == XMP_OK && !ex);
    has = true;
    XMP_CHECK(xmp_bounds(tx, "only@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg2, 0xAB, sizeof(pg2));
    XMP_CHECK(xmp_page(tx, "only@x", &q, &pg2, &e) == XMP_OK);
    XMP_CHECK(pg2.count == 0 && pg2.complete && !pg2.has_items);
    xmp_archive_page_free(&pg2);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_hidden_redacted_skip_deletes(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u1[XMP_UID_BUF], u2[XMP_UID_BUF];
    static const char *const s2 = "<message id='keep'/>";

    XMP_CHECK(xmp_test_open(b, "hidden-redacted-skip", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_flags(tx, "alice@x", u1, 3000, "bob@x", 100, true, true,
                           "<message id='secret'/>", "secret") == 0);
    XMP_CHECK(append_flagged(tx, "alice@x", u2, 3001, "bob@x", 200, true,
                             s2, "keep") == 0);
    bool redacted = false;
    XMP_CHECK(xmp_redact(tx, "alice@x", u1, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    xmp_archive_page pg;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u2) == 0 &&
              strcmp(pg.last_uid, u2) == 0);
    XMP_CHECK(item_has(&pg.items[0], u2, 200, "bob@x", "keep", s2));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool ex = true;
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && !ex);
    ex = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", u2, &ex, &e) == XMP_OK && ex);
    xmp_archive_query q;
    xmp_archive_page pg2;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg2, 0xAB, sizeof(pg2));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg2, &e) == XMP_OK);
    XMP_CHECK(pg2.count == 1 && pg2.complete && pg2.has_items);
    XMP_CHECK(page_has(&pg2, 0, u2, 200, "bob@x"));
    xmp_archive_page_free(&pg2);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_hidden_duplicate_uid_keeps_existing_flags(
    const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char u_vis[XMP_UID_BUF], u_hid[XMP_UID_BUF];
    static const char *const s_orig = "<message id='orig'/>";
    static const char *const s_hid = "<message id='hidden-orig'/>";
    xmp_test_uid(u_vis, 3100);
    xmp_test_uid(u_hid, 3101);

    XMP_CHECK(xmp_test_open(b, "hidden-duplicate-uid", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    xmp_new_message orig =
        xmp_test_msg("bob@x", 100, s_orig, "orig");
    orig.offline = true;
    orig.hidden = false;
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", u_vis, &orig, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 100);
    xmp_new_message dup =
        xmp_test_msg("bob@x", 200, "<message id='dup'/>", "dup");
    dup.offline = true;
    dup.hidden = true;
    r.stored = true;
    r.ts = 0;
    XMP_CHECK(xmp_append(tx, "alice@x", u_vis, &dup, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == false && r.ts == 100);

    xmp_new_message hid =
        xmp_test_msg("bob@x", 300, s_hid, "hid");
    hid.offline = true;
    hid.hidden = true;
    XMP_CHECK(xmp_append(tx, "rev@x", u_hid, &hid, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 300);
    xmp_new_message vis_dup =
        xmp_test_msg("bob@x", 400, "<message id='vis-dup'/>", "vis-dup");
    vis_dup.offline = true;
    vis_dup.hidden = false;
    r.stored = true;
    r.ts = 0;
    XMP_CHECK(xmp_append(tx, "rev@x", u_hid, &vis_dup, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == false && r.ts == 300);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    xmp_archive_page pg;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u_vis) == 0 &&
              strcmp(pg.last_uid, u_vis) == 0);
    XMP_CHECK(item_has(&pg.items[0], u_vis, 100, "bob@x", "orig", s_orig));
    xmp_archive_page_free(&pg);

    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "rev@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(strcmp(pg.first_uid, u_hid) == 0 &&
              strcmp(pg.last_uid, u_hid) == 0);
    XMP_CHECK(item_has(&pg.items[0], u_hid, 300, "bob@x", "hid", s_hid));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", u_vis, &ex, &e) == XMP_OK && ex);
    ex = true;
    XMP_CHECK(xmp_exists(tx, "rev@x", u_hid, &ex, &e) == XMP_OK && !ex);
    xmp_archive_bounds bd;
    bool has = false;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, u_vis) == 0 &&
              bd.first_ts == 100 && strcmp(bd.last_uid, u_vis) == 0 &&
              bd.last_ts == 100);
    xmp_archive_query q;
    xmp_archive_page pg2;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg2, 0xAB, sizeof(pg2));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &pg2, &e) == XMP_OK);
    XMP_CHECK(pg2.count == 1 && pg2.complete && pg2.has_items);
    XMP_CHECK(page_has(&pg2, 0, u_vis, 100, "bob@x"));
    xmp_archive_page_free(&pg2);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_offline_take(tx, "alice@x", 10, 1024, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_hidden_ordinary_admin_ops(const xmp_test_backend *b)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    char h1[XMP_UID_BUF], h2[XMP_UID_BUF], v[XMP_UID_BUF];
    static const char *const sv = "<message id='v'/>";

    XMP_CHECK(xmp_test_open(b, "hidden-admin-ops", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(append_flags(tx, "adm@x", h1, 3200, "bob@x", 100, true, true,
                           "<message id='h1'/>", "h1") == 0);
    XMP_CHECK(append_flagged(tx, "adm@x", v, 3201, "bob@x", 200, false,
                             sv, "v") == 0);
    XMP_CHECK(append_flags(tx, "adm@x", h2, 3202, "bob@x", 400, true, true,
                           "<message id='h2'/>", "h2") == 0);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "adm@x", h1, &ex, &e) == XMP_OK && ex);
    XMP_CHECK(xmp_exists(tx, "adm@x", h2, &ex, &e) == XMP_OK && ex);
    xmp_archive_query q;
    xmp_archive_page pg;
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    XMP_CHECK(xmp_page(tx, "adm@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 1 && pg.complete && pg.has_items);
    XMP_CHECK(page_has(&pg, 0, v, 200, "bob@x"));
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    bool redacted = false;
    XMP_CHECK(xmp_redact(tx, "adm@x", h1, &redacted, &e) == XMP_OK);
    XMP_CHECK(redacted);
    int64_t deleted = -1;
    XMP_CHECK(xmp_trim(tx, "adm@x", 350, &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 2);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    ex = true;
    XMP_CHECK(xmp_exists(tx, "adm@x", h1, &ex, &e) == XMP_OK && !ex);
    XMP_CHECK(xmp_exists(tx, "adm@x", v, &ex, &e) == XMP_OK && !ex);
    ex = false;
    XMP_CHECK(xmp_exists(tx, "adm@x", h2, &ex, &e) == XMP_OK && ex);
    xmp_archive_bounds bd;
    bool has = true;
    XMP_CHECK(xmp_bounds(tx, "adm@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
    memset(&q, 0, sizeof(q));
    q.limit = 10;
    memset(&pg, 0xAB, sizeof(pg));
    XMP_CHECK(xmp_page(tx, "adm@x", &q, &pg, &e) == XMP_OK);
    XMP_CHECK(pg.count == 0 && pg.complete && !pg.has_items);
    xmp_archive_page_free(&pg);
    xmp_test_commit(tx);

    tx = xmp_test_write(p);
    deleted = -1;
    XMP_CHECK(xmp_purge_archive(tx, "adm@x", &deleted, &e) == XMP_OK);
    XMP_CHECK(deleted == 1);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    ex = true;
    XMP_CHECK(xmp_exists(tx, "adm@x", h2, &ex, &e) == XMP_OK && !ex);
    has = true;
    XMP_CHECK(xmp_bounds(tx, "adm@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(!has && bd.first_uid[0] == '\0' && bd.last_uid[0] == '\0' &&
              bd.first_ts == 0 && bd.last_ts == 0);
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
    failures += test_page_forward_pagination(b) != 0;
    failures += test_page_backward_and_last_page(b) != 0;
    failures += test_page_empty_is_complete(b) != 0;
    failures += test_page_filters_with_jid_and_time_range(b) != 0;
    failures += test_page_include_groupchat_and_resolution(b) != 0;
    failures += test_page_unknown_ids_raise_not_found(b) != 0;
    failures += test_page_filter_ids_and_bounds(b) != 0;
    failures += test_page_rejects_too_many_filter_ids(b) != 0;
    failures += test_page_invalid_arguments(b) != 0;
    failures += test_page_clamps_limit_to_1000(b) != 0;
    failures += test_page_preserves_binary_blob_and_null_body(b) != 0;
    failures += test_page_works_in_read_txn_and_write_txn(b) != 0;
    failures += test_redact_clears_content_keeps_row(b) != 0;
    failures += test_redact_unknown_returns_false(b) != 0;
    failures += test_groupchat_turn_room_row_and_mirrors_in_one_txn(b) != 0;
    failures += test_redact_cascades_only_from_source(b) != 0;
    failures += test_redact_after_source_trim_still_cascades(b) != 0;
    failures += test_trim_removes_oldest_prefix_and_invalidates_cursors(b) != 0;
    failures += test_trim_boundary_uses_stored_ts(b) != 0;
    failures += test_purge_archive_deletes_only_archive(b) != 0;
    failures += test_redact_trim_purge_reject_invalid_arguments(b) != 0;
    failures += test_offline_take_order_limits_and_complete(b) != 0;
    failures += test_offline_take_max_items_stops(b) != 0;
    failures += test_offline_take_max_bytes_and_oversize(b) != 0;
    failures += test_offline_take_skips_redacted(b) != 0;
    failures += test_offline_take_duplicate_append_keeps_flag(b) != 0;
    failures += test_offline_take_invalid_arguments(b) != 0;
    failures += test_hidden_requires_offline(b) != 0;
    failures += test_hidden_rows_invisible_to_mam(b) != 0;
    failures += test_hidden_offline_take_delivers_and_deletes(b) != 0;
    failures += test_hidden_redacted_skip_deletes(b) != 0;
    failures += test_hidden_duplicate_uid_keeps_existing_flags(b) != 0;
    failures += test_hidden_ordinary_admin_ops(b) != 0;
    if (failures != 0) {
        fprintf(stderr, "%s: %d archive contract test(s) failed\n",
                b->name ? b->name : "backend", failures);
    }
    return failures;
}
