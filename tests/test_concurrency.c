#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sqlite/xmp_sqlite_internal.h"
#include "test_support.h"
#include "xmp_internal.h"
#include "xmpp_platform.h"

enum {
    READER_COUNT = 4,
    WRITER_COMMITS = 60,
    MAX_READER_ROUNDS = 100000,
    CONTENTION_THREADS = 2,
    CONTENTION_COMMITS = 20
};

typedef struct {
    xmp_persistence *p;
    xmp_sqlite_impl *impl;
    xp_mutex mu;
    bool writer_done;
    sqlite3 *active[READER_COUNT];
} concurrency_state;

typedef struct {
    concurrency_state *s;
    xmp_persistence *p;
    int role; /* 0..3 readers, 4 writer */
    const char *name;
    bool failed;
    unsigned long rounds;
} thread_arg;

static void mark_failed(thread_arg *a, const char *what)
{
    if (!a->failed) {
        fprintf(stderr, "%s thread: %s failed\n", a->name, what);
    }
    a->failed = true;
}

static bool uid_valid(const char *uid)
{
    if (strlen(uid) != XMP_UID_LEN) {
        return false;
    }
    for (size_t i = 0; i < XMP_UID_LEN; i++) {
        char c = uid[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') {
                return false;
            }
            continue;
        }
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

/* Claims this reader's active slot and reports whether the same connection
 * is already leased by another reader thread. */
static bool claim_reader_slot(concurrency_state *s, int role, sqlite3 *db)
{
    bool duplicate = false;

    xp_mutex_lock(&s->mu);
    for (int i = 0; i < READER_COUNT; i++) {
        if (i != role && s->active[i] == db) {
            duplicate = true;
        }
    }
    s->active[role] = db;
    xp_mutex_unlock(&s->mu);
    return duplicate;
}

static void release_reader_slot(concurrency_state *s, int role)
{
    xp_mutex_lock(&s->mu);
    s->active[role] = NULL;
    xp_mutex_unlock(&s->mu);
}

static bool writer_is_done(concurrency_state *s)
{
    bool done;

    xp_mutex_lock(&s->mu);
    done = s->writer_done;
    xp_mutex_unlock(&s->mu);
    return done;
}

static int seed_database(xmp_persistence *p)
{
    xmp_error e;
    xmp_txn *tx = NULL;
    char uid[XMP_UID_BUF];

    xmp_error_clear(&e);
    XMP_CHECK(xmp_write_begin(p, &tx, &e) == XMP_OK && tx != NULL);
    xmp_test_uid(uid, 0);
    xmp_new_message m =
        xmp_test_msg("bob@x", 1000, "<message>0</message>", "body-0");
    xmp_append_result ar;
    XMP_CHECK(xmp_append(tx, "alice@x", uid, &m, &ar, &e) == XMP_OK);
    XMP_CHECK(ar.stored && ar.ts == 1000);
    const char *groups[] = {"friends"};
    xmp_roster_item item;
    memset(&item, 0, sizeof item);
    XMP_CHECK(xmp_roster_set(tx, "alice@x", "bob@x", "name-0", groups, 1,
                             &item, &e) == XMP_OK);
    xmp_roster_item_free(&item);
    XMP_CHECK(xmp_roster_set_state(tx, "alice@x", "bob@x", XMP_ROSTER_BOTH,
                                   false, &e) == XMP_OK);
    char *always_items[1] = {(char *)"always@x"};
    char *never_items[1] = {(char *)"never@x"};
    xmp_mam_prefs prefs;
    memset(&prefs, 0, sizeof prefs);
    prefs.default_pref = XMP_MAM_DEFAULT_ALWAYS;
    prefs.always.items = always_items;
    prefs.always.count = 1;
    prefs.never.items = never_items;
    prefs.never.count = 1;
    XMP_CHECK(xmp_mam_prefs_set(tx, "alice@x", &prefs, &e) == XMP_OK);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);
    return 0;
}

static int check_filtered_page(xmp_txn *tx, thread_arg *a)
{
    xmp_error e;
    xmp_archive_query q;
    xmp_archive_page page;
    int failed = 0;

    xmp_error_clear(&e);
    memset(&q, 0, sizeof q);
    q.with_jid = "bob@x";
    q.limit = 5;
    q.include_groupchat = XMP_GC_EXCLUDE;
    memset(&page, 0, sizeof page);
    if (xmp_page(tx, "alice@x", &q, &page, &e) != XMP_OK) {
        mark_failed(a, "xmp_page");
        failed = 1;
    } else if (page.count < 1 || page.count > 5) {
        mark_failed(a, "filtered page count out of range");
        failed = 1;
    } else {
        for (size_t i = 0; i < page.count; i++) {
            const xmp_archived_message *m = &page.items[i];
            if (!uid_valid(m->uid) || !m->with_jid ||
                strcmp(m->with_jid, "bob@x") != 0 || !m->body ||
                strncmp(m->body, "body-", 5) != 0 || !m->stanza.data ||
                m->stanza.len == 0 || m->ts < 1000) {
                mark_failed(a, "filtered page item invalid");
                failed = 1;
                break;
            }
        }
    }
    xmp_archive_page_free(&page);
    return failed;
}

static int check_roster(xmp_txn *tx, thread_arg *a)
{
    xmp_error e;
    xmp_roster_items items;
    int failed = 0;

    xmp_error_clear(&e);
    memset(&items, 0, sizeof items);
    if (xmp_roster_list(tx, "alice@x", &items, &e) != XMP_OK) {
        mark_failed(a, "xmp_roster_list");
        failed = 1;
    } else if (items.count != 1 || !items.items || !items.items[0].jid ||
               strcmp(items.items[0].jid, "bob@x") != 0 ||
               !items.items[0].name ||
               strncmp(items.items[0].name, "name-", 5) != 0 ||
               items.items[0].group_count != 1 || !items.items[0].groups ||
               strcmp(items.items[0].groups[0], "friends") != 0 ||
               items.items[0].subscription != XMP_ROSTER_BOTH ||
               items.items[0].ask_subscribe) {
        mark_failed(a, "roster item snapshot invalid");
        failed = 1;
    }
    xmp_roster_items_free(&items);
    return failed;
}

static int check_prefs(xmp_txn *tx, thread_arg *a)
{
    xmp_error e;
    xmp_mam_prefs prefs;
    bool found = false;
    int failed = 0;

    xmp_error_clear(&e);
    memset(&prefs, 0, sizeof prefs);
    if (xmp_mam_prefs_get(tx, "alice@x", &prefs, &found, &e) != XMP_OK) {
        mark_failed(a, "xmp_mam_prefs_get");
        failed = 1;
    } else if (!found ||
               (prefs.default_pref != XMP_MAM_DEFAULT_ALWAYS &&
                prefs.default_pref != XMP_MAM_DEFAULT_NEVER) ||
               prefs.always.count != 1 || !prefs.always.items ||
               strcmp(prefs.always.items[0], "always@x") != 0 ||
               prefs.never.count != 1 || !prefs.never.items ||
               strcmp(prefs.never.items[0], "never@x") != 0) {
        mark_failed(a, "prefs snapshot invalid");
        failed = 1;
    }
    xmp_mam_prefs_free(&prefs);
    return failed;
}

static int check_filtered_id_page(xmp_txn *tx, thread_arg *a)
{
    xmp_error e;
    char uid0[XMP_UID_BUF];
    const char *ids[1];
    xmp_archive_query q;
    xmp_archive_page page;
    int failed = 0;

    xmp_test_uid(uid0, 0);
    ids[0] = uid0;
    xmp_error_clear(&e);
    memset(&q, 0, sizeof q);
    q.filter_ids = ids;
    q.filter_id_count = 1;
    q.limit = 5;
    memset(&page, 0, sizeof page);
    if (xmp_page(tx, "alice@x", &q, &page, &e) != XMP_OK) {
        mark_failed(a, "filtered id xmp_page");
        failed = 1;
    } else if (page.count != 1 || !page.items ||
               strcmp(page.items[0].uid, uid0) != 0 ||
               !page.items[0].body ||
               strcmp(page.items[0].body, "body-0") != 0 ||
               !page.items[0].with_jid ||
               strcmp(page.items[0].with_jid, "bob@x") != 0 ||
               !page.items[0].stanza.data || page.items[0].stanza.len == 0) {
        mark_failed(a, "filtered id page snapshot invalid");
        failed = 1;
    }
    xmp_archive_page_free(&page);
    return failed;
}

static void reader_thread(void *vp)
{
    thread_arg *a = vp;
    concurrency_state *s = a->s;

    for (;;) {
        xmp_error e;
        xmp_txn *tx = NULL;
        xmp_error_clear(&e);
        if (xmp_read_begin(s->p, &tx, &e) != XMP_OK || !tx) {
            mark_failed(a, "xmp_read_begin");
            break;
        }
        xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
        sqlite3 *db = state ? state->db : NULL;
        if (!state || state->is_write || !db || db == s->impl->write_db) {
            mark_failed(a, "read transaction connection invalid");
            xmp_rollback(tx);
            break;
        }
        if (claim_reader_slot(s, a->role, db)) {
            mark_failed(a, "reader connection double-leased");
        }
        size_t idle = 0;
        uint64_t opened = 0;
        xs_pool_stats(s->impl->shared, &idle, &opened);
        if (idle > XS_READ_POOL_MAX || opened > READER_COUNT) {
            mark_failed(a, "reader pool stats invalid");
        }
        int failed = a->failed ? 1 : 0;
        if (!failed) {
            switch (a->role) {
            case 0:
                failed = check_filtered_page(tx, a);
                break;
            case 1:
                failed = check_roster(tx, a);
                break;
            case 2:
                failed = check_prefs(tx, a);
                break;
            default:
                failed = check_filtered_id_page(tx, a);
                break;
            }
        }
        release_reader_slot(s, a->role);
        if (failed) {
            xmp_rollback(tx);
            break;
        }
        if (xmp_commit(tx, &e) != XMP_OK) {
            mark_failed(a, "read commit");
            break;
        }
        a->rounds++;
        if (a->rounds >= MAX_READER_ROUNDS) {
            mark_failed(a, "reader round bound reached");
            break;
        }
        if (writer_is_done(s)) {
            break;
        }
    }
}

static void writer_thread(void *vp)
{
    thread_arg *a = vp;
    concurrency_state *s = a->s;

    for (unsigned i = 1; i <= WRITER_COMMITS; i++) {
        xmp_error e;
        xmp_txn *tx = NULL;
        xmp_error_clear(&e);
        if (xmp_write_begin(s->p, &tx, &e) != XMP_OK || !tx) {
            mark_failed(a, "xmp_write_begin");
            break;
        }
        xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
        if (!state || !state->is_write || state->db != s->impl->write_db) {
            mark_failed(a, "write transaction state invalid");
            xmp_rollback(tx);
            break;
        }
        char uid[XMP_UID_BUF];
        char body[32];
        char stanza[64];
        char name[32];
        xmp_test_uid(uid, i);
        (void)snprintf(body, sizeof body, "body-%u", i);
        (void)snprintf(stanza, sizeof stanza, "<message>%u</message>", i);
        (void)snprintf(name, sizeof name, "name-%u", i);
        xmp_new_message m =
            xmp_test_msg("bob@x", 1000 + (int64_t)i, stanza, body);
        xmp_append_result ar;
        if (xmp_append(tx, "alice@x", uid, &m, &ar, &e) != XMP_OK ||
            !ar.stored) {
            mark_failed(a, "xmp_append");
            xmp_rollback(tx);
            break;
        }
        const char *groups[] = {"friends"};
        xmp_roster_item item;
        memset(&item, 0, sizeof item);
        if (xmp_roster_set(tx, "alice@x", "bob@x", name, groups, 1, &item,
                           &e) != XMP_OK) {
            mark_failed(a, "xmp_roster_set");
            xmp_roster_item_free(&item);
            xmp_rollback(tx);
            break;
        }
        xmp_roster_item_free(&item);
        if (xmp_roster_set_state(tx, "alice@x", "bob@x", XMP_ROSTER_BOTH, false,
                                 &e) != XMP_OK) {
            mark_failed(a, "xmp_roster_set_state");
            xmp_rollback(tx);
            break;
        }
        char *always_items[1] = {(char *)"always@x"};
        char *never_items[1] = {(char *)"never@x"};
        xmp_mam_prefs prefs;
        memset(&prefs, 0, sizeof prefs);
        prefs.default_pref = (i % 2 == 0) ? XMP_MAM_DEFAULT_ALWAYS
                                          : XMP_MAM_DEFAULT_NEVER;
        prefs.always.items = always_items;
        prefs.always.count = 1;
        prefs.never.items = never_items;
        prefs.never.count = 1;
        if (xmp_mam_prefs_set(tx, "alice@x", &prefs, &e) != XMP_OK) {
            mark_failed(a, "xmp_mam_prefs_set");
            xmp_rollback(tx);
            break;
        }
        if (xmp_commit(tx, &e) != XMP_OK) {
            mark_failed(a, "write commit");
            break;
        }
        a->rounds++;
    }
    xp_mutex_lock(&s->mu);
    s->writer_done = true;
    xp_mutex_unlock(&s->mu);
}

static void concurrency_thread(void *vp)
{
    thread_arg *a = vp;

    if (a->role == READER_COUNT) {
        writer_thread(vp);
    } else {
        reader_thread(vp);
    }
}

static int verify_final_state(xmp_persistence *p)
{
    xmp_error e;
    xmp_txn *tx = NULL;
    xmp_error_clear(&e);
    XMP_CHECK(xmp_read_begin(p, &tx, &e) == XMP_OK && tx != NULL);

    xmp_archive_query q;
    memset(&q, 0, sizeof q);
    q.limit = 1000;
    xmp_archive_page page;
    memset(&page, 0, sizeof page);
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &page, &e) == XMP_OK);
    XMP_CHECK(page.count == WRITER_COMMITS + 1 && page.complete);
    char last_uid[XMP_UID_BUF];
    xmp_test_uid(last_uid, WRITER_COMMITS);
    const xmp_archived_message *last = &page.items[page.count - 1];
    XMP_CHECK(strcmp(last->uid, last_uid) == 0);
    XMP_CHECK(last->ts == 1000 + WRITER_COMMITS);
    XMP_CHECK(last->body != NULL &&
              strcmp(last->body, "body-60") == 0);
    xmp_archive_page_free(&page);

    xmp_roster_items items;
    memset(&items, 0, sizeof items);
    XMP_CHECK(xmp_roster_list(tx, "alice@x", &items, &e) == XMP_OK);
    XMP_CHECK(items.count == 1 && items.items && items.items[0].name &&
              strcmp(items.items[0].name, "name-60") == 0 &&
              items.items[0].subscription == XMP_ROSTER_BOTH);
    xmp_roster_items_free(&items);

    xmp_mam_prefs prefs;
    memset(&prefs, 0, sizeof prefs);
    bool found = false;
    XMP_CHECK(xmp_mam_prefs_get(tx, "alice@x", &prefs, &found, &e) == XMP_OK);
    XMP_CHECK(found && prefs.default_pref == XMP_MAM_DEFAULT_ALWAYS);
    XMP_CHECK(prefs.always.count == 1 && prefs.always.items &&
              strcmp(prefs.always.items[0], "always@x") == 0);
    XMP_CHECK(prefs.never.count == 1 && prefs.never.items &&
              strcmp(prefs.never.items[0], "never@x") == 0);
    xmp_mam_prefs_free(&prefs);

    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);
    return 0;
}

static int test_concurrent_readers_and_writer(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    concurrency_state state;
    thread_arg args[READER_COUNT + 1];
    void *arg_ptrs[READER_COUNT + 1];
    static const char *const names[READER_COUNT + 1] = {
        "page", "roster", "prefs", "filter", "writer"
    };

    XMP_CHECK(xmp_test_db_path(&db, "concurrency-rw") == 0);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
    XMP_CHECK(seed_database(p) == 0);

    memset(&state, 0, sizeof state);
    state.p = p;
    state.impl = impl;
    xp_mutex_init(&state.mu);
    for (int i = 0; i < READER_COUNT + 1; i++) {
        memset(&args[i], 0, sizeof args[i]);
        args[i].s = &state;
        args[i].p = p;
        args[i].role = i;
        args[i].name = names[i];
        arg_ptrs[i] = &args[i];
    }
    int run_status = xmp_test_run_threads(READER_COUNT + 1,
                                          concurrency_thread, arg_ptrs);
    xp_mutex_destroy(&state.mu);
    XMP_CHECK(run_status == 0);

    int failed = 0;
    for (int i = 0; i < READER_COUNT + 1; i++) {
        if (args[i].failed) {
            failed = 1;
        }
    }
    if (args[READER_COUNT].rounds != WRITER_COMMITS) {
        fprintf(stderr, "writer committed %lu of %d transactions\n",
                args[READER_COUNT].rounds, WRITER_COMMITS);
        failed = 1;
    }
    for (int i = 0; i < READER_COUNT; i++) {
        if (args[i].rounds == 0) {
            fprintf(stderr, "%s reader completed no reads\n", names[i]);
            failed = 1;
        }
    }
    XMP_CHECK(failed == 0);

    XMP_CHECK(verify_final_state(p) == 0);

    size_t idle = 0;
    uint64_t opened = 0;
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(opened >= 1 && opened <= READER_COUNT);
    XMP_CHECK(idle == opened);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

typedef struct {
    xmp_persistence *p;
    int role;
    const char *name;
    bool failed;
    unsigned long rounds;
} contention_arg;

static void contention_writer_thread(void *vp)
{
    contention_arg *a = vp;

    for (unsigned i = 1; i <= CONTENTION_COMMITS; i++) {
        xmp_error e;
        xmp_txn *tx = NULL;
        xmp_error_clear(&e);
        if (xmp_write_begin(a->p, &tx, &e) != XMP_OK || !tx) {
            a->failed = true;
            fprintf(stderr, "%s writer: write_begin failed\n", a->name);
            return;
        }
        char uid[XMP_UID_BUF];
        char body[32];
        char stanza[48];
        char name[32];
        char contact[32];
        xmp_test_uid(uid, 1000u + (unsigned)a->role * 1000u + i);
        (void)snprintf(body, sizeof body, "body-%d-%u", a->role, i);
        (void)snprintf(stanza, sizeof stanza, "<message>%d-%u</message>",
                       a->role, i);
        (void)snprintf(name, sizeof name, "name-%d-%u", a->role, i);
        (void)snprintf(contact, sizeof contact, "bob%d@x", a->role);
        xmp_new_message m =
            xmp_test_msg("bob@x", 1000 + (int64_t)i, stanza, body);
        xmp_append_result ar;
        if (xmp_append(tx, "shared@x", uid, &m, &ar, &e) != XMP_OK ||
            !ar.stored) {
            a->failed = true;
            fprintf(stderr, "%s writer: append failed\n", a->name);
            xmp_rollback(tx);
            return;
        }
        const char *groups[] = {"friends"};
        xmp_roster_item item;
        memset(&item, 0, sizeof item);
        if (xmp_roster_set(tx, "alice@x", contact, name, groups, 1, &item,
                           &e) != XMP_OK) {
            a->failed = true;
            fprintf(stderr, "%s writer: roster_set failed\n", a->name);
            xmp_roster_item_free(&item);
            xmp_rollback(tx);
            return;
        }
        xmp_roster_item_free(&item);
        if (xmp_commit(tx, &e) != XMP_OK) {
            a->failed = true;
            fprintf(stderr, "%s writer: commit failed\n", a->name);
            return;
        }
        a->rounds++;
    }
}

static int test_writer_transactions_serialized(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    contention_arg args[CONTENTION_THREADS];
    void *arg_ptrs[CONTENTION_THREADS];
    static const char *const names[CONTENTION_THREADS] = {"w0", "w1"};

    XMP_CHECK(xmp_test_db_path(&db, "concurrency-writers") == 0);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    for (int i = 0; i < CONTENTION_THREADS; i++) {
        memset(&args[i], 0, sizeof args[i]);
        args[i].p = p;
        args[i].role = i;
        args[i].name = names[i];
        arg_ptrs[i] = &args[i];
    }
    XMP_CHECK(xmp_test_run_threads(CONTENTION_THREADS,
                                   contention_writer_thread, arg_ptrs) == 0);
    for (int i = 0; i < CONTENTION_THREADS; i++) {
        XMP_CHECK(!args[i].failed);
        XMP_CHECK(args[i].rounds == CONTENTION_COMMITS);
    }

    xmp_txn *tx = xmp_test_read(p);
    xmp_archive_query q;
    memset(&q, 0, sizeof q);
    q.limit = 1000;
    xmp_archive_page page;
    memset(&page, 0, sizeof page);
    XMP_CHECK(xmp_page(tx, "shared@x", &q, &page, &e) == XMP_OK);
    XMP_CHECK(page.count ==
                  (size_t)CONTENTION_THREADS * (size_t)CONTENTION_COMMITS &&
              page.complete);
    for (size_t i = 0; i < page.count; i++) {
        XMP_CHECK(uid_valid(page.items[i].uid));
    }
    xmp_archive_page_free(&page);
    for (int r = 0; r < CONTENTION_THREADS; r++) {
        char uid[XMP_UID_BUF];
        xmp_test_uid(uid, 1000u + (unsigned)r * 1000u + 1u);
        bool exists = false;
        XMP_CHECK(xmp_exists(tx, "shared@x", uid, &exists, &e) == XMP_OK &&
                  exists);
    }
    xmp_roster_items items;
    memset(&items, 0, sizeof items);
    XMP_CHECK(xmp_roster_list(tx, "alice@x", &items, &e) == XMP_OK);
    XMP_CHECK(items.count == CONTENTION_THREADS);
    for (size_t i = 0; i < items.count; i++) {
        XMP_CHECK(items.items[i].jid != NULL && items.items[i].name != NULL);
        XMP_CHECK((strcmp(items.items[i].jid, "bob0@x") == 0 &&
                   strcmp(items.items[i].name, "name-0-20") == 0) ||
                  (strcmp(items.items[i].jid, "bob1@x") == 0 &&
                   strcmp(items.items[i].name, "name-1-20") == 0));
    }
    xmp_roster_items_free(&items);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_read_commit_failure_propagates(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_txn *tx = NULL;

    XMP_CHECK(xmp_test_db_path(&db, "read-commit-fail") == 0);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;

    XMP_CHECK(xmp_read_begin(p, &tx, &e) == XMP_OK && tx != NULL);
    xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
    XMP_REQUIRE(state != NULL && state->db != NULL && !state->is_write);

    /* End the transaction behind the backend's back so its COMMIT fails. */
    XMP_REQUIRE(sqlite3_exec(state->db, "ROLLBACK;", NULL, NULL, NULL) ==
                SQLITE_OK);
    xmp_error_clear(&e);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_UNAVAILABLE);
    XMP_CHECK(e.code == XMP_UNAVAILABLE);
    tx = NULL;

    size_t idle = 99;
    uint64_t opened = 0;
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(opened == 1 && idle == 0);

    /* The failed connection was discarded; a fresh one serves the next read. */
    tx = xmp_test_read(p);
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(opened == 2 && idle == 0);
    bool exists = true;
    XMP_CHECK(xmp_exists(tx, "alice@x", "00000000-0000-4000-8000-000000000000",
                         &exists, &e) == XMP_OK);
    XMP_CHECK(!exists);
    xmp_test_commit(tx);
    xs_pool_stats(impl->shared, &idle, &opened);
    XMP_CHECK(opened == 2 && idle == 1);

    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

int main(void)
{
    int failed = 0;

    if (test_concurrent_readers_and_writer() != 0) {
        failed = 1;
    }
    if (test_writer_transactions_serialized() != 0) {
        failed = 1;
    }
    if (test_read_commit_failure_propagates() != 0) {
        failed = 1;
    }
    return failed ? 1 : 0;
}
