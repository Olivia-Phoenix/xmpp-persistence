# xmpp-persistence

A C11 persistence library for XMPP message archives (including a pending
offline-message flag and a hidden-row column), room state and room archives,
and per-owner MAM preferences. It implements the specification in
[`docs/xmpp-persistence-spec.md`](docs/xmpp-persistence-spec.md): ordered
message archives with paginated MAM queries, a pending offline-message flag and
claim operation, redaction cascade, trim and purge, generational room state,
orphan administration and graft, the roster store, and MAM preferences, behind
one public handle/transaction API with an SQLite adapter.

**Status: implemented.** The public API, SQLite adapter and test suite are
complete; `XMP_VERSION_STRING` is `0.1.0`.

## Layout

- `include/xmpp_persistence.h` — public API: values, errors, transactions,
  archive, room and administration operations
- `include/xmpp_persistence_sqlite.h` — SQLite adapter constructor
- `src/` — library implementation and SQLite adapter (`src/sqlite/`)
- `../xmpp-sqlite/` (sibling checkout, `XMPP_SQLITE_DIR`) — shared
  `xmpp_sqlite` target owning the SQLite 3.55.0 amalgamation and connection
  helpers
- `tests/` — CTest suite
- `docs/xmpp-persistence-spec.md` — specification (source of truth)
- [`docs/superpowers/plans/2026-12-24-xmpp-persistence.md`](docs/superpowers/plans/2026-12-24-xmpp-persistence.md) — implementation plan
- [`../Research/2026-12-27-madrigal-messaging-design.md`](../Research/2026-12-27-madrigal-messaging-design.md) — schema v4 offline pending flag and `xmp_offline_take` design (§1)
- [`../Research/2026-12-27-madrigal-messaging-plan.md`](../Research/2026-12-27-madrigal-messaging-plan.md) — implementation plan for that slice (Tasks 1–2)
- [`../Research/2026-12-29-madrigal-mam-prefs-disco-design.md`](../Research/2026-12-29-madrigal-mam-prefs-disco-design.md) — schema v5 MAM preferences tables and store design (§1)

## Build

Requires a C11 compiler, CMake 3.16 or newer (CMake 3.25 or newer for the CMake
presets), and (on POSIX) a threads library. No system SQLite is used.

The build uses committed CMake presets (`CMakePresets.json`): Clang 18 + Ninja on WSL/Linux and
Visual Studio 2022 MSVC ARM64 on Windows, with warnings treated as errors. Both platforms expect
the pinned dependency prefix provisioned by the sibling `xmpp-build` repository: run
`../xmpp-build/scripts/provision-deps.sh` in WSL/Linux (`$HOME/.local/xmpp-deps`) or
`../xmpp-build/scripts/provision-deps.ps1` on Windows
(`C:\Users\Olivi\Dev\deps\msvc-arm64`).

WSL/Linux (from WSL bash):

```sh
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug --output-on-failure
```

The other Linux presets are `linux-release` (asserts kept on), `linux-asan` (ASan+UBSan) and
`linux-tsan` (TSan); substitute the preset name in all three commands.

Windows ARM64 with Visual Studio 2022 (from PowerShell):

```powershell
cmake --preset win-debug
cmake --build --preset win-debug
ctest --preset win-debug --output-on-failure
```

Options:

- `XMP_BUILD_TESTS` (ON) — build the CTest suite
- `XMP_WARNINGS` (ON) — `-Wall -Wextra -Wpedantic` or `/W4`
- `XMP_WARNINGS_AS_ERRORS` (OFF) — add `-Werror` or `/WX`

The suite currently registers seven tests: `xmp_scaffold`, `xmp_sqlite_open`,
`xmp_migrations_header_ascii`, `xmp_contract_sqlite`, `xmp_alt_contract`,
`xmp_sqlite_helpers`, and `xmp_internal`.

## SQLite dependency

No system SQLite is used. SQLite 3.55.0 and the connection and statement
helpers come from the sibling `xmpp-sqlite` checkout, located through the
`XMPP_SQLITE_DIR` CMake cache path (default `../xmpp-sqlite`). This library
links the shared static target `xmpp_sqlite` privately. That target compiles
the amalgamation with `SQLITE_THREADSAFE=1`, `SQLITE_OMIT_LOAD_EXTENSION`,
`SQLITE_DQS=0`, `SQLITE_DEFAULT_FOREIGN_KEYS=1` (and
`SQLITE_DEFAULT_FILE_PERMISSIONS=0600` on POSIX). `sqlite3.h` is not part of
the public headers.

## Usage

Include `xmpp_persistence.h` for the API and `xmpp_persistence_sqlite.h` for the
SQLite adapter constructor. All operations are synchronous and do no network
I/O. Every `out` parameter is zeroed on error, and free functions accept
`NULL` or an already-zeroed object. `err` may be `NULL`.

```c
#include "xmpp_persistence.h"
#include "xmpp_persistence_sqlite.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
    xmp_error err;
    xmp_persistence *p = NULL;
    xmp_error_clear(&err);

    if (xmp_sqlite_open("server.sqlite3", &p, &err) != XMP_OK) {
        fprintf(stderr, "open failed (%d)\n", (int)err.code);
        return 1;
    }

    /* Claim or fetch a room and append a message in one write commit. */
    xmp_txn *tx = NULL;
    if (xmp_write_begin(p, &tx, &err) != XMP_OK) {
        fprintf(stderr, "write_begin failed (%d)\n", (int)err.code);
        xmp_close(p);
        return 1;
    }
    {
        xmp_room room;
        bool created = false;
        char uid[XMP_UID_BUF];
        xmp_append_result appended;
        memset(&room, 0, sizeof(room));

        xmp_status st = xmp_room_claim(
            tx, "harfleur@chat.shakespeare.lit", "bard@shakespeare.lit",
            1790000000000LL, 60000, &room, &created, &err);
        if (st == XMP_OK) {
            st = xmp_new_uid(p, uid, &err);
        }
        if (st == XMP_OK) {
            static const char stanza[] =
                "<message type='groupchat'><body>hello</body></message>";
            xmp_new_message msg;
            memset(&msg, 0, sizeof(msg));
            msg.kind = XMP_KIND_GROUPCHAT;
            msg.with_jid = "bard@shakespeare.lit";
            msg.ts = 1790000000000LL;
            msg.stanza.data = (const uint8_t *)stanza;
            msg.stanza.len = sizeof(stanza) - 1;
            msg.body = "hello";
            msg.offline = false; /* true marks a pending offline message */
            /* room.archive is "<room bare JID>#<generation>". */
            st = xmp_append(tx, room.archive, uid, &msg, &appended, &err);
        }
        if (st == XMP_OK) {
            /* Commit before emitting or acking the stanza. */
            st = xmp_commit(tx, &err); /* always consumes tx, even on failure */
        } else {
            xmp_rollback(tx);
        }
        xmp_room_free(&room);
        if (st != XMP_OK) {
            fprintf(stderr, "write failed (%d)\n", (int)err.code);
            xmp_close(p);
            return 1; /* do not emit or ack without a committed write */
        }
    }

    /* Read a page from a snapshot; page data is heap-owned. */
    if (xmp_read_begin(p, &tx, &err) == XMP_OK) {
        xmp_room room;
        bool found = false;
        memset(&room, 0, sizeof(room));
        if (xmp_room_get(tx, "harfleur@chat.shakespeare.lit", &room, &found,
                         &err) == XMP_OK && found) {
            xmp_archive_query q;
            xmp_archive_page page;
            memset(&q, 0, sizeof(q));
            memset(&page, 0, sizeof(page));
            q.limit = 50;
            q.rsm_last_page = true;
            if (xmp_page(tx, room.archive, &q, &page, &err) == XMP_OK) {
                printf("%zu message(s)\n", page.count);
                xmp_archive_page_free(&page);
            }
            xmp_room_free(&room);
        }
        xmp_rollback(tx); /* read transaction: releases the snapshot */
    }

    xmp_close(p);
    return 0;
}
```

Callers must commit a write transaction before emitting or acking a stanza
(D7), and must not hold a write transaction across network I/O, an await, or a
stream write: do the I/O outside the transaction so other writers are not
blocked.

`xmp_commit` and `xmp_rollback` consume the transaction handle. `xmp_commit`
also consumes it when it returns an error (it rolls back first), so never call
`xmp_rollback` on the same pointer after a failed commit.

`xmp_close` releases the handle, but an open transaction keeps the backend and
process lock alive until it is committed or rolled back; the transaction remains
usable after the handle is closed.

`xmp_new_message.offline` marks a row as pending offline delivery for its
archive. `xmp_new_message.hidden` may be set only together with `offline`
(`hidden = true` with `offline = false` is `XMP_INVALID_ARGUMENT`): a hidden
row is invisible to `xmp_page` and `xmp_bounds` (including `complete` and
archive metadata bounds), is still delivered once by `xmp_offline_take`, and is
deleted when that take claims or skips it. `xmp_offline_take(tx, archive,
max_items, max_bytes, out, err)` claims pending rows of one archive in `seq`
order inside a write transaction, clears `offline` on non-hidden rows (and
deletes hidden rows) before returning, and reports `complete` true iff no
pending row (hidden or not) remains for the archive. `max_items` is clamped to
`XMP_MAX_PAGE` (1000); stanza-less (redacted) pending rows are skipped without
counting (non-hidden rows are cleared, hidden rows are deleted); the first
returnable row is returned even when it alone exceeds `max_bytes`. Claimed
non-hidden rows remain ordinary archive rows for
`xmp_page`/`xmp_bounds`/`xmp_redact`/`xmp_trim`; hidden rows stay ordinary for
`xmp_exists`/`xmp_redact`/`xmp_trim`/`xmp_purge_archive`; claim-then-emit is
at-most-once, so callers commit a claimed batch before emitting it.

Per-owner MAM preferences live in `xmp_mam_prefs` (`default_pref` is
`XMP_MAM_DEFAULT_ALWAYS`, `XMP_MAM_DEFAULT_NEVER` or `XMP_MAM_DEFAULT_ROSTER`;
`always` and `never` are `xmp_string_list`s) and are released with
`xmp_mam_prefs_free`. `xmp_mam_prefs_get(tx, owner, out, found, err)` works in
read or write transactions: when no row is stored it returns `XMP_OK` with
`*found = false`, default `ALWAYS` and empty lists; otherwise `*found = true`
with both lists sorted ascending by `jid`. `xmp_mam_prefs_set(tx, owner, prefs,
err)` requires a write transaction, rejects invalid arguments/enum/empty jids
with `XMP_INVALID_ARGUMENT`, collapses duplicate input jids, and atomically
replaces the owner's default and both lists (an input with entries in both
lists is accepted by the store). Owner and JID strings are opaque to the store.

`xmp_room_list` and `xmp_orphan_list` are the callable spellings for the
operations whose names collide with their result typedefs; the header maps them
to `xmp_room_list_op` / `xmp_orphan_list_op` through function-like macros.
Function pointers, symbol bindings and `dlsym` must use the
`xmp_room_list_op` / `xmp_orphan_list_op` names directly.

## SQLite adapter guarantees

Opening a path with `xmp_sqlite_open`:

- **Durability:** `journal_mode=WAL` and `synchronous=FULL` by default. A
  message is treated as accepted when its write commits (D7), so a committed
  transaction must survive power loss; WAL's default `NORMAL` could lose the
  last commit. `xmp_sqlite_open_with_sync()` lets a caller explicitly select
  `XMP_SQLITE_SYNC_NORMAL` for the whole handle when that tradeoff is
  acceptable.
- **Foreign keys:** `foreign_keys=ON` on every write and read connection.
- **Busy handling:** `busy_timeout=5000` on every connection. A `SQLITE_BUSY`
  that escapes the timeout maps to `XMP_UNAVAILABLE`; there is no retry loop
  beyond SQLite's timeout.
- **Single process:** an exclusive lock file derived from the canonical
  database path (resolving relative paths and symlinks) is held for the lifetime
  of the persistence handle. A second process (or a second open of the same
  file in the same process) fails to open with `XMP_UNAVAILABLE`; a dangling
  symlink path is refused with `XMP_UNAVAILABLE`.
- **Schema version:** `PRAGMA user_version` is `5`; a database with
  `user_version` newer than `5` or negative is refused with `XMP_UNAVAILABLE`.
  Fresh databases run all embedded migrations in order, each in its own
  transaction (`0001_init` → `0002_generation_ledger` → `0003_roster` →
  `0004_offline` → `0005_mam_prefs`). Existing databases upgrade through the
  chain (`1 → 2 → 3 → 4 → 5`, `2 → 3 → 4 → 5`, `3 → 4 → 5`, `4 → 5`); schema
  v4 adds `messages.offline INTEGER NOT NULL DEFAULT 0` and the partial index
  `ix_messages_offline (archive, seq) WHERE offline = 1`, with existing rows
  defaulting to `offline = 0`. Schema v5 adds the `mam_prefs` and
  `mam_pref_jids` tables and `messages.hidden INTEGER NOT NULL DEFAULT 0`, with
  existing rows defaulting to `hidden = 0`.
- **Integrity check:** debug builds (`NDEBUG` not defined) run
  `PRAGMA integrity_check` at open and refuse a database that does not report
  `ok`.
- **Transactions:** one serialized write connection (`BEGIN IMMEDIATE`, guarded
  by a mutex) and read-only connections reused from a per-handle pool (up to
  eight idle), each read transaction using one snapshot (`BEGIN DEFERRED`,
  `query_only=ON`); the read snapshot is taken on the first read statement, not
  necessarily at `xmp_read_begin`. Write operations called inside a read
  transaction return `XMP_INVALID_ARGUMENT` and mutate nothing.
- **Files:** WAL mode creates `<path>-wal` and `<path>-shm` beside the database
  file; keep them together with the library-managed lock file beside the
  canonical database path (`<canonical-path>.lock`).

## Limits and behavior notes

- **No automatic retention:** nothing trims or purges on a timer. `xmp_trim`
  and `xmp_purge_archive` are primitives a job or admin path can call.
- **Room archives are generational:** a room's archive id is
  `<room bare JID>#<decimal generation>`. `xmp_room_destroy` and
  `xmp_room_sweep_expired` delete room state only; the generation's message
  rows and mirror rows survive as **orphans** under the old archive id.
  `room_generations` records one row per issued generation; the per-JID
  high-water mark is `MAX(generation)` and is never reset, so a later
  `xmp_room_claim` starts an empty archive at `MAX(generation) + 1`. Orphans are listed by
  `xmp_orphan_list`, deleted with `xmp_orphan_delete`, or reattached to the
  live room with `xmp_room_graft` (which preserves stored timestamps, so a
  grafted archive is ordered by archive order and may be timestamp
  non-monotonic). Administration derives orphan candidates only from
  `room_generations`, never by parsing archive ids: a hand-written or legacy
  `messages` row whose archive is not in `room_generations` stays invisible to
  `xmp_orphan_list` and the orphan-delete/graft guards.
- **Redaction keeps rows:** `xmp_redact` clears `stanza` and `body` on the
  named row and cascades to mirror rows that reference it, but keeps the row
  with its `uid`, `ts` and `with_jid`. The uid remains usable as a cursor and
  in filters; `stanza.data == NULL` on a page item means the row is redacted.
- **Page size:** `xmp_page` requires a non-zero `limit` and clamps it to
  `XMP_MAX_PAGE` (1000). `xmp_append` requires a non-empty stanza blob
  (`stanza.len > 0`). `xmp_offline_take` requires a write transaction, a
  non-empty archive and `max_items >= 1`, `max_bytes >= 1`, clamps `max_items`
  to `XMP_MAX_PAGE` (1000), and returns the `xmp_archive_page` shape; a
  duplicate-uid append returns `stored = false` and leaves the existing row's
  `offline` and `hidden` flags untouched.
- **Offline pending rows:** `xmp_new_message.offline = true` stores a row that
  `xmp_offline_take` can claim for its archive. Non-hidden offline rows are
  ordinary rows for every other operation (`xmp_page`, `xmp_bounds`,
  `xmp_redact`, `xmp_trim`, `xmp_purge_archive`); redaction clears
  `stanza`/`body` but not `offline`, so a later take clears and skips the row.
- **Hidden offline rows:** `xmp_new_message.hidden = true` is valid only with
  `offline = true` and marks a pending row to be delivered once and then
  deleted. Hidden rows are excluded from `xmp_page` (unfiltered and dynamic
  queries, forward and backward) and `xmp_bounds`, so an archive with only
  hidden rows has no bounds and returns an empty `complete` page. `xmp_offline_take`
  still delivers them in `seq` order and deletes them after the scan; `complete`
  counts remaining hidden pending rows. Hidden rows remain ordinary for
  `xmp_exists`, `xmp_redact`, `xmp_trim`, `xmp_purge_archive` and
  cursor/filter id resolution.
- **MAM preferences:** `mam_prefs` is keyed by `owner` (`default_pref` one of
  `always`/`never`/`roster`) and `mam_pref_jids` is keyed by `(owner, list,
  jid)` with `list` one of `always`/`never` and a cascading foreign key to
  `mam_prefs(owner)`. `xmp_mam_prefs_get` returns defaults with `found = false`
  when no row exists and sorts each list by `jid` ascending; `xmp_mam_prefs_set`
  is write-transaction only and atomically replaces the owner's default and both
  lists (old JIDs are removed, duplicate inputs collapse, and an input with the
  same JID in both lists is accepted by the store). `messages.hidden` is added
  by schema v5 with default `0` for every existing row; `hidden = 1` is stored
  only for pending offline rows (`xmp_new_message.hidden` requires `offline`)
  and hides them from pages and bounds until `xmp_offline_take` deletes them.
- **Filter ids:** `xmp_page` accepts at most `XMP_MAX_PAGE` (1000) `filter_ids`
  entries; larger queries return `XMP_INVALID_ARGUMENT`.
- **Room configuration:** `xmp_room_set_config` and `xmp_room_configure` accept
  at most `XMP_MAX_ROOM_FIELDS` (256) fields; larger sheets return
  `XMP_INVALID_ARGUMENT`.
- **Configuration readback:** `xmp_room_get_config` reads a room's stored
  configuration fields ordered by `var`. `FORM_TYPE` is not stored as a
  configuration variable; a missing room is `XMP_NOT_FOUND` (`room`), and an
  existing room with no fields returns an empty list.
- **UID format:** canonical lower-case UUIDv4 text, 36 characters
  (`8-4-4-4-12`, version nibble `4`, variant `8..b`), stored in
  `char[XMP_UID_BUF]` (37 bytes). `xmp_new_uid` generates them. Malformed ids
  return `XMP_INVALID_ARGUMENT`. A well-formed id absent from the archive
  returns `XMP_NOT_FOUND` only when used as a `xmp_page` cursor (`rsm_after`,
  `rsm_before`) or filter id (`filter_ids`, `filter_after_id`,
  `filter_before_id`); `xmp_exists` and `xmp_redact` return `XMP_OK` with
  `false`, and `xmp_append` inserts it.
- **Archive id format:** a user archive id is the account's canonical bare JID;
  a room archive id is `<room bare JID>#<decimal generation>`. Archive ids are
  opaque to callers and are never parsed back; the generation never appears on
  the wire (stanza-id `by` stays the room's bare JID).
- **No cross-archive caller queries:** `xmp_page`, `xmp_bounds`, `xmp_exists`,
  `xmp_redact`, `xmp_trim` and `xmp_purge_archive` operate on one archive.
  Administration operations (`xmp_orphan_list`, `xmp_orphan_delete`,
  `xmp_room_graft`) are the deliberate exception: they enumerate or re-key
  room archives by `(room, generation)`, not by parsing archive ids.
- **Deliberately not persisted:** occupant lists, session state, ack counters,
  replay buffers, resumption timers and S2S queues live outside this library.

## License

MIT + NO CLAUDE License (MITNC-1.0). See [LICENSE](LICENSE).
