# XMPP Persistence Review Fixes Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Fix the first twelve findings from the repo code review: transaction lifetime, public commit contract, input bounds, lock-path aliasing, orphan-list query scaling, page-statement reuse, duplicate helper cleanup, dead code, an affiliation edge case, and README wording.

**Architecture:** Fixes stay inside the existing adapter boundaries. Transaction lifetime moves from `p->impl` ownership to a refcounted `xmp_sqlite_impl`. Finding 6 adds schema migration `0002_generation_ledger.sql` and replaces the recursive high-water expansion with one ledger row per issued generation. Page fast paths use two prepared statements for unfiltered pages; dynamic SQL remains for filtered pages.

**Tech Stack:** C11, CMake 3.16+, Ninja, vendored SQLite 3.55.0, assert-style CTest suite.

**Spec:** `docs/xmpp-persistence-spec.md` (domain contract), plus the twelve review findings summarized in the table below.

## Findings Covered

| # | Finding | Task |
|---|---|---|
| 1 | Closing handle with open transaction leaves dangling `owner`/`impl` pointers | Task 1 |
| 2 | `xmp_commit` consumes `tx` on failure but public header does not state it | Task 2 |
| 3 | `filter_ids` count is unbounded before validation/allocation | Task 3 |
| 4 | Room configuration duplicate check is O(n²) under the write lock | Task 4 |
| 5 | Lock file derives from raw path, so symlinks bypass the process lock | Task 5 |
| 6 | `orphan_list` recursive CTE expands `1..high-water` on every call | Task 6 |
| 7 | Every page query rebuilds and recompiles SQL even with no filters | Task 7 |
| 8 | Three copies of SQLite adapter helpers have drifted | Task 9 |
| 9 | No test covers failed `COMMIT` or close-with-open-transaction | Tasks 1 and 2 |
| 10 | Dead `bind_order_or_null`, unused `impl` parameter, dead `mutex_ready` | Task 8 |
| 11 | Deleting/outcasting an affiliation rejects `NICK_SET` with `NULL` nick | Task 10 |
| 12 | README overstates `XMP_NOT_FOUND` for missing UIDs | Task 11 |

## Global Constraints

- C11 with no compiler extensions (`CMAKE_C_STANDARD 11`, `CMAKE_C_EXTENSIONS OFF`); all builds must pass with `XMP_WARNINGS_AS_ERRORS=ON` (`-Wall -Wextra -Wpedantic -Werror` or `/W4 /WX`).
- No system SQLite dependency; keep the vendored SQLite 3.55.0 amalgamation and its compile definitions.
- Callers include only `include/xmpp_persistence.h` and `include/xmpp_persistence_sqlite.h`; `sqlite3.h` and SQL stay under `src/sqlite/`, `third_party/sqlite/`, and SQLite-specific tests.
- `tests/contract_*.c` stay backend-agnostic: no `sqlite3.h`, no `seq`, and no internal adapter headers.
- One process per database via `<path>.lock`; `PRAGMA user_version` moves from `1` to `2` in Task 6; README and spec must describe the new version and per-generation `room_generations` shape.
- Migration files are append-only: do not edit `0001_init.sql` or `0001_init_text_order.sql`; add `src/sqlite/migrations/0002_generation_ledger.sql`.
- Canonical checks from the repo root:

```sh
cmake -S . -B build/wsl -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=gcc -DXMP_WARNINGS_AS_ERRORS=ON
cmake --build build/wsl
ctest --test-dir build/wsl --output-on-failure
```

- Windows ARM64/MSVC check (run after platform-specific Task 5 and before handoff, when the MSVC toolchain is available):

```powershell
cmake -S . -B build-win -G "Visual Studio 17 2022" -A ARM64 -DXMP_WARNINGS_AS_ERRORS=ON
cmake --build build-win --config Debug
ctest --test-dir build-win -C Debug --output-on-failure
```

- Tests are assert-based with no framework. `XMP_CHECK` returns `1` from the test function; `XMP_REQUIRE` aborts.
- Do not commit machine-local `AGENTS.md` files or generated build directories.

## Review Focus

- Closing the handle with an open read or write transaction: transactions must remain safe to use and the backend lock/database must stay alive until the last transaction finishes; pinned by `test_close_with_open_read_txn` and `test_close_with_open_write_txn` in Task 1.
- Failed `COMMIT`: the transaction must roll back, release the write mutex, consume `tx` without leaking, and leave the handle usable for the next write; pinned by `test_commit_failure_consumes_tx_and_unlocks` in Task 2.
- Opening the same database through a symlink alias: the second handle must fail with `XMP_UNAVAILABLE` and the lock must still be released after close; pinned by `test_open_rejects_symlink_alias` in Task 5.
- Upgrading an existing `user_version=1` database with a multi-generation high-water mark and an orphan archive row: migration must create per-generation ledger rows and preserve `orphan_list`/`orphan_delete`/re-claim behavior; pinned by `test_upgrade_v1_generation_ledger` in Task 6.
- Oversized client-controlled inputs: 1001 `filter_ids` and 257 room configuration fields must return `XMP_INVALID_ARGUMENT` before expensive work; pinned by `test_page_rejects_too_many_filter_ids` in Task 3 and `test_room_set_config_rejects_too_many_fields` in Task 4.

---

### Task 1: Keep the backend alive while transactions are open

**Files:**
- Modify: `src/sqlite/xmp_sqlite_internal.h` (`xmp_sqlite_impl`, `xmp_sqlite_txn`)
- Modify: `src/sqlite/xmp_sqlite.c` (open init, close, `write_begin`, `read_begin`, `commit`, `rollback`, `require_write`)
- Modify: `src/sqlite/xmp_sqlite_archive.c` (replace `state->owner->impl` with `state->impl`)
- Modify: `src/sqlite/xmp_sqlite_room.c` (replace `state->owner`, `st->owner`, `tx->owner` with direct `impl`)
- Modify: `src/sqlite/xmp_sqlite_admin.c` (replace `state->owner->impl` with `state->impl`)
- Test: `tests/test_sqlite_open.c`

**Interfaces:**
- Consumes: existing `xmp_sqlite_impl`, `xmp_sqlite_txn`, `xmp_mutex` APIs.
- Produces:
  - `xmp_sqlite_impl` fields `size_t refs;` and `xmp_mutex ref_mutex;`.
  - `xmp_sqlite_txn` replaces `xmp_persistence *owner;` with `xmp_sqlite_impl *impl;`.
  - Internal helpers `static void sqlite_impl_ref(xmp_sqlite_impl *impl)`, `static void sqlite_impl_unref(xmp_sqlite_impl *impl)`, and `static void sqlite_impl_teardown(xmp_sqlite_impl *impl)` in `xmp_sqlite.c`.

- [ ] **Step 1: Write the failing close-with-open-transaction tests**

In `tests/test_sqlite_open.c`, add two tests before `main`:

```c
static int test_close_with_open_read_txn(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_persistence *probe = NULL;
    xmp_error e;
    xmp_txn *tx = NULL;
    char uid[XMP_UID_BUF];
    xmp_test_uid(uid, 910);

    XMP_CHECK(xmp_test_db_path(&db, "close-read-tx") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    tx = xmp_test_write(p);
    xmp_new_message m = xmp_test_msg("bob@x", 123, "<message>x</message>", "x");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", uid, &m, &r, &e) == XMP_OK);
    xmp_test_commit(tx);

    tx = xmp_test_read(p);
    xmp_close(p);
    p = NULL;

    /* The open read transaction keeps impl and the process lock alive. */
    XMP_CHECK(xmp_sqlite_open(db.path, &probe, &e) == XMP_UNAVAILABLE && probe == NULL);

    bool exists = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &e) == XMP_OK && exists);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}

static int test_close_with_open_write_txn(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_persistence *probe = NULL;
    xmp_error e;
    xmp_txn *tx = NULL;
    char uid[XMP_UID_BUF];
    xmp_test_uid(uid, 911);

    XMP_CHECK(xmp_test_db_path(&db, "close-write-tx") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    tx = xmp_test_write(p);
    xmp_new_message m = xmp_test_msg("bob@x", 123, "<message>x</message>", "x");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", uid, &m, &r, &e) == XMP_OK);

    xmp_close(p);
    p = NULL;

    XMP_CHECK(xmp_sqlite_open(db.path, &probe, &e) == XMP_UNAVAILABLE && probe == NULL);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    tx = xmp_test_read(p);
    bool exists = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &e) == XMP_OK && exists);
    xmp_test_commit(tx);
    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}
```

Register them in `main()`:

```c
failures += test_close_with_open_read_txn() != 0;
failures += test_close_with_open_write_txn() != 0;
```

- [ ] **Step 2: Run the new test and verify it fails**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl -R '^xmp_sqlite_open$' --output-on-failure`

Expected: FAIL because `xmp_close` currently frees the handle and backend immediately (the reopen probe succeeds instead of returning `XMP_UNAVAILABLE`, and the transaction use hits freed memory).

- [ ] **Step 3: Add refcounted backend lifetime**

In `src/sqlite/xmp_sqlite_internal.h`:
- Add `size_t refs;` and `xmp_mutex ref_mutex;` to `xmp_sqlite_impl`.
- Replace `xmp_persistence *owner;` in `xmp_sqlite_txn` with `xmp_sqlite_impl *impl;`.

In `src/sqlite/xmp_sqlite.c`:
- Move the teardown body of `sqlite_close` (finalize archive/room/admin, close `write_db`, release lock, destroy mutexes, free `path`, free `impl`) into `static void sqlite_impl_teardown(xmp_sqlite_impl *impl)`.
- Add `sqlite_impl_ref` and `sqlite_impl_unref`; protect `refs` with `impl->ref_mutex`. When `refs` reaches zero, `sqlite_impl_unref` calls `sqlite_impl_teardown`.
- In `xmp_sqlite_open_variant`, after all failure-capable steps, initialize `impl->mutex`, initialize `impl->ref_mutex`, and set `impl->refs = 1`; publish the handle.
- In `sqlite_close(p)`: capture `impl = p->impl`, free `p`, then call `sqlite_impl_unref(impl)`.
- In `sqlite_write_begin` and `sqlite_read_begin`: set `state->impl = impl`, call `sqlite_impl_ref(impl)`, then publish `*out = tx`.
- In `sqlite_commit` and `sqlite_rollback`: capture `xmp_sqlite_impl *impl = state->impl`; after doing commit/rollback, closing the read db, and freeing `state`/`tx`, call `sqlite_impl_unref(impl)`. For write transactions, unlock `impl->mutex` before unreferencing.
- In `xmp_sqlite_require_write`, require `s->impl` instead of `s->owner`.
- Replace every `state->owner->impl`, `st->owner->impl`, and `tx->owner->impl` in the three adapter `.c` files with `state->impl`, `st->impl`, and `tx->impl`, and replace `!...->owner` guards with `!...->impl`.

Verify no stale owner references:

Run: `rg -n "->owner|\\.owner" src/sqlite`

Expected: no matches.

- [ ] **Step 4: Run the suite and verify it passes**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass, including the two new close-with-open-transaction tests.

- [ ] **Step 5: Commit**

```sh
git add src/sqlite/xmp_sqlite_internal.h src/sqlite/xmp_sqlite.c src/sqlite/xmp_sqlite_archive.c src/sqlite/xmp_sqlite_room.c src/sqlite/xmp_sqlite_admin.c tests/test_sqlite_open.c
git commit -m "fix: keep sqlite backend alive while transactions are open"
```

---

### Task 2: Document commit consumption and test COMMIT failure

**Files:**
- Modify: `include/xmpp_persistence.h` (comments above `xmp_commit`/`xmp_rollback`)
- Modify: `README.md` (transaction consumption rule)
- Modify: `CMakeLists.txt` (add `src` include dir to `test_sqlite_open`)
- Test: `tests/test_sqlite_open.c`

**Interfaces:**
- Consumes: Task 1 `state->impl` lifetime; existing `xmp_sqlite_impl->write_db`.
- Produces: documented contract that `xmp_commit` and `xmp_rollback` always consume `tx`; `xmp_commit` consumes on failure too. Test uses `xmp_sqlite_impl` internals to force a deferred foreign-key `COMMIT` failure.

- [ ] **Step 1: Write the commit-failure test**

In `CMakeLists.txt`, add to the `test_sqlite_open` target:

```cmake
target_include_directories(test_sqlite_open PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
```

In `tests/test_sqlite_open.c`, add includes:

```c
#include "xmp_internal.h"
#include "sqlite/xmp_sqlite_internal.h"
```

Add this test before `main`:

```c
static int test_commit_failure_consumes_tx_and_unlocks(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_txn *tx = NULL;
    char uid[XMP_UID_BUF];

    XMP_CHECK(xmp_test_db_path(&db, "commit-fail") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    XMP_CHECK(xmp_write_begin(p, &tx, &e) == XMP_OK);

    xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
    XMP_REQUIRE(sqlite3_exec(
                    impl->write_db,
                    "PRAGMA defer_foreign_keys=ON;"
                    "INSERT INTO room_config (room, var, value) "
                    "VALUES ('missing@muc', 'k', 'v');",
                    NULL, NULL, NULL) == SQLITE_OK);

    XMP_CHECK(xmp_commit(tx, &e) == XMP_UNAVAILABLE);
    /* xmp_commit consumed tx on failure; never call xmp_rollback(tx). */
    tx = NULL;

    /* The mutex was released and the same handle is usable again. */
    XMP_CHECK(xmp_write_begin(p, &tx, &e) == XMP_OK);
    xmp_test_uid(uid, 912);
    xmp_new_message m = xmp_test_msg("bob@x", 456, "<message>ok</message>", "ok");
    xmp_append_result r;
    XMP_CHECK(xmp_append(tx, "alice@x", uid, &m, &r, &e) == XMP_OK && r.stored);
    XMP_CHECK(xmp_commit(tx, &e) == XMP_OK);

    xmp_close(p);
    xmp_test_db_cleanup(&db);
    return 0;
}
```

Register it in `main()`:

```c
failures += test_commit_failure_consumes_tx_and_unlocks() != 0;
```

- [ ] **Step 2: Run the test**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl -R '^xmp_sqlite_open$' --output-on-failure`

Expected: PASS; this test pins the existing cleanup behavior while Task 2 documents it and guards against later regressions. (If it fails, fix the commit-failure cleanup before continuing.)

- [ ] **Step 3: Add the public contract comments**

In `include/xmpp_persistence.h`, directly above the declarations of `xmp_commit`/`xmp_rollback`, add:

```c
/* xmp_commit always consumes tx, including when it returns an error: on
 * failure it rolls back and frees tx. Never call xmp_rollback(tx) after
 * xmp_commit(tx, ...). xmp_rollback also consumes tx. */
```

In `README.md`, in the transaction usage paragraph after the example code block, add:

> `xmp_commit` and `xmp_rollback` consume the transaction handle. `xmp_commit` also consumes it when it returns an error (it rolls back first), so never call `xmp_rollback` on the same pointer after a failed commit.

- [ ] **Step 4: Run the suite and commit**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass.

```sh
git add include/xmpp_persistence.h README.md CMakeLists.txt tests/test_sqlite_open.c
git commit -m "docs: state commit consumes transaction and test commit failure"
```

---

### Task 3: Cap `filter_ids` before validation and allocation

**Files:**
- Modify: `src/sqlite/xmp_sqlite_archive.c` (`xmp_sqlite_page`)
- Modify: `README.md` (limits note)
- Test: `tests/contract_archive.c`

**Interfaces:**
- Consumes: `XMP_MAX_PAGE` (`1000`) from `include/xmpp_persistence.h`; `xmp_archive_page` zeroing behavior.
- Produces: `xmp_page` rejects `q->filter_id_count > XMP_MAX_PAGE` with `XMP_INVALID_ARGUMENT` before pointer/format validation, `id_seqs` allocation, or resolution.

- [ ] **Step 1: Write the failing boundary test**

In `tests/contract_archive.c`, add this test **after** the existing `append_row` helper definition and register it in `xmp_contract_archive`:

```c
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
```

Register in `xmp_contract_archive`:

```c
failures += test_page_rejects_too_many_filter_ids(b) != 0;
```

- [ ] **Step 2: Run the test and verify it fails**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl -R '^(xmp_contract_sqlite|xmp_alt_contract)$' --output-on-failure`

Expected: FAIL because `xmp_page` currently accepts 1001 ids and returns `XMP_OK`.

- [ ] **Step 3: Implement the cap**

In `src/sqlite/xmp_sqlite_archive.c`, in `xmp_sqlite_page` validation, add before the `q->filter_id_count > 0` block:

```c
if (q->filter_id_count > XMP_MAX_PAGE) {
    xmp_err_set(err, XMP_INVALID_ARGUMENT);
    return XMP_INVALID_ARGUMENT;
}
```

In `README.md` under **Limits and behavior notes**, add a bullet:

> **Filter ids:** `xmp_page` accepts at most `XMP_MAX_PAGE` (1000) `filter_ids` entries; larger queries return `XMP_INVALID_ARGUMENT`.

- [ ] **Step 4: Run the suite and verify it passes**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass for both SQLite order variants.

- [ ] **Step 5: Commit**

```sh
git add src/sqlite/xmp_sqlite_archive.c README.md tests/contract_archive.c
git commit -m "fix: cap page filter_ids count before resolution"
```

---

### Task 4: Cap room configuration field count

**Files:**
- Modify: `include/xmpp_persistence.h` (add `XMP_MAX_ROOM_FIELDS`)
- Modify: `src/sqlite/xmp_sqlite_room.c` (`validate_room_fields`)
- Modify: `README.md` (limits note)
- Test: `tests/contract_room.c`

**Interfaces:**
- Consumes: `xmp_room_field`, `xmp_room_set_config`, `xmp_room_configure`.
- Produces: `#define XMP_MAX_ROOM_FIELDS 256` in `include/xmpp_persistence.h`; `validate_room_fields` rejects `field_count > XMP_MAX_ROOM_FIELDS` with `XMP_INVALID_ARGUMENT` before the O(n²) duplicate loop.

- [ ] **Step 1: Write the failing boundary test**

In `tests/contract_room.c`, add and register:

```c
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
```

Register in `xmp_contract_room`:

```c
failures += test_room_set_config_rejects_too_many_fields(b) != 0;
```

- [ ] **Step 2: Run the test and verify it fails**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl -R '^(xmp_contract_sqlite|xmp_alt_contract)$' --output-on-failure`

Expected: FAIL/compile error because `XMP_MAX_ROOM_FIELDS` does not exist yet; after adding the constant without the check, the 257-field call would return `XMP_OK`.

- [ ] **Step 3: Add the constant and check**

In `include/xmpp_persistence.h` next to `XMP_MAX_PAGE`, add:

```c
#define XMP_MAX_ROOM_FIELDS 256
```

In `src/sqlite/xmp_sqlite_room.c`, at the start of `validate_room_fields`, add:

```c
if (field_count > XMP_MAX_ROOM_FIELDS) {
    xmp_err_set(err, XMP_INVALID_ARGUMENT);
    return XMP_INVALID_ARGUMENT;
}
```

In `README.md` under **Limits and behavior notes**, add a bullet:

> **Room configuration:** `xmp_room_set_config` and `xmp_room_configure` accept at most `XMP_MAX_ROOM_FIELDS` (256) fields; larger sheets return `XMP_INVALID_ARGUMENT`.

- [ ] **Step 4: Run the suite and verify it passes**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass for both SQLite order variants.

- [ ] **Step 5: Commit**

```sh
git add include/xmpp_persistence.h src/sqlite/xmp_sqlite_room.c README.md tests/contract_room.c
git commit -m "fix: cap room configuration field count"
```

---

### Task 5: Canonicalize the database path before deriving the lock file

**Files:**
- Modify: `src/sqlite/xmp_sqlite.c` (replace inline lock-path construction; add platform helpers)
- Test: `tests/test_sqlite_open.c`

**Interfaces:**
- Consumes: existing `sqlite_acquire_lock(impl, lock_path, err)` and path buffers.
- Produces: `static xmp_status sqlite_canonical_lock_path(const char *path, char **out, xmp_error *err)`; on success `*out` is a heap UTF-8 path ending in `.lock`, caller frees; on failure `*out = NULL` and `err` is set.

- [ ] **Step 1: Write the failing symlink-alias test**

At the top of `tests/test_sqlite_open.c`, add the POSIX feature macro before the first include:

```c
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
```

Add under `#ifndef _WIN32` and register in `main()` under the same guard:

```c
#ifndef _WIN32
static int test_open_rejects_symlink_alias(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_persistence *p2 = NULL;
    xmp_error e;
    char target[XMP_TEST_PATH_MAX];
    char alias_path[XMP_TEST_PATH_MAX + 64];

    XMP_CHECK(xmp_test_db_path(&db, "open-symlink") == 0);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    XMP_REQUIRE(realpath(db.path, target) != NULL);
    int n = snprintf(alias_path, sizeof(alias_path), "%s.alias.sqlite3",
                     db.path);
    XMP_CHECK(n > 0 && (size_t)n < sizeof(alias_path));
    (void)remove(alias_path);
    XMP_CHECK(symlink(target, alias_path) == 0);

    XMP_CHECK(xmp_sqlite_open(alias_path, &p2, &e) == XMP_UNAVAILABLE &&
              p2 == NULL);

    xmp_close(p);
    XMP_CHECK(xmp_sqlite_open(alias_path, &p2, &e) == XMP_OK);
    xmp_close(p2);
    (void)remove(alias_path);
    xmp_test_db_cleanup(&db);
    return 0;
}
#endif
```

- [ ] **Step 2: Run the test and verify it fails**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl -R '^xmp_sqlite_open$' --output-on-failure`

Expected: FAIL because opening the symlink alias currently creates a second lock file and returns `XMP_OK`.

- [ ] **Step 3: Implement canonical lock-path resolution**

In `src/sqlite/xmp_sqlite.c`, add `sqlite_canonical_lock_path`:

- POSIX branch (`#ifndef _WIN32`):
  - Try `realpath(path, NULL)`; if it succeeds, use that canonical database path.
  - If the final path does not exist yet, split `path` into parent directory and basename; canonicalize the parent with `realpath(parent, NULL)`; fail with `XMP_UNAVAILABLE` if the parent cannot be resolved; allocate `parent + "/" + basename + ".lock"` (avoid a double slash when parent is `/`).
  - On success append `.lock` if not already present, return allocated UTF-8 path; free intermediates; return `XMP_NO_MEMORY` on allocation failure.
- Windows branch (`#ifdef _WIN32`):
  - Convert `path` UTF-8 to wide with `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ...)`.
  - For an existing path, open a handle with `CreateFileW(..., FILE_FLAG_BACKUP_SEMANTICS, OPEN_EXISTING, ...)`, call `GetFinalPathNameByHandleW` into a dynamically sized buffer, close the handle, and convert the final wide path back to UTF-8.
  - For a non-existent path, use `GetFullPathNameW`, split off the basename, canonicalize the parent directory the same way, join parent and basename, convert to UTF-8.
  - Append `.lock` to the canonical UTF-8 path; fail with `XMP_UNAVAILABLE` if conversion/open fails, `XMP_NO_MEMORY` on allocation failure.
- In `xmp_sqlite_open_variant`, replace the `path_len`/`lock_path` construction with:

```c
char *lock_path = NULL;
status = sqlite_canonical_lock_path(path, &lock_path, err);
if (status != XMP_OK) {
    goto fail;
}
status = sqlite_acquire_lock(impl, lock_path, err);
if (status != XMP_OK) {
    goto fail;
}
free(lock_path);
lock_path = NULL;
```

Keep `free(lock_path)` in `fail:` safe (NULL after success).

- [ ] **Step 4: Run WSL tests and Windows compile check**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass, including `test_open_rejects_symlink_alias`, `test_open_invalid_path`, and `test_open_unicode_path`.

On Windows with MSVC available, run the Global Constraints Windows configure/build/ctest commands and expect all tests to pass, including the Unicode path test.

- [ ] **Step 5: Commit**

```sh
git add src/sqlite/xmp_sqlite.c tests/test_sqlite_open.c
git commit -m "fix: derive sqlite lock path from canonical database path"
```

---

### Task 6: Replace high-water generation expansion with a per-generation ledger

**Files:**
- Create: `src/sqlite/migrations/0002_generation_ledger.sql`
- Modify: `src/sqlite/xmp_sqlite.c` (migration runner and schema version)
- Modify: `src/sqlite/xmp_sqlite_internal.h` (rename/replace `stmt_room_gen_upsert` with `stmt_room_gen_insert`)
- Modify: `src/sqlite/xmp_sqlite_room.c` (`SQL_ROOM_GEN_SELECT`, `SQL_ROOM_GEN_INSERT`, `xmp_sqlite_room_claim`)
- Modify: `src/sqlite/xmp_sqlite_admin.c` (`SQL_ADMIN_ORPHAN_LIST`, `SQL_ADMIN_LEDGER_SELECT`, `admin_guard_archive`)
- Modify: `README.md` (schema version/migration notes)
- Modify: `docs/xmpp-persistence-spec.md` (ledger schema, claim SQL, admin SQL/wording)
- Modify: `tests/test_sqlite_open.c`
- Modify: `CMakeLists.txt` (add `XMP_TEST_MIGRATIONS_DIR` compile definition for `test_sqlite_open`)

**Interfaces:**
- Consumes: `xmp_sqlite_migrations[]` generated from `src/sqlite/migrations/*.sql`; `sqlite_find_migration`; `sqlite_read_user_version`; existing room/admin statement preparation.
- Produces:
  - Schema version `2`; migration file `0002_generation_ledger.sql`.
  - `room_generations` table shape `(jid TEXT NOT NULL, generation INTEGER NOT NULL CHECK (generation >= 1), PRIMARY KEY (jid, generation))`.
  - `static xmp_status sqlite_apply_migration(xmp_sqlite_impl *impl, const char *name, int version, xmp_error *err)` and `static xmp_status sqlite_apply_migrations(xmp_sqlite_impl *impl, int user_version, xmp_error *err)`.
  - `xmp_sqlite_impl` field `stmt_room_gen_insert` replacing `stmt_room_gen_upsert`.

- [ ] **Step 1: Write the failing legacy-upgrade test**

In `CMakeLists.txt`, add to `test_sqlite_open`:

```cmake
target_compile_definitions(test_sqlite_open PRIVATE
    XMP_TEST_MIGRATIONS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/sqlite/migrations")
```

In `tests/test_sqlite_open.c`, add helper functions and the test:

```c
static int raw_exec_migration_file(sqlite3 *db, const char *name)
{
    char path[XMP_TEST_PATH_MAX + 256];
    int n = snprintf(path, sizeof(path), "%s/%s",
                     XMP_TEST_MIGRATIONS_DIR, name);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return 1;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 1;
    }
    long size = ftell(f);
    if (size < 0) {
        fclose(f);
        return 1;
    }
    rewind(f);
    char *sql = malloc((size_t)size + 1);
    if (!sql) {
        fclose(f);
        return 1;
    }
    size_t got = fread(sql, 1, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) {
        free(sql);
        return 1;
    }
    sql[size] = '\0';
    int rc = sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK ? 0 : 1;
    free(sql);
    return rc;
}

static int test_upgrade_v1_generation_ledger(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_orphan_list list;
    xmp_room room;
    bool created = false;
    int64_t deleted = -1;

    XMP_CHECK(xmp_test_db_path(&db, "upgrade-v1-ledger") == 0);
    sqlite3 *raw = NULL;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw,
                              SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                              NULL) == SQLITE_OK);
    XMP_CHECK(raw_exec_migration_file(raw, "0001_init.sql") == 0);
    XMP_CHECK(raw_exec(raw,
                       "PRAGMA user_version=1;"
                       "INSERT INTO room_generations (jid, generation) "
                       "VALUES ('r@muc', 3);"
                       "INSERT INTO messages (uid, archive, ts, with_jid, kind, "
                       "body, stanza) VALUES ("
                       "'00000000-0000-4000-8000-000000000001',"
                       "'r@muc#2',100,'sender@x','groupchat','hi',X'01');") == 0);
    sqlite3_close(raw);

    XMP_CHECK(xmp_sqlite_open(db.path, &p, &e) == XMP_OK);
    xmp_txn *tx = xmp_test_write(p);
    memset(&list, 0, sizeof(list));
    XMP_CHECK(xmp_orphan_list(tx, &list, &e) == XMP_OK);
    XMP_CHECK(list.count == 1 && list.items != NULL);
    XMP_CHECK(list.items[0].generation == 2 &&
              strcmp(list.items[0].archive, "r@muc#2") == 0 &&
              list.items[0].messages == 1 &&
              list.items[0].first_ts == 100 &&
              list.items[0].last_ts == 100);
    xmp_orphan_list_free(&list);

    XMP_CHECK(xmp_orphan_delete(tx, "r@muc", 4, &deleted, &e) == XMP_NOT_FOUND);
    XMP_CHECK(xmp_room_claim(tx, "r@muc", "owner@x", 200, 50, &room,
                             &created, &e) == XMP_OK);
    XMP_CHECK(created && room.archive != NULL &&
              strcmp(room.archive, "r@muc#4") == 0);
    xmp_room_free(&room);
    xmp_test_commit(tx);
    xmp_close(p);

    int version = 0;
    XMP_CHECK(sqlite3_open_v2(db.path, &raw, SQLITE_OPEN_READONLY, NULL) ==
              SQLITE_OK);
    XMP_CHECK(raw_pragma_int(raw, "PRAGMA user_version;", &version) == 0 &&
              version == 2);
    sqlite3_stmt *stmt = NULL;
    XMP_CHECK(sqlite3_prepare_v2(
                  raw,
                  "SELECT COUNT(*) FROM room_generations WHERE jid='r@muc';",
                  -1, &stmt, NULL) == SQLITE_OK);
    XMP_CHECK(sqlite3_step(stmt) == SQLITE_ROW &&
              sqlite3_column_int(stmt, 0) == 3);
    sqlite3_finalize(stmt);
    sqlite3_close(raw);

    xmp_test_db_cleanup(&db);
    return 0;
}
```

Update existing schema-version assertions:
- In `raw_open_and_check_schema`: expect `value == 2` instead of `1`.
- In `test_open_refuses_newer_schema`: create the database with `version = 3` instead of `2` (and update its call).
- Register `failures += test_upgrade_v1_generation_ledger() != 0;` in `main()`.

- [ ] **Step 2: Run the test and verify it fails**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl -R '^xmp_sqlite_open$' --output-on-failure`

Expected: FAIL: fresh schema still reports `user_version=1`, and the upgraded legacy database still has one high-water ledger row instead of three per-generation rows.

- [ ] **Step 3: Add migration 0002**

Create `src/sqlite/migrations/0002_generation_ledger.sql` with exactly:

```sql
CREATE TABLE room_generations_v2 (
  jid        TEXT    NOT NULL,
  generation INTEGER NOT NULL CHECK (generation >= 1),
  PRIMARY KEY (jid, generation)
);

WITH RECURSIVE issued(jid, gen, hi) AS (
  SELECT jid, 1, generation FROM room_generations
  UNION ALL
  SELECT jid, gen + 1, hi FROM issued WHERE gen < hi
)
INSERT INTO room_generations_v2 (jid, generation)
SELECT jid, gen FROM issued;

DROP TABLE room_generations;
ALTER TABLE room_generations_v2 RENAME TO room_generations;
```

- [ ] **Step 4: Update the migration runner and schema version**

In `src/sqlite/xmp_sqlite.c`:
- Add `#define XMP_SQLITE_SCHEMA_VERSION 2`.
- Replace `sqlite_run_initial_migration` with:

```c
static xmp_status sqlite_apply_migration(xmp_sqlite_impl *impl,
                                         const char *name, int version,
                                         xmp_error *err)
```

It must find the migration by name, `BEGIN IMMEDIATE`, execute `migration->sql`, execute `PRAGMA user_version = <version>;`, and `COMMIT`; on any failure roll back and return the mapped error.

- Add `sqlite_apply_migrations(xmp_sqlite_impl *impl, int user_version, xmp_error *err)`:
  - If `user_version == 0`: apply `0001_init_text_order` for `XMP_SQLITE_ORDER_TEXT` or `0001_init` for integer order, target version `1`; then set `user_version = 1`.
  - If `user_version == 1`: apply `0002_generation_ledger` to target version `2`.
  - If `user_version == 2`: return `XMP_OK`.
- In `xmp_sqlite_open_variant`: reject `user_version > XMP_SQLITE_SCHEMA_VERSION`; call `sqlite_apply_migrations(impl, user_version, err)` instead of the old `if (user_version == 0) ...` block.

In `src/sqlite/xmp_sqlite_internal.h`:
- Rename `sqlite3_stmt *stmt_room_gen_upsert;` to `sqlite3_stmt *stmt_room_gen_insert;`.

- [ ] **Step 5: Update room claim and admin queries**

In `src/sqlite/xmp_sqlite_room.c`:
- Change macros:

```c
#define SQL_ROOM_GEN_SELECT                                                    \
    "SELECT COALESCE(MAX(generation), 0) FROM room_generations WHERE jid = ?1"
#define SQL_ROOM_GEN_INSERT                                                    \
    "INSERT INTO room_generations (jid, generation) VALUES (?1, ?2)"
```

- In `xmp_sqlite_prepare_room` / `xmp_sqlite_finalize_room`, prepare/finalize `stmt_room_gen_insert` using `SQL_ROOM_GEN_INSERT`.
- In `xmp_sqlite_room_claim`: the aggregate `SELECT` always returns a row; read `prev` from column 0; keep the `prev < 0 || prev == INT64_MAX` invalid guard; set `next = prev + 1` (0 gives 1); after creating the room, execute `stmt_room_gen_insert` binding `jid` = 1 and `next` = 2.

In `src/sqlite/xmp_sqlite_admin.c`:
- Replace `SQL_ADMIN_ORPHAN_LIST` with the non-recursive query:

```sql
SELECT g.jid, g.generation, COUNT(m.seq),
       (SELECT ts FROM messages WHERE archive = g.jid || '#' || g.generation
         ORDER BY seq ASC LIMIT 1),
       (SELECT ts FROM messages WHERE archive = g.jid || '#' || g.generation
         ORDER BY seq DESC LIMIT 1)
FROM room_generations g
LEFT JOIN rooms r ON r.jid = g.jid
JOIN messages m ON m.archive = g.jid || '#' || g.generation
WHERE g.generation <> COALESCE(r.generation, 0)
GROUP BY g.jid, g.generation
ORDER BY g.jid, g.generation
```

Encode that exact statement as the C macro string (no `WITH` clause).

- Change `SQL_ADMIN_LEDGER_SELECT` to:

```sql
SELECT 1 FROM room_generations WHERE jid = ?1 AND generation = ?2 LIMIT 1
```

- In `admin_guard_archive`: keep the `generation < 1` `NotFound('archive')` check; bind `room` to parameter 1 and `generation` to parameter 2; `SQLITE_ROW` means issued (`XMP_OK`); `SQLITE_DONE` means `NotFound('archive', archive_id)`; other errors map normally. Remove the old high-water comparison.

- [ ] **Step 6: Update docs**

In `README.md`:
- Change the schema version bullet to `user_version` is `2`; newer versions are refused; fresh databases run all embedded migrations in order, each in its own transaction.
- Under limits/behavior, update the orphan description if it says the high-water mark is stored only as one row: state `room_generations` records one row per issued generation and the next generation is `MAX(generation) + 1`.

In `docs/xmpp-persistence-spec.md`:
- §5.2: update the `room_generations` definition to the composite primary key `(jid, generation)` and describe one row per issued generation with high-water = `MAX(generation)`.
- §5.3: keep migration N transaction semantics; note version 2 introduces the per-generation ledger.
- §6.5 `room_claim` pseudocode: use `SELECT COALESCE(MAX(generation), 0)` and insert one `(jid, next)` ledger row.
- §6.7: update `orphan_list` SQL to the non-recursive query from Step 5 and update `orphan_delete`/`room_graft` guard pseudocode from `1 <= generation <= hi` to an exact ledger-row lookup; update prose that says generations are expanded from `1..high-water`.

- [ ] **Step 7: Run the suite and verify it passes**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass, including `test_open_creates_schema_v1` (now schema version 2), the refusal-of-newer-version test (version 3), the legacy upgrade test, both contract variants, and SQLite helper tests. The migration header test must still pass with the new file.

- [ ] **Step 8: Commit**

```sh
git add src/sqlite/migrations/0002_generation_ledger.sql src/sqlite/xmp_sqlite.c src/sqlite/xmp_sqlite_internal.h src/sqlite/xmp_sqlite_room.c src/sqlite/xmp_sqlite_admin.c README.md docs/xmpp-persistence-spec.md CMakeLists.txt tests/test_sqlite_open.c
git commit -m "fix: store one room generation ledger row per issued generation"
```

---

### Task 7: Reuse page SQL and prepared statements for unfiltered pages

**Files:**
- Modify: `src/sqlite/xmp_sqlite_internal.h` (add `stmt_page_asc`, `stmt_page_desc`)
- Modify: `src/sqlite/xmp_sqlite_archive.c` (prepare/finalize cached statements; choose fast path in `xmp_sqlite_page`)
- Test: `tests/test_sqlite_open.c` (prepared statement existence), `tests/contract_archive.c` (cached path behavior across mixed queries)

**Interfaces:**
- Consumes: `xmp_sqlite_impl`, `acquire_stmt`/`release_stmt`, `xmp_sqlite_prepare_archive`/`xmp_sqlite_finalize_archive`.
- Produces:
  - `SQL_PAGE_UNFILTERED_ASC` and `SQL_PAGE_UNFILTERED_DESC` with two parameters: archive `?1`, limit `?2`.
  - `xmp_sqlite_impl` fields `sqlite3_stmt *stmt_page_asc;` and `sqlite3_stmt *stmt_page_desc;`.

- [ ] **Step 1: Write regression tests**

In `tests/test_sqlite_open.c`, inside `test_open_creates_schema_v1` (or a small new test before `main`), after opening a fresh handle, assert:

```c
xmp_sqlite_impl *impl = (xmp_sqlite_impl *)p->impl;
XMP_CHECK(impl->stmt_page_asc != NULL && impl->stmt_page_desc != NULL);
```

In `tests/contract_archive.c`, extend `test_page_works_in_read_txn_and_write_txn` while the write transaction is open, after the `a2` append, its two-row page assertions, and `xmp_archive_page_free(&pg)`:

```c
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
```

- [ ] **Step 2: Run the tests and verify the prepared-statement test fails to compile**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl -R '^(xmp_sqlite_open|xmp_contract_sqlite|xmp_alt_contract)$' --output-on-failure`

Expected: compile failure on the missing `stmt_page_asc`/`stmt_page_desc` fields (or, after adding only fields, the open test fails because the statements are not prepared).

- [ ] **Step 3: Add prepared unfiltered page statements**

In `src/sqlite/xmp_sqlite_internal.h`, add fields next to the other archive statements:

```c
sqlite3_stmt *stmt_page_asc;
sqlite3_stmt *stmt_page_desc;
```

In `src/sqlite/xmp_sqlite_archive.c`, add macros:

```c
#define SQL_PAGE_UNFILTERED_ASC                                                \
    "SELECT uid, ts, with_jid, body, stanza FROM messages "                    \
    "WHERE archive = ?1 ORDER BY seq ASC LIMIT ?2"
#define SQL_PAGE_UNFILTERED_DESC                                               \
    "SELECT uid, ts, with_jid, body, stanza FROM messages "                    \
    "WHERE archive = ?1 ORDER BY seq DESC LIMIT ?2"
```

Prepare both in `xmp_sqlite_prepare_archive` with `prepare_one`; finalize both in `xmp_sqlite_finalize_archive` and set them to `NULL`.

- [ ] **Step 4: Add the fast path in `xmp_sqlite_page`**

After validation/resolution and computing `descending` and `lim`, compute:

```c
bool simple_page = id_count == 0 && !has_fa && !has_fb && !has_sa && !has_sb &&
                   !q->with_jid && !q->has_start && !q->has_end &&
                   q->include_groupchat != XMP_GC_EXCLUDE;
```

When `simple_page` is true:
- Use `acquire_stmt(state, state->is_write ? (descending ? impl->stmt_page_desc : impl->stmt_page_asc) : NULL, descending ? SQL_PAGE_UNFILTERED_DESC : SQL_PAGE_UNFILTERED_ASC, &stmt, &owned, err)`.
- Bind archive at index 1 and `(int64_t)(lim + 1)` at index 2 with `bind_rc`.

Otherwise keep the existing `build_page_sql` + `sqlite3_prepare_v2` path, but set `owned = true` for the dynamic statement.

Track `bool owned` for both paths and change cleanup to:

```c
if (stmt) {
    release_stmt(stmt, owned);
}
```

This resets (not finalizes) cached write statements and finalizes dynamic/read statements. Keep the existing row loop, descending reversal, and `xmp_archive_page_free` on error unchanged.

- [ ] **Step 5: Run the suite and verify it passes**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass for both SQLite order variants; the new mixed-query write-transaction assertions pass.

- [ ] **Step 6: Commit**

```sh
git add src/sqlite/xmp_sqlite_internal.h src/sqlite/xmp_sqlite_archive.c tests/test_sqlite_open.c tests/contract_archive.c
git commit -m "perf: reuse prepared statements for unfiltered archive pages"
```

---

### Task 8: Remove dead code and unused failure-helper parameter

**Files:**
- Modify: `src/sqlite/xmp_sqlite.c`
- Modify: `src/sqlite/xmp_sqlite_internal.h`
- Modify: `src/sqlite/xmp_sqlite_archive.c`, `src/sqlite/xmp_sqlite_room.c`, `src/sqlite/xmp_sqlite_admin.c` (mechanical call-site updates)

**Interfaces:**
- Consumes: existing `xmp_err_set`.
- Produces: `xmp_status xmp_sqlite_fail(xmp_error *err, xmp_status code)` replacing the three-argument signature; removal of `xmp_sqlite_bind_order_or_null` and `mutex_ready`.

- [ ] **Step 1: Remove unused functions and flag**

In `src/sqlite/xmp_sqlite.c`:
- Delete `xmp_sqlite_bind_order_or_null`.
- Delete `bool mutex_ready = false;` from `xmp_sqlite_open_variant`, its `mutex_ready = true;` assignment, and the `if (mutex_ready) xmp_mutex_destroy(&impl->mutex);` branch in `fail:` (all failure gotos happen before mutex initialization; Task 1 initializes both mutexes at the final success setup).
- Delete the declaration of `xmp_sqlite_bind_order_or_null` from `src/sqlite/xmp_sqlite_internal.h`.
- Change `xmp_sqlite_fail` to:

```c
xmp_status xmp_sqlite_fail(xmp_error *err, xmp_status code)
{
    xmp_err_set(err, code);
    return code;
}
```

- Update the declaration in `src/sqlite/xmp_sqlite_internal.h` to `xmp_status xmp_sqlite_fail(xmp_error *err, xmp_status code);`.
- Mechanically replace every call `xmp_sqlite_fail(impl, err, code)` and `xmp_sqlite_fail(NULL, err, code)` with `xmp_sqlite_fail(err, code)` in all adapter `.c` files.

Verify no old calls or symbols remain:

Run: `rg -n "xmp_sqlite_bind_order_or_null|xmp_sqlite_fail\\([^,]+," src include`

Expected: no matches.

- [ ] **Step 2: Build and run the suite**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass with `-Werror`; the previous `mutex_ready` dead-store warning is gone.

- [ ] **Step 3: Commit**

```sh
git add src/sqlite/xmp_sqlite.c src/sqlite/xmp_sqlite_internal.h src/sqlite/xmp_sqlite_archive.c src/sqlite/xmp_sqlite_room.c src/sqlite/xmp_sqlite_admin.c
git commit -m "refactor: remove dead sqlite helpers and unused parameter"
```

---

### Task 9: Merge duplicated SQLite adapter helpers

**Files:**
- Modify: `src/sqlite/xmp_sqlite_internal.h`
- Modify: `src/sqlite/xmp_sqlite.c`
- Modify: `src/sqlite/xmp_sqlite_archive.c`
- Modify: `src/sqlite/xmp_sqlite_room.c`
- Modify: `src/sqlite/xmp_sqlite_admin.c`

**Interfaces:**
- Consumes: Task 8 `xmp_sqlite_fail(err, code)`; existing `xmp_sqlite_map_rc`, `xmp_stmt_reset`.
- Produces in `xmp_sqlite_internal.h` and implemented in `xmp_sqlite.c`:

```c
xmp_status xmp_sqlite_bind_rc(sqlite3_stmt *stmt, int rc, xmp_error *err);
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
```

- [ ] **Step 1: Move one copy of each helper into `xmp_sqlite.c`**

Move the existing archive implementations into `xmp_sqlite.c` and rename them to the names above:
- `bind_rc` -> `xmp_sqlite_bind_rc` (resets statement and maps error on failure).
- `prepare_one` -> `xmp_sqlite_prepare_one`.
- `acquire_stmt` / `release_stmt` -> `xmp_sqlite_acquire_stmt` / `xmp_sqlite_release_stmt`.
- `dup_text_column` -> `xmp_sqlite_dup_text_column`, using the stricter archive rule:

```c
*out = NULL;
if (sqlite3_column_type(stmt, col) == SQLITE_NULL) {
    if (required) {
        return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
    }
    return XMP_OK;
}
const unsigned char *text = sqlite3_column_text(stmt, col);
int bytes = sqlite3_column_bytes(stmt, col);
if (!text || bytes < 0) {
    return xmp_sqlite_fail(err, XMP_UNAVAILABLE);
}
```

Allocate `bytes + 1`, copy, NUL-terminate, return `XMP_NO_MEMORY` via `xmp_err_no_memory(err)` on allocation failure.

- [ ] **Step 2: Remove the duplicate definitions and update call sites**

Delete from each of `xmp_sqlite_archive.c`, `xmp_sqlite_room.c`, and `xmp_sqlite_admin.c`:
- `bind_rc` (or `static xmp_status bind_rc`)
- `prepare_one` / `prepare_one_room` / `prepare_one_admin`
- `acquire_stmt` / `acquire_room_stmt` / `acquire_admin_stmt`
- `release_stmt` / `release_room_stmt` / `release_admin_stmt`
- `dup_text_column`

Replace every call with the corresponding `xmp_sqlite_*` helper name.

Verify no local copies remain:

Run: `rg -n "static .*\\b(bind_rc|dup_text_column|acquire_.*stmt|release_.*stmt|prepare_one)" src/sqlite`

Expected: no matches.

- [ ] **Step 3: Build and run the suite**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass for both order variants; behavior is unchanged except the unified NULL-text handling.

- [ ] **Step 4: Commit**

```sh
git add src/sqlite/xmp_sqlite_internal.h src/sqlite/xmp_sqlite.c src/sqlite/xmp_sqlite_archive.c src/sqlite/xmp_sqlite_room.c src/sqlite/xmp_sqlite_admin.c
git commit -m "refactor: share sqlite adapter statement helpers"
```

---

### Task 10: Allow NULL nick with `NICK_SET` when deleting or outcasting

**Files:**
- Modify: `src/sqlite/xmp_sqlite_room.c` (`xmp_sqlite_room_set_affiliation`)
- Test: `tests/contract_room.c`

**Interfaces:**
- Consumes: `xmp_room_set_affiliation` argument validation and `XMP_AFF_NONE` delete path.
- Produces: nick validation applies only when the nick would be stored, i.e. `affiliation != XMP_AFF_NONE && affiliation != XMP_AFF_OUTCAST`.

- [ ] **Step 1: Write the failing test**

In `tests/contract_room.c`, add and register:

```c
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
```

Register in `xmp_contract_room`:

```c
failures += test_affiliation_delete_and_outcast_ignore_null_nick(b) != 0;
```

- [ ] **Step 2: Run the test and verify it fails**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl -R '^(xmp_contract_sqlite|xmp_alt_contract)$' --output-on-failure`

Expected: FAIL because `xmp_room_set_affiliation` returns `XMP_INVALID_ARGUMENT` for `NICK_SET` with `NULL` nick.

- [ ] **Step 3: Fix the validation condition**

In `src/sqlite/xmp_sqlite_room.c`, change the validation in `xmp_sqlite_room_set_affiliation` from:

```c
(nick_action == XMP_NICK_SET && !nick)
```

to:

```c
(nick_action == XMP_NICK_SET && !nick &&
 affiliation != XMP_AFF_NONE && affiliation != XMP_AFF_OUTCAST)
```

The existing `XMP_AFF_NONE` delete branch and `XMP_AFF_OUTCAST` nick-clearing branch remain unchanged.

- [ ] **Step 4: Run the suite and verify it passes**

Run: `cmake --build build/wsl && ctest --test-dir build/wsl --output-on-failure`

Expected: all six tests pass.

- [ ] **Step 5: Commit**

```sh
git add src/sqlite/xmp_sqlite_room.c tests/contract_room.c
git commit -m "fix: ignore null nick when deleting or outcasting affiliation"
```

---

### Task 11: Clarify README UID lookup error wording

**Files:**
- Modify: `README.md`

**Interfaces:**
- Consumes: existing documented behavior tested by `tests/contract_archive.c` (`xmp_exists`, `xmp_redact`, `xmp_page`, `xmp_append`).
- Produces: README UID bullet that distinguishes `XMP_NOT_FOUND` (page cursor/filter) from `XMP_OK` plus `false` (exists/redact) and insert (append).

- [ ] **Step 1: Edit the README bullet**

Replace the UID-format bullet in `README.md` under **Limits and behavior notes** with:

> - **UID format:** canonical lower-case UUIDv4 text, 36 characters (`8-4-4-4-12`, version nibble `4`, variant `8..b`), stored in `char[XMP_UID_BUF]` (37 bytes). `xmp_new_uid` generates them. Malformed ids return `XMP_INVALID_ARGUMENT`. A well-formed id absent from the archive returns `XMP_NOT_FOUND` only when used as a `xmp_page` cursor (`rsm_after`, `rsm_before`) or filter id (`filter_ids`, `filter_after_id`, `filter_before_id`); `xmp_exists` and `xmp_redact` return `XMP_OK` with `false`, and `xmp_append` inserts it.

- [ ] **Step 2: Verify wording against the contract tests**

Run: `rg -n "XMP_NOT_FOUND|XMP_OK" README.md tests/contract_archive.c`

Expected: README matches the tested behaviors (page returns `XMP_NOT_FOUND` for missing cursor/filter ids; `test_redact_unknown_returns_false` and `test_append_rejects_invalid_arguments` cover the other operations).

- [ ] **Step 3: Commit**

```sh
git add README.md
git commit -m "docs: clarify missing-uid behavior in README"
```

---

## Final Verification

After all tasks are committed:

- [ ] Run the WSL canonical suite from Global Constraints; expected: all six tests pass with `-Werror`.
- [ ] Run the Windows ARM64/MSVC configure, build and ctest commands from Global Constraints; expected: all six tests pass.
- [ ] Optionally run the sanitizer build with `-fsanitize=address,undefined` and `ASAN_OPTIONS=detect_leaks=1`; expected: all tests pass with no leaks or memory errors.
- [ ] Run `git status --short` and confirm only intended source, test, and documentation files changed; build directories stay untracked/ignored.
