# xmpp-persistence Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build a C11 persistence library implementing `docs/xmpp-persistence-spec.md`: ordered message archives, paginated MAM queries, redaction, trim/purge, generational room state, and orphan administration, with an SQLite adapter.

**Architecture:** Callers use one public handle/transaction API in `include/xmpp_persistence.h`. Public functions dispatch through a private backend vtable, so tests and callers never see SQLite types. The SQLite adapter owns the schema, migrations, a serialized write connection, per-transaction read connections, process locking, and all SQL.

**Tech Stack:** C11, CMake >= 3.16, vendored SQLite amalgamation 3.55.0, CTest, small assert-style C tests with no framework.

**Spec:** `docs/xmpp-persistence-spec.md`

## Global Constraints

- C11, no compiler extensions; warnings clean under `-Wall -Wextra -Wpedantic` (or `/W4`).
- SQLite 3.55.0 amalgamation is vendored at `third_party/sqlite/`; no system SQLite dependency.
- `sqlite3.h` appears only under `src/sqlite/`, `third_party/sqlite/`, and SQLite-specific tests. It never appears in `include/`.
- `seq` never appears in the public API or contract tests; internal order keys are not a port value. Tests assert order relations, never order-key values.
- All SQL values are bound parameters. Only the `IN (...)` placeholder list is built dynamically.
- SQLite settings: `journal_mode=WAL`, `foreign_keys=ON` on every connection, `synchronous=FULL` (decision below), `busy_timeout=5000`, `user_version=1`. Refuse a newer `user_version`.
- One process per database file, enforced by an exclusive `<path>.lock` held for the persistence handle's lifetime.
- One write transaction at a time globally; reads get their own connection and one snapshot. Write operations called in a read transaction return `XMP_INVALID_ARGUMENT`.
- Canonical UIDs are lower-case UUIDv4 text, 36 characters, version nibble `4`, variant in `8..b`. All IDs validated as canonical are checked before lookup.
- Every `out` parameter is zeroed on error. Free functions accept `NULL` or an already-zeroed object.
- `xmp_error` may be `NULL`; errors copy at most `XMP_ERROR_ID_MAX - 1` characters of the relevant id.
- All operations are synchronous and do no network I/O. Callers must commit before emitting or acking a stanza.
- No automatic retention timer; no durable occupant list, session state, or S2S queue.

## Decisions Settled In This Plan

- **Durability:** `synchronous=FULL`, because D7 treats a message as accepted when its write commits. README documents WAL, FULL, busy timeout, and single-process locking.
- **Spec-consistent return choices where §4.5 is broader than §4.2/§4.3/§6.5:** `room_get` returns `found=false` with `XMP_OK` when absent; `room_destroy` returns `destroyed=false` with `XMP_OK`; `redact` returns `redacted=false` with `XMP_OK` when the named row is unknown and still cascades to mirrors. `room_set_subject` on an absent room returns `XMP_NOT_FOUND` (`room`).
- **Added port operation:** `room_get_config`, because a restarted server needs to reload durable room configuration and §4.3 defines no getter. Missing room is `NotFound('room')`; an existing room with no fields returns an empty list. Rows are ordered by `var`.
- **Room field validation:** empty `var`, `NULL` `var`/`value`, or duplicate non-`FORM_TYPE` `var` returns `XMP_INVALID_ARGUMENT` before any mutation. `FORM_TYPE` is skipped, including when repeated. Empty `value` is stored verbatim.
- **Affiliation and role reads:** `room_affiliation`/`room_role` return `XMP_AFF_NONE`/`XMP_ROLE_NONE` when no row exists, without requiring the room to exist. List functions return empty lists for an absent room. Set functions require a live room: `NotFound('room')`.
- **Nick actions:** `XMP_NICK_KEEP` keeps an existing reserved nick (`NULL` on insert); `XMP_NICK_CLEAR` stores `NULL`; `XMP_NICK_SET` requires a non-`NULL` nick. `outcast` always clears the reserved nick.
- **Subject:** `room_set_subject` always stores the new subject and `now`; `changed` is true iff the previous subject was `NULL` or differed.
- **Lists are deterministic:** rooms, affiliations, and roles sort by JID; config fields by `var`; sweep results by JID; `orphan_list` by `(room, generation)`.
- **Argument rules:** `append` requires a non-empty stanza blob (`len > 0`), so `stanza.data == NULL` on a page item unambiguously means redacted. Malformed canonical UID input is `XMP_INVALID_ARGUMENT`; well-formed unknown ids are `NotFound`. `room_claim` rejects negative or overflowing `now + timeout_ms`. SQLite-only paths are rejected as `XMP_INVALID_ARGUMENT`. `filter_ids` count zero means no id predicate.
- **Trim:** when no row in the archive has `ts >= keep_since`, delete all rows directly instead of computing `max + 1`.

## Review Focus

1. **Multi-statement write fails midway** (invalid/duplicate config field after a state update) must leave no partial mutation. Owner: Task 5 test `room_set_config_invalid_fields_leave_room_locked` and `room_configure_invalid_fields_keep_old_sheet`.
2. **Snapshot isolation:** a read transaction must not see a write committed after the read snapshot began. Owner: Task 2 test `read_snapshot_ignores_later_commit`.
3. **Error-path cleanup:** a `page` call that resolves valid ids and then misses must leave a zeroed, safely freeable output and no leaked statement/rows. Owner: Task 3 test `page_unknown_ids_raise_not_found`.
4. **Opaque stanza blob:** binary bytes, including embedded NUL, must round-trip by length, not `strlen`. Owner: Task 3 test `page_preserves_binary_blob_and_null_body`.
5. **Wrong transaction kind:** a write operation inside a read transaction must fail as `InvalidArgument` and mutate nothing. Owner: Task 2 test `append_in_read_txn_is_invalid_argument`.

---

## File Map

- `include/xmpp_persistence.h` — locked public API: value types, errors, transactions, archive/room/admin operations.
- `include/xmpp_persistence_sqlite.h` — SQLite adapter constructor.
- `src/xmp_internal.h` — opaque handle/txn layouts, backend vtable, shared helpers.
- `src/xmp_api.c` — public dispatch wrappers.
- `src/xmp_util.c` — allocation, UID validation, error formatting.
- `src/xmp_values.c` — free functions for owned result types.
- `src/xmp_platform.h/.c` — mutex wrapper (Windows SRWLOCK, POSIX pthread mutex).
- `src/sqlite/xmp_sqlite_internal.h` — adapter state, transactions, order-key helpers, statement fields.
- `src/sqlite/xmp_sqlite.c` — open/close, lock file, pragmas, migrations, transaction lifecycle, SQL error mapping, savepoints.
- `src/sqlite/xmp_sqlite_archive.c` — UID, append, page, bounds, exists, redact, trim, purge.
- `src/sqlite/xmp_sqlite_room.c` — room lifecycle, config, subject, affiliations, roles.
- `src/sqlite/xmp_sqlite_admin.c` — orphan list/delete, graft.
- `src/sqlite/migrations/0001_init.sql` — reference schema (§5.1–§5.2).
- `src/sqlite/migrations/0001_init_text_order.sql` — swap-in schema with text order keys (Task 9).
- `scripts/embed_migrations.cmake` — turns migration `.sql` files into a generated C header.
- `third_party/sqlite/` — SQLite 3.55.0 amalgamation (`sqlite3.c`, `sqlite3.h`, `sqlite3ext.h`, `ORIGIN.txt`).
- `tests/test_support.h/.c`, `tests/contract.h` — check macros, temp DBs, deterministic UIDs, backend factory, thread helper.
- `tests/contract_archive.c`, `tests/contract_room.c`, `tests/contract_admin.c` — reusable backend-agnostic tests.
- `tests/test_contract_sqlite.c` — runs all contract suites against the shipped SQLite adapter.
- `tests/test_alt_contract.c` — runs the unchanged contract suites against the text-order adapter.
- `tests/test_sqlite_open.c`, `tests/test_sqlite_helpers.c`, `tests/helpers/crash_writer.c`, `tests/helpers/lock_probe.c` — adapter-specific open, crash, and process-lock tests.
- `README.md` — final build, usage, durability, and limits documentation (Task 10).

---

## Locked Public API

`include/xmpp_persistence.h` after Task 1:

```c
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
    XMP_NF_ARCHIVE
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

void xmp_close(xmp_persistence *p);
xmp_status xmp_read_begin(xmp_persistence *p, xmp_txn **out, xmp_error *err);
xmp_status xmp_write_begin(xmp_persistence *p, xmp_txn **out, xmp_error *err);
xmp_status xmp_commit(xmp_txn *tx, xmp_error *err);
void xmp_rollback(xmp_txn *tx);

xmp_status xmp_new_uid(xmp_persistence *p, char out[XMP_UID_BUF], xmp_error *err);
xmp_status xmp_append(xmp_txn *tx, const char *archive, const char *uid,
                      const xmp_new_message *entry, xmp_append_result *out,
                      xmp_error *err);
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
xmp_status xmp_room_list(xmp_txn *tx, bool filter_state, xmp_room_state state,
                         xmp_room_list *out, xmp_error *err);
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

xmp_status xmp_orphan_list(xmp_txn *tx, xmp_orphan_list *out, xmp_error *err);
xmp_status xmp_orphan_delete(xmp_txn *tx, const char *room, int64_t generation,
                             int64_t *deleted, xmp_error *err);
xmp_status xmp_room_graft(xmp_txn *tx, const char *room, int64_t generation,
                          xmp_graft_result *out, xmp_error *err);

#ifdef __cplusplus
}
#endif

#endif
```

`include/xmpp_persistence_sqlite.h`:

```c
#ifndef XMPP_PERSISTENCE_SQLITE_H
#define XMPP_PERSISTENCE_SQLITE_H

#include "xmpp_persistence.h"

xmp_status xmp_sqlite_open(const char *path, xmp_persistence **out,
                           xmp_error *err);

#endif
```

Internal seam in `src/xmp_internal.h`: `struct xmp_backend_ops` has one member per public function taking `xmp_persistence *` or `xmp_txn *`, with the same name and signature (for example `.append`, `.page`, `.room_claim`, `.orphan_list`, `.close`). `struct xmp_persistence { const struct xmp_backend_ops *ops; void *impl; };` and `struct xmp_txn { const struct xmp_backend_ops *ops; void *impl; bool is_write; };`. Public wrappers dispatch; adapters set `xmp_txn.is_write`.

---

### Task 1: Public API, backend seam, SQLite open and schema

**Files:**
- Modify: `include/xmpp_persistence.h`, `CMakeLists.txt`
- Create: `include/xmpp_persistence_sqlite.h`, `src/xmp_internal.h`, `src/xmp_api.c`, `src/xmp_util.c`, `src/xmp_values.c`, `src/xmp_platform.h`, `src/xmp_platform.c`, `src/sqlite/xmp_sqlite_internal.h`, `src/sqlite/xmp_sqlite.c`, `src/sqlite/migrations/0001_init.sql`, `scripts/embed_migrations.cmake`, `third_party/sqlite/sqlite3.c`, `third_party/sqlite/sqlite3.h`, `third_party/sqlite/sqlite3ext.h`, `third_party/sqlite/ORIGIN.txt`, `tests/test_support.h`, `tests/test_support.c`, `tests/test_sqlite_open.c`

**Interfaces:**
- Produces: the locked public header above, `xmp_sqlite_open`, `xmp_backend_ops`, `xmp_read_begin`/`xmp_write_begin`/`xmp_commit`/`xmp_rollback`/`xmp_close`, and zero-safe free helpers.
- Produces test helpers: `XMP_CHECK`, `XMP_REQUIRE`, `xmp_test_db`, `xmp_test_db_path`, `xmp_test_db_cleanup`.

- [ ] **Step 1: Write failing SQLite open tests**

In `tests/test_sqlite_open.c` (linked with `xmpp_persistence` and `xmp_sqlite3` so it can inspect raw SQLite state):

```c
static int test_open_creates_schema_v1(void)
{
    xmp_test_db db; xmp_persistence *p = NULL; xmp_error e;
    XMP_CHECK(xmp_test_db_path(&db, "open-schema") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK && p != NULL);
    xmp_close(p);
    /* Raw connection checks: */
    /* PRAGMA user_version == 1; PRAGMA journal_mode == "wal"; */
    /* six tables: messages, rooms, room_generations, room_config,
       room_affiliations, room_roles; trigger trg_messages_ts_monotonic == 1. */
    XMP_CHECK(raw_open_and_check_schema(db.path) == 0);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_refuses_newer_schema(void)
{
    xmp_test_db db; xmp_persistence *p = (xmp_persistence *)1; xmp_error e;
    XMP_CHECK(xmp_test_db_path(&db, "open-newer") == 0);
    XMP_CHECK(raw_make_db_with_user_version(db.path, 2) == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_UNAVAILABLE);
    XMP_CHECK(p == NULL);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_open_rejects_second_handle(void)
{
    xmp_test_db db; xmp_persistence *p1 = NULL, *p2 = NULL, *p3 = NULL; xmp_error e;
    XMP_CHECK(xmp_test_db_path(&db, "open-lock") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p1, &e) == XMP_OK);
    XMP_CHECK(xmp_sqlite_open(db.path, &p2, &e) == XMP_UNAVAILABLE && p2 == NULL);
    xmp_close(p1);
    XMP_CHECK(xmp_sqlite_open(db.path, &p3, &e) == XMP_OK);
    xmp_close(p3);
    xmp_test_db_cleanup(&db);
    return 0;
}
```

Also add: `test_transaction_lifecycle` (write begin→commit, read begin→commit, write begin→rollback, `xmp_write_begin(NULL, &tx, &e) == XMP_INVALID_ARGUMENT`); `test_open_invalid_path` (empty path → `XMP_INVALID_ARGUMENT`, missing parent directory → `XMP_UNAVAILABLE`, `out == NULL`); `test_free_helpers_zero_safe` (zero each result struct and pass to its free function, `xmp_error_clear(NULL)` safe, `xmp_close(NULL)` safe).

- [ ] **Step 2: Run tests to verify they fail**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_sqlite_open`
Expected: configure/build fails because `xmp_sqlite_open` and the new API do not exist.

- [ ] **Step 3: Implement the API seam and SQLite open**

1. Vendor SQLite 3.55.0 from `https://sqlite.org/2026/sqlite-amalgamation-3550000.zip` (SHA-256 `C3408626159420E3096FF78825648787EB92E3E1250ECBAE1EA096CFEB1FD782`). Commit `sqlite3.c`, `sqlite3.h`, `sqlite3ext.h`, and `ORIGIN.txt` (URL, version, SHA-256, public domain). Add static target `xmp_sqlite3` with include dir `third_party/sqlite`, compile definitions `SQLITE_THREADSAFE=1`, `SQLITE_OMIT_LOAD_EXTENSION`, `SQLITE_DQS=0`, `SQLITE_DEFAULT_FOREIGN_KEYS=1`, and warnings disabled for that target only.
2. Add `find_package(Threads REQUIRED)` when `NOT WIN32`; link `Threads::Threads` as a private dependency of `xmpp_persistence`.
3. Put the locked public header in `include/xmpp_persistence.h` and `xmp_sqlite_open` in `include/xmpp_persistence_sqlite.h`. Keep `src/xmp_version.c` and `test_scaffold.c`.
4. `src/xmp_platform.h/.c`: `xmp_mutex_init`, `xmp_mutex_destroy`, `xmp_mutex_lock`, `xmp_mutex_unlock`. Use `SRWLOCK` (`InitializeSRWLock`, `AcquireSRWLockExclusive`, `ReleaseSRWLockExclusive`) on `_WIN32`, `pthread_mutex_t` elsewhere.
5. `src/xmp_util.c`: `xmp_strdup`, `xmp_memdup`, `xmp_uid_valid` (36 chars, hyphens at 8/13/18/23, lower-case hex elsewhere, version `4` at index 14, variant `8/9/a/b` at index 19), `xmp_err_set(err, code)`, `xmp_err_not_found(err, kind, id)` (truncating copy), `xmp_err_no_memory(err)`.
6. `src/xmp_api.c`: implement all public dispatch wrappers for this task (`xmp_close`, `xmp_read_begin`, `xmp_write_begin`, `xmp_commit`, `xmp_rollback`, `xmp_error_clear`, `xmp_version`). Later tasks add wrappers as they add vtable entries. A missing vtable entry returns `XMP_UNAVAILABLE` rather than dereferencing `NULL`.
7. `src/xmp_values.c`: implement all free functions from the locked header. Free every owned `jid`, `archive`, `subject`, `with_jid`, `body`, `var`, `value`, `items`, and blob, then zero the struct.
8. `src/sqlite/migrations/0001_init.sql`: the SQL from spec §5.1 and §5.2 verbatim, in this order: `messages`, five indexes, `trg_messages_ts_monotonic`, `rooms`, `room_generations`, `room_config`, `room_affiliations`, `room_roles`.
9. `scripts/embed_migrations.cmake`: read every `*.sql` in `INPUT_DIR` sorted by name; generate `xmp_migrations_generated.h` with a `xmp_sqlite_migration { const char *name; const char *sql; }` array (`name` = filename without `.sql`, SQL as escaped C string literals). Add a custom command producing it in `${CMAKE_CURRENT_BINARY_DIR}/generated/`; add the generated dir to `xmpp_persistence` private includes.
10. `src/sqlite/xmp_sqlite_internal.h`: define `xmp_sqlite_impl` (path, lock handle, `sqlite3 *write_db`, mutex, order-kind field initialized to integer, prepared statement pointers added by later tasks) and `xmp_sqlite_txn` (owner, `sqlite3 *db`, `bool is_write`). Define `xmp_sqlite_txn *xmp_sqlite_tx(xmp_txn *tx)` and helpers `xmp_sqlite_map_rc(err, rc)` (SQLITE_NOMEM → `XMP_NO_MEMORY`, every other failure → `XMP_UNAVAILABLE`), `xmp_sqlite_exec(db, sql, err)`, and `xmp_sqlite_fail(impl, err, code)` that sets a message-free error and returns the code.
11. `src/sqlite/xmp_sqlite.c`:
    - `xmp_sqlite_open`: zero `*out`; reject `NULL`/empty/`:memory:` path as `XMP_INVALID_ARGUMENT`. Build `<path>.lock`; acquire an exclusive non-blocking lock (`CreateFileA` with `dwShareMode = 0` on Windows; `open(O_CREAT|O_RDWR, 0644)` + `flock(fd, LOCK_EX|LOCK_NB)` on POSIX; contention → `XMP_UNAVAILABLE`). Open the write connection with `SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX`. Execute `PRAGMA journal_mode=WAL`, `PRAGMA foreign_keys=ON`, `PRAGMA synchronous=FULL`, `PRAGMA busy_timeout=5000`. Read `PRAGMA user_version`; refuse `> 1` with `XMP_UNAVAILABLE`; if `0`, `BEGIN IMMEDIATE`, execute migration `0001_init`, set `PRAGMA user_version=1`, `COMMIT` (rollback and fail on any error); if `1`, do nothing. Under `#ifndef NDEBUG`, run `PRAGMA integrity_check` and require the single row `"ok"`. Initialize the mutex; on every failure close DB, release lock, free memory, zero `*out`, and return the error.
    - `xmp_sqlite_close`: finalize all statements, close write DB and release/close lock handle, destroy mutex, free impl and handle.
    - `xmp_write_begin`: lock mutex, open `xmp_txn`/`xmp_sqlite_txn`, execute `BEGIN IMMEDIATE`, set `is_write=true`; unlock on failure.
    - `xmp_read_begin`: open a dedicated `SQLITE_OPEN_READONLY|SQLITE_OPEN_FULLMUTEX` connection to the same path (not `:memory:`), set `busy_timeout=5000`, `foreign_keys=ON`, `PRAGMA query_only=ON`, execute `BEGIN DEFERRED`, set `is_write=false`. No write mutex is held.
    - `xmp_commit`: write tx runs `COMMIT` (on failure attempt `ROLLBACK` and return `XMP_UNAVAILABLE`), then unlocks; read tx closes its connection; both free the txn objects. `xmp_rollback`: write tx runs `ROLLBACK` and unlocks; read tx closes its connection; frees objects.
12. `tests/test_support.h/.c`: compile definition `XMP_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-tmp"`; create that directory on first path request; paths are `<tmp>/<label>-<pid>-<counter>.sqlite3`; cleanup unlinks `.sqlite3`, `-wal`, `-shm`, `.lock`. Normalize `system()` exit status in `xmp_test_system`.
13. Update `CMakeLists.txt`: library sources `src/xmp_version.c`, `src/xmp_api.c`, `src/xmp_util.c`, `src/xmp_values.c`, `src/xmp_platform.c`, `src/sqlite/xmp_sqlite.c` plus generated header and `xmp_sqlite3`; tests `test_scaffold` and `test_sqlite_open` (`add_test(NAME xmp_sqlite_open ...)`).

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug && cmake --build build && ctest --test-dir build --output-on-failure -R '^(xmp_scaffold|xmp_sqlite_open)$'`
Expected: both tests pass.

- [ ] **Step 5: Commit**

```sh
git add CMakeLists.txt include src scripts tests third_party
git commit -m "add public persistence API and SQLite open/schema"
```

---

### Task 2: UID generation, append, exists, bounds, transactions

**Files:**
- Modify: `include/xmpp_persistence.h` (no signature changes), `src/xmp_internal.h`, `src/xmp_api.c`, `src/sqlite/xmp_sqlite_internal.h`, `src/sqlite/xmp_sqlite.c`, `CMakeLists.txt`, `tests/test_support.h`, `tests/test_support.c`
- Create: `src/sqlite/xmp_sqlite_archive.c`, `tests/contract.h`, `tests/contract_archive.c`, `tests/test_contract_sqlite.c`

**Interfaces:**
- Consumes: Task 1 API/vtable/SQLite open and test helpers.
- Produces: `xmp_new_uid`, `xmp_append`, `xmp_exists`, `xmp_bounds`; `xmp_test_backend { const char *name; xmp_status (*open)(const char *, xmp_persistence **, xmp_error *); }`; `int xmp_contract_archive(const xmp_test_backend *backend)` (returns failure count, 0 = pass).
- Produces test helpers: `xmp_test_open`, `xmp_test_close`, `xmp_test_uid`, `xmp_test_msg`, `xmp_test_write`, `xmp_test_read`, `xmp_test_commit`, `xmp_test_rollback`.

- [ ] **Step 1: Write failing contract tests for append/bounds/UIDs**

Add helpers in `tests/test_support.h/.c`:

```c
typedef struct {
    const char *name;
    xmp_status (*open)(const char *path, xmp_persistence **out, xmp_error *err);
} xmp_test_backend;

int xmp_test_open(const xmp_test_backend *b, const char *label,
                  xmp_test_db *db, xmp_persistence **out);
int xmp_test_close(xmp_persistence *p, const xmp_test_db *db);
void xmp_test_uid(char out[XMP_UID_BUF], unsigned n); /* 00000000-0000-4000-8000-%012u */
xmp_new_message xmp_test_msg(const char *with_jid, int64_t ts,
                             const char *stanza, const char *body);
xmp_txn *xmp_test_write(xmp_persistence *p); /* aborts on begin failure */
xmp_txn *xmp_test_read(xmp_persistence *p);
void xmp_test_commit(xmp_txn *tx);            /* aborts on failure */
void xmp_test_rollback(xmp_txn *tx);
```

In `tests/contract_archive.c`, add these tests (each opens a fresh DB through `xmp_test_open`, uses `XMP_CHECK`, and closes with `xmp_test_close`):

```c
static int test_uid_format_and_uniqueness(const xmp_test_backend *b)
{
    /* open fresh; generate 1000 uids in a char[1000][XMP_UID_BUF] */
    /* every uid: strlen == 36, xmp_uid_valid(uid), version char '4',
       variant char in "89ab"; all 1000 distinct. */
}

static int test_append_idempotent_same_archive(const xmp_test_backend *b)
{
    xmp_test_db db; xmp_persistence *p; xmp_error e; xmp_append_result r;
    char u1[XMP_UID_BUF]; xmp_test_uid(u1, 1);
    XMP_CHECK(xmp_test_open(b, "append-idem", &db, &p) == XMP_OK);
    xmp_new_message m = xmp_test_msg("bob@x", 1000, "<message>one</message>", "one");
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == true && r.ts == 1000);
    m.ts = 2000; m.body = "two";
    XMP_CHECK(xmp_append(tx, "alice@x", u1, &m, &r, &e) == XMP_OK);
    XMP_CHECK(r.stored == false && r.ts == 1000);
    xmp_test_commit(tx);
    tx = xmp_test_read(p);
    bool has = true, ex = false; xmp_archive_bounds bd;
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK);
    XMP_CHECK(has && strcmp(bd.first_uid, u1) == 0 &&
              strcmp(bd.last_uid, u1) == 0 &&
              bd.first_ts == 1000 && bd.last_ts == 1000);
    XMP_CHECK(xmp_exists(tx, "alice@x", u1, &ex, &e) == XMP_OK && ex);
    XMP_CHECK(xmp_exists(tx, "other@x", u1, &ex, &e) == XMP_OK && !ex);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}
```

Also add:
- `test_append_same_uid_other_archive_invalid`: append uid1 to `alice@x`, append same uid to `bob@x` → `XMP_INVALID_ARGUMENT`; `bounds("bob@x")` has `has == false` and all fields zero.
- `test_append_clamps_timestamps_backwards`: archive `alice@x`: A ts 2000 → 2000; B ts 1500 → stored true, ts 2000; C ts 2500 → 2500; bounds first A/2000, last C/2500. Fresh archive `neg@x`: uid ts `-5` → ts 0. Fresh archive `hole@x`: no rows → `xmp_bounds` OK with `has == false`.
- `test_append_rejects_invalid_arguments`: uppercase/malformed/empty uid → `XMP_INVALID_ARGUMENT`; zero-length stanza (`data == NULL, len == 0`) → `XMP_INVALID_ARGUMENT`; mirror ref with empty `archive` or malformed `uid` → `XMP_INVALID_ARGUMENT`; `kind = 7` → `XMP_INVALID_ARGUMENT`.
- `test_append_in_read_txn_is_invalid_argument`: read txn append → `XMP_INVALID_ARGUMENT`; afterwards bounds still empty.
- `test_rollback_leaves_nothing`: write txn append then `xmp_rollback`; read txn exists false, bounds `has == false`.
- `test_commit_persists_across_reopen`: append, commit, close; reopen same path (new `xmp_test_backend` open, not cleanup), bounds still returns the row, cannot reopen while first handle open. Use a helper that reopens without deleting `db`.
- `test_read_snapshot_ignores_later_commit`: begin read, call bounds (empty snapshot); begin write on same `p`, append, commit; old read bounds still empty; commit read; new read sees the row.
- `test_bounds_tracks_first_and_last`: append A ts 100, B ts 200, C ts 300; bounds first A/100 last C/300; bounds on unknown archive returns empty.

`tests/test_contract_sqlite.c`:

```c
int main(void)
{
    xmp_test_backend backend = { "sqlite", xmp_sqlite_open };
    return xmp_contract_archive(&backend) == 0 ? 0 : 1;
}
```

- [ ] **Step 2: Run tests to verify they fail**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_contract_sqlite`
Expected: build fails because the new functions/helpers are not defined (or test fails on missing wrapper).

- [ ] **Step 3: Implement archive foundations**

1. `xmp_new_uid` SQLite op: `sqlite3_randomness(16, bytes)`, set `bytes[6] = (bytes[6] & 0x0f) | 0x40`, `bytes[8] = (bytes[8] & 0x3f) | 0x80`, format lower-case `8-4-4-4-12` with `snprintf`/hex into `out[XMP_UID_BUF]`. Public wrapper checks `p`, `out`; zero `out` on error.
2. Add prepared statements at open and finalize in close: `stmt_ts_max` (`SELECT COALESCE(MAX(ts), 0) FROM messages WHERE archive = ?1`), `stmt_insert_message` (`INSERT INTO messages (uid, archive, ts, with_jid, kind, body, stanza, origin_archive, origin_uid) VALUES (?1,...,?9) ON CONFLICT(uid) DO NOTHING`), `stmt_uid_lookup` (`SELECT archive, ts FROM messages WHERE uid = ?1`), `stmt_exists` (`SELECT 1 FROM messages WHERE archive = ?1 AND uid = ?2 LIMIT 1`), `stmt_bounds_first` and `stmt_bounds_last` (`SELECT uid, ts FROM messages WHERE archive = ?1 ORDER BY seq ASC|DESC LIMIT 1`).
3. `src/xmp_util.c` bind helpers: `xmp_bind_text(stmt, idx, s)` using `SQLITE_TRANSIENT`, `xmp_bind_blob(stmt, idx, data, len)` (`NULL`/0 for `len == 0` with `data == NULL`, else `sqlite3_bind_blob(..., SQLITE_TRANSIENT)`), and statement reset/clear wrappers.
4. `xmp_append`: require write txn; validate archive non-empty, canonical uid, `entry != NULL`, `kind` in `CHAT/GROUPCHAT`, `with_jid` non-empty, `stanza.len > 0 && stanza.data != NULL`, `body` may be `NULL`, mirror ref if present has non-empty archive and canonical uid. Read `MAX(ts)` for archive, `ts_eff = max(entry->ts, max_ts)` (using SQLite's `COALESCE(..., 0)` result). Bind insert (`kind` text `"chat"`/`"groupchat"`, body NULL or text, stanza blob, origin_archive/origin_uid NULL or text); step. If `sqlite3_changes(db) == 1`, return `stored=true, ts=ts_eff`. Otherwise step `stmt_uid_lookup` for uid; if its archive differs from the requested archive return `XMP_INVALID_ARGUMENT`; else return `stored=false, ts=stored_ts`.
5. `xmp_exists`: validate archive non-empty and uid canonical; step `stmt_exists`; set bool.
6. `xmp_bounds`: validate archive non-empty; zero out and `has=false`; run first and last statements; if either row exists, fill uid/ts from both and `has=true`.
7. Add public dispatch wrappers in `src/xmp_api.c`; point vtable entries to SQLite ops.
8. CMake: add `src/sqlite/xmp_sqlite_archive.c`, `tests/contract_archive.c`, `tests/test_contract_sqlite.c`, `tests/test_support.c`; test `xmp_contract_sqlite`.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R '^(xmp_contract_sqlite|xmp_sqlite_open)$'`
Expected: both pass.

- [ ] **Step 5: Commit**

```sh
git add include src tests CMakeLists.txt
git commit -m "implement uid generation, append, exists, and bounds"
```

---

### Task 3: Eager page queries, RSM, filters, groupchat filter

**Files:**
- Modify: `src/xmp_api.c`, `src/xmp_internal.h`, `src/sqlite/xmp_sqlite_internal.h`, `src/sqlite/xmp_sqlite.c`, `src/sqlite/xmp_sqlite_archive.c`, `tests/contract_archive.c`

**Interfaces:**
- Consumes: Task 2 archive/append helpers and prepared-statement pattern.
- Produces: `xmp_page`, `xmp_archive_page_free`.
- SQLite internals: `stmt_select_seq` (`SELECT seq FROM messages WHERE archive = ?1 AND uid = ?2`), `stmt_page_asc`, `stmt_page_desc` (see SQL below); dynamic statement prepared only when `filter_id_count > 0`.

- [ ] **Step 1: Write failing page tests**

In `tests/contract_archive.c` add:

```c
static int test_page_forward_pagination(const xmp_test_backend *b)
{
    /* append A0..A4 at ts 100..500 to "alice@x"; commit */
    xmp_archive_query q = {0}; q.limit = 2;
    /* page 1: A0,A1; complete=false; first=A0; last=A1 */
    /* page with rsm_after=A1: A2,A3; complete=false; first=A2; last=A3 */
    /* page with rsm_after=A3: A4 only; complete=true; first=last=A4 */
}

static int test_page_backward_and_last_page(const xmp_test_backend *b)
{
    /* append A0..A4; commit */
    /* limit=2, rsm_before=A4 -> items A2,A3 (ascending), complete=false */
    /* limit=2, rsm_last_page=true -> items A3,A4 (ascending), complete=false */
    /* limit=2, rsm_before=A2 -> items A0,A1 (ascending), complete=true */
}
```

Also add:
- `test_page_empty_is_complete`: no rows → `XMP_OK`, `count == 0`, `complete == true`, `has_items == false`, `first_uid[0] == '\0'`, `last_uid[0] == '\0'`; safe to `xmp_archive_page_free`.
- `test_page_filters_with_jid_and_time_range`: rows: A1 with `bob@x` ts 100, A2 with `carol@x` ts 200, A3 with `bob@x` ts 300, A4 with `bob@x` ts 400. `with_jid="bob@x"` returns A1,A3,A4; `start=200` returns A2,A3,A4; `end=300` returns A1,A2; `start=200,end=400` returns A2,A3; `with_jid="bob@x", start=300` returns A3,A4.
- `test_page_include_groupchat_and_resolution`: rows C (chat), G (`kind=GROUPCHAT`), H (chat). EXCLUDE → C,H; INCLUDE → C,G,H; NONE → C,G,H. EXCLUDE + `rsm_after=G` → H only, complete true. EXCLUDE + `filter_ids={G}` → empty, complete true (id resolved even though kind excluded). EXCLUDE + `filter_ids={G,C}` → C only.
- `test_page_unknown_ids_raise_not_found`: append A1,A2. `rsm_after=U99` → `XMP_NOT_FOUND`, `e.kind == XMP_NF_CURSOR`, `strcmp(e.id, U99)==0`, output zeroed (`count==0`, `items==NULL`, `has_items==false`). Same for `rsm_before`. `filter_after_id=U99`, `filter_before_id=U99`, and `filter_ids={A1,U99}` → `XMP_NOT_FOUND`, `e.kind == XMP_NF_FILTER`, `e.id == U99`, output zeroed/free-safe.
- `test_page_filter_ids_and_bounds`: filter_ids `{A1,A2,A3}`, filter_after=A1, filter_before=A3 → A2 only. filter_ids `{A1,A3}` → A1,A3. limit 1 with filter_ids `{A1,A2}` → A1, complete false.
- `test_page_invalid_arguments`: `limit=0`, `rsm_after=A1` + `rsm_before=A2`, `rsm_before=A2` + `rsm_last_page=true`, malformed `rsm_after="not-a-uid"` → `XMP_INVALID_ARGUMENT`, output zeroed.
- `test_page_clamps_limit_to_1000`: append 1002 rows; `limit=5000` → count 1000, complete false, first A0, last A999; `rsm_after=A999, limit=5000` → A1000,A1001, complete true.
- `test_page_preserves_binary_blob_and_null_body`: append one row with stanza bytes `{'<','m',0x00,0xff,'>'}` (len 5) and `body=NULL`; page returns count 1, `body == NULL`, `stanza.len == 5`, `memcmp(stanza.data, bytes, 5) == 0`; free the page and check it is zeroed.
- `test_page_works_in_read_txn_and_write_txn`: page sees own uncommitted append inside write txn; page works on read txn.

- [ ] **Step 2: Run tests to verify they fail**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_contract_sqlite`
Expected: compile/link failure for `xmp_page` / failed assertions in the new tests.

- [ ] **Step 3: Implement page**

1. Validation before any lookup: `tx`, archive non-empty, `q != NULL`, `q->limit >= 1`, not both `rsm_after` and `rsm_before`, not both `rsm_before` and `rsm_last_page`; any present cursor/filter id canonical. Invalid → `XMP_INVALID_ARGUMENT` with zeroed output. Limits: `lim = min(q->limit, 1000)`.
2. Eager resolution against the archive, in this order: `rsm_after` (`NotFound('cursor')`), `rsm_before` (`cursor`), `filter_after_id` (`filter`), `filter_before_id` (`filter`), then each `filter_ids[i]` in order (`filter`). Each uses `stmt_select_seq`; stop at first miss, free all scratch memory, leave `*out` zeroed, return `XMP_NOT_FOUND` with the offending uid in `e.id`. Resolution ignores all other filters and `include_groupchat`.
3. Static page SQL (prepared once, ascending and descending variants). Bind optional parameters as `NULL` when absent:
   ```sql
   SELECT uid, ts, with_jid, body, stanza FROM messages
   WHERE archive = ?1
     AND (?2 IS NULL OR with_jid = ?2)
     AND (?3 IS NULL OR ts >= ?3)
     AND (?4 IS NULL OR ts < ?4)
     AND (?5 = 0 OR kind <> 'groupchat')
     AND (?6 IS NULL OR seq > ?6)
     AND (?7 IS NULL OR seq < ?7)
     AND (?8 IS NULL OR seq > ?8)
     AND (?9 IS NULL OR seq < ?9)
   ORDER BY seq ASC|DESC LIMIT ?10
   ```
   Bindings: `?1 archive`, `?2 with_jid or NULL`, `?3 start or NULL`, `?4 end or NULL`, `?5` = 1 iff `include_groupchat == XMP_GC_EXCLUDE` else 0, `?6 filter_after seq`, `?7 filter_before seq`, `?8 rsm_after seq`, `?9 rsm_before seq`, `?10 lim + 1`. `descending = (q->rsm_before != NULL) || q->rsm_last_page`.
4. When `filter_id_count > 0`: build the same SQL with an added `AND seq IN (?,?,...)` clause using generated `?` placeholders (only placeholders are generated; all ids are bound), prepare dynamically, bind the id seqs, finalize on every exit path.
5. Step rows up to `lim + 1`. If more than `lim`, set complete false, keep only `lim`; if descending, reverse the kept rows in place. Copy each item's uid, ts, `with_jid` string, optional `body` string (`NULL` if SQL NULL), and blob (`NULL`/0 if SQL NULL; otherwise `xmp_memdup` exact `sqlite3_column_bytes`). On any allocation failure free all copied items and scratch, zero out, return `XMP_NO_MEMORY`. Fill `count`, `complete = (rows_seen <= lim)`, `has_items = count > 0`, and `first_uid`/`last_uid` from the first/last item. Always reset/clear the statement.
6. `xmp_archive_page_free` frees each item's `with_jid`, `body`, `stanza.data`, the array, zeroes the struct; safe on zero.
7. Add `xmp_page` wrapper and vtable entry; prepare statements at open in `xmp_sqlite_prepare_archive`.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R '^(xmp_contract_sqlite|xmp_sqlite_open)$'`
Expected: both pass.

- [ ] **Step 5: Commit**

```sh
git add src tests
git commit -m "implement eager archive paging with RSM and filters"
```

---

### Task 4: Redaction cascade, trim, purge

**Files:**
- Modify: `src/xmp_api.c`, `src/sqlite/xmp_sqlite_internal.h`, `src/sqlite/xmp_sqlite.c`, `src/sqlite/xmp_sqlite_archive.c`, `tests/contract_archive.c`

**Interfaces:**
- Consumes: Task 2 exists helper, Task 3 page for inspection.
- Produces: `xmp_redact`, `xmp_trim`, `xmp_purge_archive`.
- Prepared statements: `stmt_redact`, `stmt_trim_boundary`, `stmt_trim_prefix`, `stmt_delete_archive`.

- [ ] **Step 1: Write failing redaction/trim/purge tests**

Add to `tests/contract_archive.c`:

```c
static int test_redact_clears_content_keeps_row(const xmp_test_backend *b)
{
    /* open, append A with ts 100, body "secret", stanza "<message>secret</message>", commit */
    xmp_txn *tx = xmp_test_write(p); bool redacted = false; xmp_error e;
    XMP_CHECK(xmp_redact(tx, "alice@x", u_a, &redacted, &e) == XMP_OK && redacted);
    xmp_test_commit(tx);
    tx = xmp_test_read(p);
    bool ex = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", u_a, &ex, &e) == XMP_OK && ex);
    /* page all: count 1; item uid=A, ts=100, body==NULL, stanza.data==NULL, stanza.len==0 */
    /* page rsm_after=A: OK, empty complete=true */
    /* page filter_ids={A}: OK, returns A (redacted) */
    /* bounds unchanged: first=last=A, ts=100 */
}
```

Also add:
- `test_redact_unknown_returns_false`: unknown uid on empty archive → `XMP_OK`, `redacted == false`.
- `test_groupchat_turn_room_row_and_mirrors_in_one_txn`: one write transaction appends the room row R (`kind=GROUPCHAT`, `with_jid=sender@x`, blob `<message><stanza-id by="room@muc" id="R"/>hi</message>`, body `"hi"`) to `room@muc#1`, a mirror MA to `alice@x` (sender; own uid, blob containing both stanza-ids, `mirror_of={room@muc#1,R}`, `with_jid=room@muc`, `kind=GROUPCHAT`), and a mirror MB to `bob@x` (same origin rules); no row for offline `carol@x`, and only one MA row for alice's two resources. Commit. Verify: room archive count 1, `alice@x` count 1, `bob@x` count 1, `carol@x` empty complete; room and mirror items carry `with_jid=room@muc`, body `"hi"`, exact blob bytes; `MA.uid != R`, `MB.uid != R`, `MA.uid != MB.uid`. Then `redact(room@muc#1, R)` clears room, MA, and MB (proving `mirror_of` back-references) with row counts unchanged.
- `test_redact_cascades_only_from_source`: room archive `room@muc#1` row R; user archive `alice@x` mirror M1 with mirror_of `{room@muc#1, R}`, `with_jid=room@muc`, kind GROUPCHAT, blob `"mirror1"`; user archive `bob@x` mirror M2 same origin; independent row X in `bob@x`. `redact(room@muc#1, R)` → room R and both mirrors have page stanza NULL/body NULL; X unchanged. Row counts/bounds unchanged. Redact `redact(alice@x, M1)` → only M1 cleared; room R and M2 remain.
- `test_redact_after_source_trim_still_cascades`: room archive R ts 100, R2 ts 200; mirror M in `alice@x` origin `{room@muc#1,R}` body "m", blob "blob". Commit. Trim room `keep_since=150` removes R. `exists(room@muc#1,R)==false`. `redact(room@muc#1,R)` returns `XMP_OK`, `redacted == false`; R2 unchanged (body/blob still set); M page has body NULL, stanza NULL; M still exists.
- `test_trim_removes_oldest_prefix_and_invalidates_cursors`: append A ts 100, B ts 200, C ts 300, D ts 400 to `alice@x`; commit. Write trim `keep_since=300` → `deleted == 2`; bounds first C/300 last D/400; `rsm_after=A` → NotFound `cursor`; `rsm_before=B` → NotFound `cursor`; `filter_ids={B}` → NotFound `filter`; page all returns C,D. Trim `keep_since=500` → `deleted == 2`; bounds `has == false`; page empty complete true; trim again → 0.
- `test_trim_boundary_uses_stored_ts`: archive `eq@x`: A ts 100, B ts 150, C ts 150 → stored 100,150,150. `trim keep_since=150` → deleted 1 (A only); bounds first B/150 last C/150. Archive `all@x`: X ts 50, Y ts 50; `trim keep_since=51` → deleted 2, empty.
- `test_purge_archive_deletes_only_archive`: room archive two rows R1,R2 ts 100,200 and mirror M in `alice@x` origin `{room@muc#1,R1}`. Commit. Write `purge_archive(room@muc#1)` → 2; bounds room empty; page room empty complete; `exists(room@muc#1,R1)==false`; mirror M still exists with original body/blob; `redact(room@muc#1, R1)` returns false but clears M body/blob; user archive bounds/r2 intact.

- [ ] **Step 2: Run tests to verify they fail**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_contract_sqlite`
Expected: compile/link failure for `xmp_redact`, `xmp_trim`, `xmp_purge_archive`.

- [ ] **Step 3: Implement redaction, trim, purge**

1. `xmp_redact`: require write txn, non-empty archive, canonical uid. Run `UPDATE messages SET stanza = NULL, body = NULL WHERE (archive = ?1 AND uid = ?2) OR (origin_archive = ?1 AND origin_uid = ?2)` in one statement (separate binding `?1/?2` reused for both arms). Ignore affected-row count for the cascade. Run `stmt_exists` for the named `(archive, uid)` and return that as `redacted`; the UPDATE always runs even when the named row is absent.
2. `xmp_trim`: require write txn, archive non-empty. Run `SELECT MIN(seq) FROM messages WHERE archive = ?1 AND ts >= ?2`. If a row exists, run `DELETE FROM messages WHERE archive = ?1 AND seq < ?2` with boundary seq. If no row exists, run `DELETE FROM messages WHERE archive = ?1` (all rows). Return `sqlite3_changes(write_db)`.
3. `xmp_purge_archive`: require write txn, archive non-empty. `DELETE FROM messages WHERE archive = ?1`; return changes. Do not touch `origin_*` in other archives.
4. Prepare all four statements at open; add public wrappers and vtable entries. All write ops reject read tx with `XMP_INVALID_ARGUMENT` through one shared check.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build && ctest --test-dir build --output-on-failure`
Expected: all current tests pass (`xmp_scaffold`, `xmp_sqlite_open`, `xmp_contract_sqlite`).

- [ ] **Step 5: Commit**

```sh
git add src tests
git commit -m "implement redaction cascade, trim, and archive purge"
```

---

### Task 5: Room lifecycle, config, subject, sweep

**Files:**
- Modify: `src/xmp_api.c`, `src/xmp_internal.h`, `src/sqlite/xmp_sqlite_internal.h`, `src/sqlite/xmp_sqlite.c`, `CMakeLists.txt`, `tests/test_contract_sqlite.c`
- Create: `src/sqlite/xmp_sqlite_room.c`, `tests/contract_room.c`

**Interfaces:**
- Consumes: Task 1 shared helpers/savepoints, Task 2 append/bounds for retention tests.
- Produces: `xmp_room_claim`, `xmp_room_get`, `xmp_room_list`, `xmp_room_get_config`, `xmp_room_set_config`, `xmp_room_configure`, `xmp_room_set_subject`, `xmp_room_destroy`, `xmp_room_sweep_expired`; `xmp_room_free`, `xmp_room_list_free`, `xmp_room_fields_free`, `xmp_string_list_free`.
- Produces contract entry `int xmp_contract_room(const xmp_test_backend *backend)`.
- Shared SQLite helpers in `xmp_sqlite.c`: `xmp_sqlite_sp_begin(db, err)`, `xmp_sqlite_sp_commit(db, err)`, `xmp_sqlite_sp_rollback(db)` using savepoint name `xmp_op`; `xmp_sqlite_room_load(impl, tx, jid, out, found, err)`; `xmp_sqlite_room_exists(tx, jid, &exists, err)`.

- [ ] **Step 1: Write failing room lifecycle contract tests**

In `tests/contract_room.c` (runner `xmp_contract_room`; main test runner adds it after archive suite and returns nonzero if either fails):

```c
static int test_room_claim_new_and_idempotent(const xmp_test_backend *b)
{
    xmp_test_db db; xmp_persistence *p; xmp_error e; xmp_room room; bool created = false;
    XMP_CHECK(xmp_test_open(b, "room-claim", &db, &p) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    XMP_CHECK(xmp_room_claim(tx, "harfleur@chat.shakespeare.lit", "owner@x",
                             1000, 500, &room, &created, &e) == XMP_OK);
    XMP_CHECK(created && strcmp(room.jid, "harfleur@chat.shakespeare.lit") == 0);
    XMP_CHECK(strcmp(room.archive, "harfleur@chat.shakespeare.lit#1") == 0);
    XMP_CHECK(room.state == XMP_ROOM_LOCKED && room.subject == NULL);
    XMP_CHECK(!room.has_subject_changed_ts && room.created_ts == 1000);
    XMP_CHECK(room.has_config_deadline_ts && room.config_deadline_ts == 1500);
    xmp_room_free(&room);
    XMP_CHECK(xmp_room_claim(tx, "harfleur@chat.shakespeare.lit", "other@x",
                             2000, 999, &room, &created, &e) == XMP_OK);
    XMP_CHECK(!created && strcmp(room.archive, "harfleur@chat.shakespeare.lit#1") == 0);
    XMP_CHECK(room.created_ts == 1000 && room.config_deadline_ts == 1500);
    xmp_room_free(&room);
    xmp_test_commit(tx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}
```

Also add:
- `test_room_get_and_list`: `room_get` missing → `XMP_OK`, `found=false`, zeroed room. Claim A `a@muc` locked, B `b@muc` locked then activate B via `room_set_config` empty. `room_list(filter=false)` returns A,B sorted; `filter=true, LOCKED` returns A; `filter=true, ACTIVE` returns B only.
- `test_room_generations_across_destroy_and_sweep`: claim `r@muc` gen 1, append room message uid R1 to `r@muc#1`, append mirror M1 to `alice@x` with `mirror_of={r@muc#1,R1}`, body `"m1"`, blob `"mirror1"`; destroy. Claim same jid → created true, archive is `r@muc#2` (not `r@muc#1`); bounds on `r@muc#2` empty; bounds on `r@muc#1` still has R1. Append room message R2 and mirror M2 with `mirror_of={r@muc#2,R2}`; `redact(r@muc#2,R2)` clears R2 and M2, while M1 still has body `"m1"` and blob `"mirror1"` (generation-1 mirror untouched). Claim `s@muc` locked deadline 100; sweep at now 100 removes it. Claim `s@muc` → archive `s@muc#2`. Destroy then claim returns #3.
- `test_room_set_config_activates_and_replaces`: claim `r@muc` locked; `room_set_config` fields `{FORM_TYPE="http://jabber.org/protocol/muc#roomconfig", muc#roomconfig_persistentroom="1", muc#roomconfig_roomname="Harfleur"}` → returned room `state == ACTIVE`, `has_config_deadline_ts == false`, `has_subject_changed_ts == false`. `room_get_config` returns 2 fields, sorted by var, no `FORM_TYPE`, exact values. Empty config on fresh room returns count 0.
- `test_room_configure_replaces_active_sheet`: after activation with fields `{a="1", b="2"}`, `room_configure` with `{b="3", c="4"}` → `get_config` has b="3", c="4", no a; room state ACTIVE, no deadline, created_ts unchanged. Config getter on active and locked both work.
- `test_room_set_config_invalid_fields_leave_room_locked`:
  ```c
  xmp_room_field dup[] = { {"name","A"}, {"name","B"} };
  XMP_CHECK(xmp_room_set_config(tx, "r@muc", dup, 2, &room, &e) == XMP_INVALID_ARGUMENT);
  /* room_get: still LOCKED, deadline unchanged; room_get_config: count 0 */
  ```
  Also `XMP_CHECK(xmp_room_set_config(tx, "missing@muc", NULL, 0, &room, &e) == XMP_NOT_FOUND && e.kind == XMP_NF_ROOM)`; active room `room_set_config` → `XMP_WRONG_STATE` and old config preserved; `fields == NULL, field_count == 1` → `XMP_INVALID_ARGUMENT`; empty var → `XMP_INVALID_ARGUMENT`.
- `test_room_configure_invalid_fields_keep_old_sheet`: active room with `{a="1"}`; `room_configure` with duplicate vars → `XMP_INVALID_ARGUMENT`; get_config still `{a="1"}`, state ACTIVE. `room_configure` on locked → `XMP_WRONG_STATE`; on missing → `XMP_NOT_FOUND` (`room`). `room_set_config` on active → `XMP_WRONG_STATE`.
- `test_room_set_subject`: missing → `XMP_NOT_FOUND` `room`; claim locked, set `"hello"` now 500 → `XMP_OK`, `changed=true`; room_get subject `"hello"`, `has_subject_changed_ts`, `subject_changed_ts == 500`; set `"hello"` now 600 → `XMP_OK`, `changed=false`, `subject_changed_ts == 600`; set `"new"` now 700 → changed true, ts 700. Also allowed after `room_set_config` activates.
- `test_room_destroy_missing_and_keeps_messages`: destroy missing → `XMP_OK`, destroyed false. Claim `r@muc`, append uid M to `r@muc#1`, destroy → destroyed true, `room_get` found false, `room_get_config` NotFound room; bounds `r@muc#1` still has M; claim `r@muc` → `#2`.
- `test_room_sweep_expired_only_locked_past_deadline`: claim `a@muc` now 0 timeout 100 (deadline 100), `b@muc` now 0 timeout 200 (deadline 200), `c@muc` now 0 timeout 100 then activate via `room_set_config`. Commit. Write sweep now 100 → removed `["a@muc"]`; `room_get b` still found locked; `room_get c` found active; `room_get a` absent. Sweep now 100 again → removed empty. Sweep now 200 → `["b@muc"]`. Claim `a@muc` → `a@muc#2`; claim `b@muc` → `b@muc#2`.

- [ ] **Step 2: Run tests to verify they fail**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_contract_sqlite`
Expected: compile/link failure for room functions or failed test.

- [ ] **Step 3: Implement room lifecycle/config/subject/sweep**

1. Add savepoint helpers in `xmp_sqlite.c`: `SAVEPOINT xmp_op`, `RELEASE SAVEPOINT xmp_op`, `ROLLBACK TO SAVEPOINT xmp_op; RELEASE SAVEPOINT xmp_op`. Every multi-statement write below wraps its mutations in this savepoint and rolls back on any error before returning (read-only prechecks happen before the savepoint).
2. Prepared statements (all fixed SQL at open): room insert-if-absent, high-water select, ledger upsert, owner affiliation insert, room select by jid, room list (all / by state), room state select, config delete/insert/list, subject select old/update, expire list, expire delete. Room row select columns: `jid, generation, state, subject, subject_changed_ts, created_ts, config_deadline_ts`; adapter builds `archive = jid || "#" || generation` in C with `snprintf("%s#%lld")`.
3. `xmp_room_claim`: validate non-empty jid/owner, `timeout_ms >= 0`, `timeout_ms <= INT64_MAX - now`. Savepoint. `SELECT generation FROM room_generations WHERE jid=?` → `next = prev ? prev + 1 : 1` (reject overflow as `XMP_INVALID_ARGUMENT`). `INSERT INTO rooms (jid, generation, state, created_ts, config_deadline_ts) VALUES (?1, ?2, 'locked', ?3, ?4) ON CONFLICT(jid) DO NOTHING`; `created = changes == 1`. If created: upsert `room_generations (jid, generation)` to `next` (`ON CONFLICT(jid) DO UPDATE SET generation=excluded.generation`), insert owner affiliation `(jid, owner, 'owner', NULL)`. Load room with room select (existing or just-inserted) inside the savepoint; release; return `out` and `created`. Existing room returns unchanged fields and ignores new owner/timeout.
4. `xmp_room_get`: validate jid; select room; if absent zero output, `found=false`, `XMP_OK`. `xmp_room_list`: optional state filter; `ORDER BY jid`; allocate array and each room.
5. `xmp_room_get_config`: validate jid; check room exists else `XMP_NOT_FOUND('room', jid)`; `SELECT var, value FROM room_config WHERE room=? ORDER BY var`; allocate fields.
6. Config field validation helper shared by set/configure: if `field_count > 0 && fields == NULL` invalid; each `var` non-null/non-empty, `value` non-null; skip `var == "FORM_TYPE"`; among remaining, duplicate `var` → `XMP_INVALID_ARGUMENT`. All validation before any SQL mutation.
7. `xmp_room_set_config`: validate fields, require write txn. Select state; absent → NotFound room; `ACTIVE` → WrongState. Savepoint: `UPDATE rooms SET state='active', config_deadline_ts=NULL WHERE jid=? AND state='locked'` (if changes != 1 return WrongState/NotFound appropriately after rollback); `DELETE FROM room_config WHERE room=?`; insert each non-`FORM_TYPE` field (empty values stored verbatim). Load room, release.
8. `xmp_room_configure`: validate fields, require write txn. Select state; absent → NotFound room; `LOCKED` → WrongState. Savepoint: delete config, insert non-`FORM_TYPE` fields (replace whole sheet), do not touch `rooms`; load room, release.
9. `xmp_room_set_subject`: validate non-null subject, non-empty jid; require write txn. Select old subject + room existence (absent → NotFound room); compute `changed = old_is_null || strcmp(old, subject) != 0`; `UPDATE rooms SET subject=?2, subject_changed_ts=?3 WHERE jid=?1`; output changed.
10. `xmp_room_destroy`: require write txn, non-empty jid; `DELETE FROM rooms WHERE jid=?`; `destroyed = changes > 0`. Rely on `foreign_keys=ON` for config/affiliations/roles cascade; never touch `messages` or `room_generations`.
11. `xmp_room_sweep_expired`: require write txn; savepoint; select `jid` from `rooms WHERE state='locked' AND config_deadline_ts IS NOT NULL AND config_deadline_ts <= ?1 ORDER BY jid`; for each, run `DELETE FROM rooms WHERE jid=?1 AND state='locked' AND config_deadline_ts IS NOT NULL AND config_deadline_ts <= ?2`; if changes == 1, copy jid to output list. Release. On error rollback and free partial list.
12. Wire public wrappers/vtable; add `src/sqlite/xmp_sqlite_room.c`, `tests/contract_room.c` to build; `test_contract_sqlite.c` calls both `xmp_contract_archive` and `xmp_contract_room`.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build && ctest --test-dir build --output-on-failure`
Expected: all tests pass.

- [ ] **Step 5: Commit**

```sh
git add src tests CMakeLists.txt
git commit -m "implement room lifecycle, configuration, subject, and expiry sweep"
```

---

### Task 6: Affiliations, roles, cascade, concurrent claim

**Files:**
- Modify: `src/xmp_api.c`, `src/xmp_internal.h`, `src/sqlite/xmp_sqlite_internal.h`, `src/sqlite/xmp_sqlite.c`, `src/sqlite/xmp_sqlite_room.c`, `tests/contract_room.c`, `tests/test_support.h`, `tests/test_support.c`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 5 room helpers, savepoints, and `xmp_test_backend`.
- Produces: `xmp_room_affiliation`, `xmp_room_set_affiliation`, `xmp_room_list_affiliations`, `xmp_room_role`, `xmp_room_set_role`, `xmp_room_list_roles`; `xmp_affiliation_list_free`, `xmp_role_list_free`; test helper `int xmp_test_run_two_threads(xmp_test_thread_fn a, void *a_arg, xmp_test_thread_fn b, void *b_arg)` that starts both threads at the same barrier and joins both.

- [ ] **Step 1: Write failing affiliation/role/concurrency tests**

Add to `tests/contract_room.c`:

```c
static int test_affiliations_set_get_list_and_nick_rules(const xmp_test_backend *b)
{
    /* claim "r@muc" owner "owner@x"; commit */
    xmp_txn *tx = xmp_test_write(p); xmp_affiliation aff; xmp_error e;
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "owner@x", &aff, &e) == XMP_OK && aff == XMP_AFF_OWNER);
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "nobody@x", &aff, &e) == XMP_OK && aff == XMP_AFF_NONE);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER, XMP_NICK_KEEP, NULL, &e) == XMP_OK);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_MEMBER, XMP_NICK_SET, "Bobby", &e) == XMP_OK);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_ADMIN, XMP_NICK_KEEP, NULL, &e) == XMP_OK);
    /* list: bob ADMIN "Bobby", owner OWNER NULL (sorted by jid) */
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_OUTCAST, XMP_NICK_SET, "Ignored", &e) == XMP_OK);
    /* room_affiliation bob == OUTCAST; list bob reserved_nick == NULL */
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_NONE, XMP_NICK_KEEP, NULL, &e) == XMP_OK);
    XMP_CHECK(xmp_room_affiliation(tx, "r@muc", "bob@x", &aff, &e) == XMP_OK && aff == XMP_AFF_NONE);
    XMP_CHECK(xmp_room_set_affiliation(tx, "r@muc", "bob@x", XMP_AFF_NONE, XMP_NICK_KEEP, NULL, &e) == XMP_OK);
    /* missing room -> NOT_FOUND kind ROOM; SET with NULL nick -> INVALID_ARGUMENT */
}
```

Also add:
- `test_roles_set_get_list`: claim room; `room_role` for unknown → `XMP_OK`, `XMP_ROLE_NONE`; set `mod@x` MODERATOR, `vis@x` VISITOR; list sorted; change `mod@x` to PARTICIPANT; set `mod@x` NONE deletes; set NONE again OK; missing room → `XMP_NOT_FOUND` `room`; invalid role enum → `XMP_INVALID_ARGUMENT`; invalid affiliation enum / invalid nick action → `XMP_INVALID_ARGUMENT`.
- `test_room_destroy_cascades_config_affiliations_roles`: claim `r@muc`, set config `{a="1"}`, add affiliation `bob@x` MEMBER nick `"B"`, roles `mod@x` MODERATOR. Commit. Write destroy → true. `room_get` absent; `room_get_config` NotFound; re-claim `r@muc` → archive `r@muc#2`, state locked; `room_get_config` count 0; affiliations count 1 and only `owner@x` OWNER; roles count 0.
- `test_concurrent_room_claim_creates_once`: shared `xmp_persistence *p`; two `claim_arg` structs with owners `"owner1@x"`, `"owner2@x"`, same jid `"racer@muc"`, same now 1000/timeout 100; run two thread functions via `xmp_test_run_two_threads`; each thread does `xmp_write_begin`, `xmp_room_claim`, copies `created` and `archive`, commits. After join: both statuses `XMP_OK`, exactly one `created == true`, both archives `"racer@muc#1"`; read txn: `room_list` count 1; `room_list_affiliations` count 1, affiliation OWNER, jid equals the winner's owner.

- [ ] **Step 2: Run tests to verify they fail**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_contract_sqlite`
Expected: compile/link failure for affiliation/role functions or failed concurrency assertions.

- [ ] **Step 3: Implement affiliations, roles, and threads**

1. Prepared statements: affiliation select, delete, upsert, list; role select, delete, upsert, list. Affiliation list SQL `SELECT jid, affiliation, reserved_nick FROM room_affiliations WHERE room=? ORDER BY jid`; roles `ORDER BY jid`.
2. `xmp_room_affiliation`: validate non-empty jid/bare; select; no row → `XMP_AFF_NONE`; no room-existence check.
3. `xmp_room_set_affiliation`: validate enums (`aff <= XMP_AFF_OUTCAST`, `nick_action <= XMP_NICK_SET`; `XMP_NICK_SET` requires non-null nick); require write txn; check room exists else `XMP_NOT_FOUND('room', jid)`. If `aff == XMP_AFF_NONE`: delete `(room,bare)` and return OK (idempotent). Else read current reserved nick (if any); compute new nick: `OUTCAST` → NULL; else `KEEP` → existing nick or NULL; `CLEAR` → NULL; `SET` → provided nick. Upsert `(room, bare, affiliation_text, new_nick)` using `ON CONFLICT(room,jid) DO UPDATE SET affiliation=excluded.affiliation, reserved_nick=excluded.reserved_nick`. Map affiliation enum to `"owner"|"admin"|"member"|"outcast"`.
4. `xmp_room_list_affiliations`: validate jid; select ordered; allocate entries with nullable nick; no room-existence error.
5. `xmp_room_role`: like affiliation select, return `XMP_ROLE_NONE` when no row. `xmp_room_set_role`: validate role enum; require write txn; room must exist else NotFound room; `NONE` deletes, otherwise upsert text `"moderator"|"participant"|"visitor"`. `xmp_room_list_roles` ordered by jid.
6. `tests/test_support.c`: implement `xmp_test_run_two_threads` with `CreateEvent`/`CreateThread`/`WaitForMultipleObjects` on `_WIN32`, and `pthread_create` plus a mutex/cond start barrier on POSIX. Return 0 only if both threads were created/joined. In CMake, link `Threads::Threads` to tests on non-Windows (already required).
7. Add public wrappers/vtable entries; CMake recompiles `test_support.c` into test targets that use it.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build && ctest --test-dir build --output-on-failure`
Expected: all tests pass, including repeated runs of `xmp_contract_sqlite` (concurrency test is deterministic by outcome, not timing).

- [ ] **Step 5: Commit**

```sh
git add src tests CMakeLists.txt
git commit -m "implement room affiliations, roles, cascade, and concurrent claim test"
```

---

### Task 7: Administration: orphan list, orphan delete, graft

**Files:**
- Modify: `src/xmp_api.c`, `src/xmp_internal.h`, `src/sqlite/xmp_sqlite_internal.h`, `src/sqlite/xmp_sqlite.c`, `CMakeLists.txt`, `tests/test_contract_sqlite.c`
- Create: `src/sqlite/xmp_sqlite_admin.c`, `tests/contract_admin.c`

**Interfaces:**
- Consumes: Tasks 2–6 archive and room operations.
- Produces: `xmp_orphan_list`, `xmp_orphan_delete`, `xmp_room_graft`; `xmp_orphan_list_free`, `xmp_graft_result_free`; `int xmp_contract_admin(const xmp_test_backend *backend)`.

- [ ] **Step 1: Write failing admin contract tests**

Add `tests/contract_admin.c`:

```c
static int test_orphan_list_lifecycle_and_filters(const xmp_test_backend *b)
{
    /* fresh DB: orphan_list -> OK, count 0 */
    /* claim "r@muc" -> #1; append uid A,B ts 100,200 to "r@muc#1"; commit */
    /* write destroy "r@muc"; commit */
    /* read orphan_list -> count 1: room="r@muc", generation=1,
       archive="r@muc#1", messages=2, first_ts=100, last_ts=200 */
    /* claim "r@muc" -> #2 (empty); orphan_list still count 1 */
    /* append uid C ts 300 to "r@muc#2"; orphan_list still only gen 1 */
    /* claim "empty@muc" locked; sweep at its deadline; no messages;
       orphan_list still count 1; fresh claim "empty@muc" -> #2 */
    /* destroy "r@muc" at gen 2 -> orphan_list count 2 sorted:
       ("r@muc",1) then ("r@muc",2) */
}
```

Also add:
- `test_orphan_delete_guards_and_preserves_mirrors`: claim `r@muc` #1, append R1,R2 ts 100,200 (uids A,B) to `r@muc#1`; append mirror M in `alice@x` with mirror_of `{r@muc#1, A}`, body `"m"`, blob `"mirror"`; destroy; claim `r@muc` #2 (live). Write `orphan_delete("r@muc", 1)` → deleted 2; bounds `r@muc#1` empty; `exists("r@muc#1", A)==false`; `rsm_after=A` on `r@muc#1` → NotFound cursor; user mirror still exists with stanza `"mirror"` and body `"m"`; `redact("r@muc#1", A)` → OK, redacted false, mirror body/stanza now NULL. Second delete gen 1 → deleted 0. Delete live gen 2 → `XMP_WRONG_STATE`. Delete generation 3 (> high-water) → `XMP_NOT_FOUND`, `e.kind == XMP_NF_ARCHIVE`, `e.id == "r@muc#3"`; delete never-claimed `z@muc` gen 1 → NotFound archive `z@muc#1`. Destroy live gen 2, claim → `r@muc#3` (ledger unchanged). Orphan list no longer contains gen 1.
- `test_room_graft_merges_in_order_and_repoints_mirrors`: claim `r@muc` #1; append A ts 100, B ts 200 blobs `"blobA"`,`"blobB"` to `r@muc#1`; append mirror M in `alice@x` origin `{r@muc#1, A}` blob `"mirrorA"` body `"mA"`; destroy; claim `r@muc` #2; append C ts 300 blob `"blobC"` to `r@muc#2`; commit. Write `room_graft("r@muc", 1)` → OK, `target == "r@muc#2"`, `moved == 2`, `mirrors == 1`. Read page `r@muc#2` limit 10 → order A,B,C, ts 100,200,300, exact stanza bytes; bounds first A/100 last C/300; `rsm_after=A` → B,C; bounds `r@muc#1` empty; orphan_list count 0; second graft gen 1 → OK, moved 0, mirrors 0, target `r@muc#2`. Mirror row's origin now target: `redact("r@muc#2", A)` → redacted true; mirror page body/stanza NULL; room source A redacted, B/C untouched. Room state, config, affiliations, roles unchanged (capture before/after).
- `test_room_graft_guards_and_empty_orphan`: no live room (`claim` then `destroy`) + graft gen 1 → `XMP_NOT_FOUND` kind ROOM id `"r@muc"`; live gen 2 + graft gen 2 → `XMP_WRONG_STATE`; live gen 2 + graft gen 9 (> high-water) → `XMP_NOT_FOUND` kind ARCHIVE id `"r@muc#9"`; never-claimed room → NotFound archive. Create empty orphan gen 1 (claim, destroy, claim #2), append live C, graft gen1 → OK, moved 0, mirrors 0; live archive still C only.
- `test_room_graft_preserves_non_monotonic_timestamps`: claim `r@muc` #1; append O uid `O` ts 2000 to `r@muc#1`; destroy; claim `r@muc` #2; append N uid `N` ts 1000 to `r@muc#2` (stored 1000); commit. Graft gen 1 inside write txn. Read: page limit 10 → order O,N with stored ts 2000,1000; bounds first_ts==2000, last_ts==1000, first_uid==O, last_uid==N. `page start=1500` → returns O only. In a new write txn append P uid `P` ts 1200 to `r@muc#2` → result stored true, ts 2000; commit; page → order O,N,P with ts 2000,1000,2000. `orphan_list` empty.

- [ ] **Step 2: Run tests to verify they fail**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_contract_sqlite`
Expected: compile/link failure for admin functions.

- [ ] **Step 3: Implement administration**

1. `xmp_orphan_list`: read-only (works in read or write txn); step this exact query, reading `room, generation, messages, first_ts, last_ts` and forming `archive` as `<room>#<generation>`:
   ```sql
   WITH RECURSIVE issued(jid, gen, hi) AS (
     SELECT jid, 1, generation FROM room_generations
     UNION ALL
     SELECT jid, gen + 1, hi FROM issued WHERE gen < hi
   )
   SELECT i.jid, i.gen, COUNT(m.seq),
          (SELECT ts FROM messages WHERE archive = i.jid || '#' || i.gen
            ORDER BY seq ASC LIMIT 1),
          (SELECT ts FROM messages WHERE archive = i.jid || '#' || i.gen
            ORDER BY seq DESC LIMIT 1)
   FROM issued i
   LEFT JOIN rooms r ON r.jid = i.jid
   JOIN messages m ON m.archive = i.jid || '#' || i.gen
   WHERE i.gen <> COALESCE(r.generation, 0)
   GROUP BY i.jid, i.gen
   ORDER BY i.jid, i.gen
   ```
   Allocate `room`, `archive`, numeric fields; count 0 on empty ledger.
2. Shared guard helper for admin ops: if `generation < 1`, or no ledger row for `room`, or `generation > ledger.generation`, return `XMP_NOT_FOUND` with `kind=ARCHIVE` and `e.id = "<room>#<generation>"`. Format the id with `snprintf("%s#%lld")`.
3. `xmp_orphan_delete`: require write txn, non-empty room; run guard. Check live room: `SELECT 1 FROM rooms WHERE jid=? AND generation=?`; if found → `XMP_WRONG_STATE`. `DELETE FROM messages WHERE archive=?1` with `<room>#<generation>`; return changes. Savepoint not required (single statement after guards in same serialized writer transaction).
4. `xmp_room_graft`: require write txn, non-empty room; run guard (archive NotFound first). `SELECT generation FROM rooms WHERE jid=?`; absent → `XMP_NOT_FOUND('room', room)`. If live generation equals `generation` → `XMP_WRONG_STATE`. Build `old` and `target` strings. Savepoint: `UPDATE messages SET archive=?1 WHERE archive=?2` → `moved = changes`; `UPDATE messages SET origin_archive=?1 WHERE origin_archive=?2` → `mirrors = changes`. Never update `ts`. Load `target` copy, release. On error rollback.
5. Add public wrappers/vtable entries; add `src/sqlite/xmp_sqlite_admin.c` and `tests/contract_admin.c` to build; `test_contract_sqlite.c` runs archive, room, and admin suites and returns nonzero if any fails.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build && ctest --test-dir build --output-on-failure`
Expected: all tests pass.

- [ ] **Step 5: Commit**

```sh
git add src tests CMakeLists.txt
git commit -m "implement orphan administration and room graft"
```

---

### Task 8: Crash recovery and process lock verification

**Files:**
- Create: `tests/helpers/crash_writer.c`, `tests/helpers/lock_probe.c`, `tests/test_sqlite_helpers.c`
- Modify: `CMakeLists.txt`, `src/sqlite/xmp_sqlite.c` (only if gaps found; code should already satisfy these tests)

**Interfaces:**
- Consumes: Task 1 lock/open, Task 2 append/bounds, Task 4 trim (for setup if needed), `xmp_test_system`.
- Produces helper executables `xmp_crash_writer <db>` and `xmp_lock_probe <db> locked|free`; CTest test `xmp_sqlite_helpers`.

- [ ] **Step 1: Write failing helper tests**

`tests/helpers/crash_writer.c`:

```c
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    xmp_persistence *p = NULL; xmp_error e; xmp_txn *tx; xmp_append_result r;
    char u1[XMP_UID_BUF], u2[XMP_UID_BUF]; xmp_test_uid(u1, 1); xmp_test_uid(u2, 2);
    if (xmp_sqlite_open(argv[1], &p, &e) != XMP_OK) return 3;
    xmp_new_message m = xmp_test_msg("bob@x", 1000, "<message>committed</message>", "committed");
    if (xmp_write_begin(p, &tx, &e) != XMP_OK) return 4;
    if (xmp_append(tx, "alice@x", u1, &m, &r, &e) != XMP_OK) return 5;
    if (xmp_commit(tx, &e) != XMP_OK) return 6;
    m.ts = 2000;
    m.stanza.data = (const uint8_t *)"<message>uncommitted</message>";
    m.stanza.len = strlen((const char *)m.stanza.data);
    m.body = "uncommitted";
    if (xmp_write_begin(p, &tx, &e) != XMP_OK) return 7;
    if (xmp_append(tx, "alice@x", u2, &m, &r, &e) != XMP_OK) return 8;
    _exit(0); /* hard exit with open uncommitted write txn */
}
```

`tests/helpers/lock_probe.c`: `argc == 3`; call `xmp_sqlite_open(path, &p, &e)`. If mode `locked`: return 0 iff status is `XMP_UNAVAILABLE` (and `p == NULL`), else 1. If mode `free`: return 0 iff status is `XMP_OK` (then close), else 1. Other args/status → 2.

`tests/test_sqlite_helpers.c`:

```c
static int test_crash_recovery_preserves_committed_only(void)
{
    xmp_test_db db; xmp_persistence *p; xmp_error e;
    XMP_CHECK(xmp_test_db_path(&db, "crash") == 0);
    XMP_CHECK(xmp_test_system(helper_cmd("xmp_crash_writer", db.path)) == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);
    xmp_archive_bounds bd; bool has = false; bool ex = true; xmp_archive_page page;
    char u1[XMP_UID_BUF], u2[XMP_UID_BUF]; xmp_test_uid(u1, 1); xmp_test_uid(u2, 2);
    XMP_CHECK(xmp_bounds(tx, "alice@x", &bd, &has, &e) == XMP_OK && has);
    XMP_CHECK(strcmp(bd.first_uid, u1) == 0 && strcmp(bd.last_uid, u1) == 0 &&
              bd.first_ts == 1000 && bd.last_ts == 1000);
    XMP_CHECK(xmp_exists(tx, "alice@x", u2, &ex, &e) == XMP_OK && !ex);
    xmp_archive_query q = {0}; q.limit = 10;
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &page, &e) == XMP_OK);
    XMP_CHECK(page.count == 1 && page.complete && page.items[0].stanza.data != NULL);
    xmp_archive_page_free(&page);
    xmp_test_commit(tx);
    /* write append uid3 ts 3000 and commit -> OK */
    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_process_lock_rejects_second_process(void)
{
    xmp_test_db db; xmp_persistence *p; xmp_error e;
    XMP_CHECK(xmp_test_db_path(&db, "proc-lock") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    XMP_CHECK(xmp_test_system(helper_cmd2("xmp_lock_probe", "locked", db.path)) == 0);
    xmp_close(p);
    XMP_CHECK(xmp_test_system(helper_cmd2("xmp_lock_probe", "free", db.path)) == 0);
    xmp_test_db_cleanup(&db);
    return 0;
}
```

Also add `test_open_rejects_corrupt_database` (write `"not a sqlite database"` to fresh path; `xmp_sqlite_open` returns `XMP_UNAVAILABLE`, `out == NULL`; cleanup) and `test_reopen_preserves_rows_and_version` (append+commit, close, reopen same path; bounds still returns row; close; cleanup).

- [ ] **Step 2: Run tests to verify they fail**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_sqlite_helpers`
Expected: build/target missing or failures in crash/lock checks.

- [ ] **Step 3: Implement helpers and close any gap**

1. Add helper targets `xmp_crash_writer` and `xmp_lock_probe` (link `xmpp_persistence` and `tests/test_support.c`; add `tests/` to their private include dirs and define `XMP_TEST_TMP_DIR` for them too). On `_WIN32` call `_exit(0)` (`<process.h>`), elsewhere `_exit(0)` (`<unistd.h>`).
2. Add `test_sqlite_helpers.c` with compile definition `XMP_TEST_HELPER_DIR="${CMAKE_CURRENT_BINARY_DIR}"`; `helper_cmd` builds `"<dir>/<name><.exe on Windows>" "<db>"`; `helper_cmd2` inserts the mode argument. `xmp_test_system` normalizes POSIX wait status (`WIFEXITED`/`WEXITSTATUS`), returns raw exit code on Windows.
3. Verify open runs debug `PRAGMA integrity_check` and releases the lock on every failure path; if tests expose a gap, fix `src/sqlite/xmp_sqlite.c` (do not add retries to `SQLITE_BUSY`; map to `XMP_UNAVAILABLE`).
4. Register `add_test(NAME xmp_sqlite_helpers ...)`; `add_dependencies(test_sqlite_helpers xmp_crash_writer xmp_lock_probe)`.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_sqlite_helpers`
Expected: `xmp_sqlite_helpers` passes.

- [ ] **Step 5: Commit**

```sh
git add tests CMakeLists.txt src
git commit -m "add crash recovery and cross-process lock tests"
```

---

### Task 9: Swap-in adapter check with text order keys

**Files:**
- Create: `src/sqlite/migrations/0001_init_text_order.sql`, `tests/test_alt_contract.c`
- Modify: `src/sqlite/xmp_sqlite_internal.h`, `src/sqlite/xmp_sqlite.c`, `src/sqlite/xmp_sqlite_archive.c`, `CMakeLists.txt`
- Unchanged (must stay byte-identical): `tests/contract_archive.c`, `tests/contract_room.c`, `tests/contract_admin.c`, `tests/contract.h`

**Interfaces:**
- Consumes: all public operations and Task 2–7 contract suite.
- Produces: internal `xmp_sqlite_open_variant(path, order_kind, out, err)` and test CTest target `xmp_alt_contract`.
- Internal order abstraction in `src/sqlite/xmp_sqlite_internal.h`:
  ```c
  typedef enum { XMP_SQLITE_ORDER_INT = 0, XMP_SQLITE_ORDER_TEXT = 1 } xmp_sqlite_order_kind;
  typedef struct { int64_t integer; char text[21]; } xmp_order_key;
  void xmp_sqlite_bind_order(sqlite3_stmt *st, int idx, const xmp_order_key *key, xmp_sqlite_order_kind kind);
  void xmp_sqlite_bind_order_or_null(sqlite3_stmt *st, int idx, bool has, const xmp_order_key *key, xmp_sqlite_order_kind kind);
  void xmp_sqlite_column_order(sqlite3_stmt *st, int col, xmp_sqlite_order_kind kind, xmp_order_key *out);
  xmp_status xmp_sqlite_alloc_order(xmp_sqlite_impl *impl, xmp_order_key *out, xmp_error *err);
  ```

- [ ] **Step 1: Write failing alt-adapter test**

`src/sqlite/migrations/0001_init_text_order.sql`:

```sql
CREATE TABLE order_clock (
  id       INTEGER PRIMARY KEY CHECK (id = 1),
  next_seq INTEGER NOT NULL
);
INSERT INTO order_clock (id, next_seq) VALUES (1, 1);

CREATE TABLE messages (
  seq      TEXT PRIMARY KEY NOT NULL CHECK (length(seq) = 20),
  uid      TEXT NOT NULL UNIQUE CHECK (length(uid) = 36),
  archive  TEXT NOT NULL,
  ts       INTEGER NOT NULL,
  with_jid TEXT NOT NULL,
  kind     TEXT NOT NULL DEFAULT 'chat' CHECK (kind IN ('chat','groupchat')),
  body     TEXT,
  stanza   BLOB,
  origin_archive TEXT,
  origin_uid     TEXT,
  CHECK ((origin_archive IS NULL) = (origin_uid IS NULL))
);
CREATE INDEX ix_messages_archive_seq  ON messages (archive, seq);
CREATE INDEX ix_messages_archive_ts   ON messages (archive, ts);
CREATE INDEX ix_messages_archive_with ON messages (archive, with_jid, seq);
CREATE INDEX ix_messages_archive_kind ON messages (archive, kind, seq);
CREATE INDEX ix_messages_origin       ON messages (origin_archive, origin_uid) WHERE origin_uid IS NOT NULL;
CREATE TRIGGER trg_messages_ts_monotonic
BEFORE INSERT ON messages
FOR EACH ROW
WHEN NEW.ts < (SELECT COALESCE(MAX(ts), 0) FROM messages WHERE archive = NEW.archive)
BEGIN
  SELECT RAISE(ABORT, 'ts must be non-decreasing per archive');
END;
```

`tests/test_alt_contract.c`:

```c
#include "sqlite/xmp_sqlite_internal.h"
#include "contract.h"
#include "test_support.h"

static xmp_status alt_open(const char *path, xmp_persistence **out, xmp_error *err)
{
    return xmp_sqlite_open_variant(path, XMP_SQLITE_ORDER_TEXT, out, err);
}

int main(void)
{
    xmp_test_backend backend = { "sqlite-text-order", alt_open };
    int failures = 0;
    failures += xmp_contract_archive(&backend);
    failures += xmp_contract_room(&backend);
    failures += xmp_contract_admin(&backend);
    if (alt_text_order_schema_check() != 0) failures++;
    return failures == 0 ? 0 : 1;
}
```

`alt_text_order_schema_check` (in the same file, using raw `sqlite3_open`): opens a fresh DB through `alt_open`, queries `SELECT type FROM pragma_table_info('messages') WHERE name='seq'` → `"TEXT"`; appends 3 rows through the API and commits; raw `SELECT seq FROM messages` → each `strlen == 20`, all digits, strictly ascending; closes/cleans.

- [ ] **Step 2: Run test to verify it fails**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R xmp_alt_contract`
Expected: build failure because `xmp_sqlite_open_variant` and the text-order schema path do not exist.

- [ ] **Step 3: Parameterize internal order keys**

1. Add `order_kind` to `xmp_sqlite_impl`; `xmp_sqlite_open` calls `xmp_sqlite_open_variant(path, XMP_SQLITE_ORDER_INT, out, err)`. Migration selection: `INT` uses `"0001_init"`, `TEXT` uses `"0001_init_text_order"`; both set `user_version=1`. Locking, pragmas, read connections, integrity check, and close are unchanged.
2. Bind/read helpers: for `INT`, `bind_int64` / `bind_null`, `column_int64`, `column_order.integer`; for `TEXT`, `bind_text` (`SQLITE_TRANSIENT`) / `bind_null`, `column_text` copied into `text`, `column_order.text`. `xmp_sqlite_alloc_order`: for `INT` returns `XMP_OK` (unused); for `TEXT`, inside the caller's write transaction, step `SELECT next_seq FROM order_clock WHERE id=1`, format `snprintf(out->text, sizeof out->text, "%020lld", (long long)next_seq)`, run `UPDATE order_clock SET next_seq = next_seq + 1 WHERE id=1` (gaps from duplicate-uid inserts are permitted; never decrement).
3. `xmp_sqlite.c` prepared statements: prepare integer insert SQL when `INT`; for `TEXT` prepare insert SQL with leading `seq` column and 10 parameters. Keep all other fixed statements shared, with order parameters bound through the helpers (`stmt_select_seq` column read via `xmp_sqlite_column_order`).
4. `xmp_sqlite_archive.c`: change resolved seq storage from `int64_t` to `xmp_order_key`. `append`: allocate key; for `TEXT`, bind key at `?1` and bind the remaining nine values at `?2..?10`; for `INT`, omit seq and bind at `?1..?9`. `page`: bind `filter_after`, `filter_before`, `rsm_after`, `rsm_before`, and `IN` list values with order helpers. `trim`: boundary read via column helper; delete-prefix binds boundary key; all-delete path unchanged.
5. Leave `src/sqlite/xmp_sqlite_room.c` and `xmp_sqlite_admin.c` SQL unchanged; graft preserves the key because it only updates `archive`/`origin_archive`.
6. CMake: add `test_alt_contract` (`tests/test_alt_contract.c`, `tests/contract_archive.c`, `tests/contract_room.c`, `tests/contract_admin.c`, `tests/test_support.c`; private include `src/`; link `xmpp_persistence` and `xmp_sqlite3`; link `Threads::Threads` on non-Windows). Do not edit contract test files.

- [ ] **Step 4: Run both contract suites**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R '^(xmp_contract_sqlite|xmp_alt_contract)$'`
Expected: both pass; `git diff -- tests/contract_*.c tests/contract.h` shows no changes.

- [ ] **Step 5: Commit**

```sh
git add src tests CMakeLists.txt
git commit -m "add text-order adapter variant and run unchanged contract suite"
```

---

### Task 10: Documentation and final verification

**Files:**
- Modify: `README.md`

**Interfaces:**
- Consumes: complete implementation and all tests.
- Produces: final user-facing README covering build, use, SQLite adapter guarantees, and limits.

- [ ] **Step 1: Update README**

Replace the scaffold status with implemented status. Include:

- Purpose and link to `docs/xmpp-persistence-spec.md`.
- Build commands (`cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`, `cmake --build build`, `ctest --test-dir build --output-on-failure`) and options.
- Vendored SQLite 3.55.0 provenance and `third_party/sqlite/ORIGIN.txt`.
- Short C usage sketch using `xmp_sqlite_open`, `xmp_write_begin`, `xmp_append`, `xmp_commit`, `xmp_room_claim`, `xmp_page`, with a note that callers must commit before emitting/acking and must not hold a write txn across network I/O.
- SQLite adapter guarantees: WAL, `synchronous=FULL` (why: D7), `foreign_keys=ON`, `busy_timeout=5000`, single process via `<path>.lock`, `user_version=1` and refusal of newer schemas, debug `integrity_check`, no `SQLITE_BUSY` retry loop beyond SQLite's timeout.
- Limits: no automatic retention timer; room messages survive room destruction as orphans until admin deletion/graft; redaction keeps rows; `room_get_config` is the config readback operation; UID/archive-id formats; no cross-archive caller queries.

- [ ] **Step 2: Run clean warnings-as-errors build and full suite**

Run:
```sh
cmake -S . -B build-final -G Ninja -DCMAKE_BUILD_TYPE=Debug -DXMP_WARNINGS_AS_ERRORS=ON
cmake --build build-final
ctest --test-dir build-final --output-on-failure
```
Expected: clean build; all tests pass (`xmp_scaffold`, `xmp_sqlite_open`, `xmp_contract_sqlite`, `xmp_sqlite_helpers`, `xmp_alt_contract`).

- [ ] **Step 3: Run caller-surface checks**

Run:
```sh
rg -n '\bseq\b' include src/xmp_api.c src/xmp_values.c tests/contract.h tests/contract_archive.c tests/contract_room.c tests/contract_admin.c tests/test_contract_sqlite.c
rg -n 'sqlite3' include
```
Expected: both commands print no matches.

- [ ] **Step 4: Commit**

```sh
git add README.md
git commit -m "document xmpp-persistence usage and SQLite adapter guarantees"
```

---

## Self-Review

- **Spec coverage:** §4 archive ops (Tasks 2–4), room ops (Tasks 5–6) plus the required `room_get_config` readback, admin ops (Task 7), §5 schema/migrations/pragmas (Tasks 1, 8, 9), §6 semantics including graft timestamp non-monotonicity (Tasks 4, 5, 7), §8 adapter notes (Tasks 1, 8), acceptance checklist 1–27 in contract/helper tests, item 28 in Task 9. D1–D24 are represented in the schema, operations, and tests.
- **Step scan:** each step has one deliverable and one verification target; tests are written before implementation, and implementation steps name files, signatures, SQL, and edge behavior without prescribing incidental bodies.
- **Type consistency:** the locked header is the single source for every later signature; test helpers and `xmp_test_backend` are introduced once in Tasks 1–2 and reused unchanged.
- **Review Focus:** all five risks have named tests in Tasks 2, 3, and 5.
- **Proportion:** task steps state decisions and assertions; spec SQL blocks are referenced rather than retyped, except the alternate schema that exists only in this plan.
