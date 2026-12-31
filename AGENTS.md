# AGENTS.md — xmpp-persistence

C11 persistence library for XMPP message archives (including the pending
offline-message flag), room state, orphan administration and the RFC 6121
roster/pending-subscription store, implementing
`docs/xmpp-persistence-spec.md`; implementation plan is
`docs/superpowers/plans/2026-12-24-xmpp-persistence.md`. SQLite 3.55.0 and the
connection/statement helpers come from sibling `xmpp-sqlite` (`XMPP_SQLITE_DIR`,
default `../xmpp-sqlite`), linked PRIVATE; no vendored copy here and no system SQLite
dependency. `xp_mutex` comes from sibling `xmpp-platform` (`XMPP_PLATFORM_DIR`,
default `../xmpp-platform`, linked PRIVATE). `rq_arena`/`rq_ring` come from sibling
`regionq` (`XMPP_REGIONQ_DIR`, default `../regionq`, `RQ_BUILD_TESTS OFF`, linked
PRIVATE; no regionq type in headers). Local-only repo, no remote.

- **Presets:** `linux-debug`, `linux-release`, `linux-asan`, `linux-tsan` and
  `win-debug`, all with `XMP_WARNINGS_AS_ERRORS=ON`. From the repo: `cmake --preset <p>`,
  `cmake --build --preset <p>`, `ctest --preset <p> --timeout 60 --output-on-failure`
  (9 tests); or run `../xmpp-build/scripts/run-tests.sh` / `run-tests.ps1`.
  Keep `cmake_minimum_required(VERSION 3.16)`; helper paths use `$<TARGET_FILE:...>`
  compile definitions so single- and multi-config generators both work. The
  `linux-tsan` test preset sets
  `TSAN_OPTIONS=suppressions=${sourceDir}/scripts/tsan-suppressions.txt` for the
  documented SQLite WAL-index TSAN false positives (same list as `xmpp-auth`).
- **Tests:** `xmp_scaffold`, `xmp_sqlite_open`, `xmp_migrations_header_ascii`,
  `xmp_contract_sqlite`, `xmp_alt_contract`, `xmp_sqlite_helpers`, `xmp_internal`,
  `xmp_concurrency`, `xmp_async` (async DB service; `tests/test_async.c`). Contract tests
  (`tests/contract_*.c`) must stay backend-agnostic: no `sqlite3.h`, no `seq`, and run
  unchanged against both the integer-key and text-order SQLite variants. Contract
  tests (`tests/contract_*.c`) include only public headers; the archive test validates
  the canonical UID shape locally. `tests/contract_roster.c` (`xmp_contract_roster`)
  implements the roster cases and is called by both `xmp_contract_sqlite` and
  `xmp_alt_contract`; `tests/contract_archive.c` adds the offline-flag and
  `xmp_offline_take` contract cases (both variants); `tests/contract_prefs.c`
  (`xmp_contract_prefs`) covers the MAM preference store in both variants; the
  original seven tests stay 7 (add `xmp_concurrency` as the eighth).
- **Roster store (schema v3):** public types `xmp_roster_subscription`
  (`XMP_ROSTER_NONE`/`TO`/`FROM`/`BOTH`), `xmp_roster_item` (`jid`, nullable
  `name`, sorted unique `groups`, `subscription`, `ask_subscribe`), `xmp_roster_items`
  (sorted by `jid`), and free helpers `xmp_roster_item_free` /
  `xmp_roster_items_free`. Eight operations: `xmp_roster_get`, `xmp_roster_list`,
  `xmp_roster_set`, `xmp_roster_remove`, `xmp_roster_set_state`,
  `xmp_roster_pending_add`, `xmp_roster_pending_remove`, `xmp_roster_pending_list`.
  Owner/contact strings are opaque to the store (callers pass canonical bare
  JIDs); outputs are zeroed on entry and error. Reads work in read or write
  transactions; `set`/`remove`/`set_state`/`pending_add`/`pending_remove` require
  a write transaction (`XMP_INVALID_ARGUMENT` on read tx). `set` preserves stored
  `subscription`/`ask_subscribe` on existing items, replaces the group set
  (non-empty inputs, deduped and sorted), and stores `NULL`/`""` name as SQL
  NULL; `remove` cascades groups, is idempotent, and leaves pending inbound
  requests alone; `set_state` on an absent item returns `XMP_NOT_FOUND` with
  `kind = XMP_NF_ITEM` and `id = contact` (invalid enum → `XMP_INVALID_ARGUMENT`);
  pending inbound requests are a separate list/table. Schema `0003_roster.sql`
  adds `roster_items` PK `(owner, contact)`, `roster_groups` PK `(owner, contact,
  grp)` with FK to `roster_items` `ON DELETE CASCADE`, and `roster_pending_in` PK
  `(owner, contact)`. New `src/sqlite/xmp_sqlite_roster.c` holds cached
  prepared statements (`prepare_roster`/`finalize_roster`), backend ops,
  `xmp_api.c` wrappers and `xmp_values.c` frees; `tests/test_sqlite_open.c`
  checks the three roster tables.
- **Offline pending flag (schema v4):** `xmp_new_message` gains a trailing
  `bool offline` (false stores an ordinary archive row; true marks the row
  pending offline delivery for its archive); `xmp_append` stores it and a
  duplicate uid leaves the existing row's flag untouched (`stored = false`,
  stored ts returned). `xmp_offline_take(tx, archive, max_items, max_bytes,
  out, err)` (public header `include/xmpp_persistence.h`) requires a write
  transaction (`XMP_INVALID_ARGUMENT` on read tx, NULL tx/out, NULL/empty
  archive, `max_items == 0` or `max_bytes == 0`); `max_items` is clamped to
  the page maximum (1000). It selects rows with `offline = 1` for `archive` in
  `seq` order, claiming at most `max_items` and at most `max_bytes` of stored
  stanza bytes, always returning the first returnable row even when it alone
  exceeds `max_bytes`; non-hidden pending rows with no stanza (redacted) are
  cleared and skipped without counting, while hidden ones are skipped and
  deleted; non-hidden claimed rows have `offline` cleared after the SELECT
  statement is reset, inside the caller's transaction (at-most-once
  delivery). `out` has the `xmp_archive_page` shape (`uid`, `ts`, `with_jid`,
  `body`, stanza copy); `complete` is true iff no pending row remains for the
  archive after the call (empty queue/missing archive -> empty, `complete =
  true`); `has_items`/`first_uid`/`last_uid` describe the returned items; on
  error `out` is zeroed and the caller rolls back. Non-hidden offline rows are
  ordinary rows for `xmp_page`/`xmp_bounds`/`xmp_redact`/`xmp_trim` (hidden
  rows are excluded from page/bounds; see the hidden-row bullet below). Schema
  `0004_offline.sql` adds `messages.offline INTEGER NOT NULL DEFAULT 0` and
  partial index `ix_messages_offline (archive, seq) WHERE offline = 1`.
  Existing rows upgrade with `offline = 0`; `tests/test_sqlite_open.c` has a
  v3→v4 upgrade preserving rows and the v2→v4 upgrade test
  (`test_upgrade_v2_offline_flag`: row survives with `offline = 0`, newly
  appended offline row = 1, roster tables/column/index present).
- **MAM preferences (schema v5):** public types `xmp_mam_default`
  (`XMP_MAM_DEFAULT_ALWAYS`/`NEVER`/`ROSTER`) and `xmp_mam_prefs` (`default_pref`,
  `always`, `never` `xmp_string_list`s), free helper `xmp_mam_prefs_free`, and
  two operations: `xmp_mam_prefs_get(tx, owner, out, found, err)` (read or write
  tx; outputs zeroed on entry/error; absent row returns `XMP_OK`, `found =
  false`, default `ALWAYS`, empty lists; present row returns `found = true`
  with lists ordered by `jid ASC`) and `xmp_mam_prefs_set(tx, owner, prefs,
  err)` (write tx only; NULL/invalid arguments, empty owner, invalid enum,
  list with NULL/empty item or NULL items, read tx → `XMP_INVALID_ARGUMENT`;
  atomically replaces the owner row and both lists inside a savepoint; old jids
  for the owner are deleted; duplicate input jids collapse via `INSERT OR
  IGNORE`; the same jid in both lists is accepted by the store). Owner/JID
  strings are opaque. Schema `0005_mam_prefs.sql` adds `mam_prefs(owner PRIMARY
  KEY, default_pref CHECK IN ('always','never','roster'))`, `mam_pref_jids(owner,
  list CHECK IN ('always','never'), jid, PRIMARY KEY(owner, list, jid), FK owner
  → mam_prefs(owner) ON DELETE CASCADE)`, and `messages.hidden INTEGER NOT NULL
  DEFAULT 0`. New `src/sqlite/xmp_sqlite_prefs.c` holds cached prepared
  statements (`prepare_prefs`/`finalize_prefs`), `xmp_api.c` wrappers and
  `xmp_values.c` free. `XMP_SQLITE_SCHEMA_VERSION` is 5: fresh DB applies
  0001→0002→0003→0004→0005, v1 upgrades `1→2→3→4→5`, v2 `2→3→4→5`, v3
  `3→4→5`, v4 applies 0005; negative/newer (6) versions are refused; existing
  rows upgrade with `offline = 0` and `hidden = 0`. `tests/test_sqlite_open.c`
  expects `user_version` 5, the `mam_prefs`/`mam_pref_jids` tables,
  `messages.hidden` default 0, a v4→v5 upgrade preserving rows/settings
  (`test_upgrade_v4_to_v5`), v2/v3/v4 upgrade rows with `hidden = 0`, a v1
  upgrade with prefs set/get round-trip, and the earlier upgrade tests now
  expecting version 5.
- **Hidden offline rows (schema v5):** `xmp_new_message` gains a trailing
  `bool hidden` after `offline`. `hidden = true` with `offline = false` is
  `XMP_INVALID_ARGUMENT` (nothing stored); `xmp_append` stores `hidden = 1`
  only for a pending offline row, and a duplicate uid leaves the existing
  row's `hidden`/`offline` flags untouched. `xmp_page` (unfiltered ASC/DESC and
  the dynamic filtered/kinds/RSM SQL) and `xmp_bounds` ignore `hidden = 1`
  rows: they never count toward `complete`, `first`/`last`, or bounds, and an
  archive with only hidden rows has no bounds and returns an empty complete
  page. `xmp_offline_take` still scans and returns hidden pending rows in
  `seq` order; after the scan statement is reset, every claimed and skipped
  uid runs `DELETE FROM messages WHERE uid = ?1 AND hidden = 1`
  (`stmt_offline_delete_hidden`) and then `UPDATE messages SET offline = 0
  WHERE uid = ?1 AND hidden = 0` (`stmt_offline_clear`), so hidden rows are
  deleted after delivery and non-hidden rows keep the offline clear.
  `complete` and `SQL_OFFLINE_MORE` still count remaining hidden and
  non-hidden pending rows. `xmp_exists`, `xmp_redact`, `xmp_trim`,
  `xmp_purge_archive` and cursor/filter id resolution treat hidden rows as
  ordinary rows (lookup/redact/trim/purge by uid/archive unchanged; hidden rows
  are never wire-visible); `xmp_archive_page_free` simply frees returned pages.
- **Platform shim:** local `src/xmp_platform.c`/`.h` were removed; `xp_mutex` is
  used in `src/sqlite/xmp_sqlite_internal.h`/`xmp_sqlite.c`. `test_sqlite_open`,
  `test_alt_contract`, and `test_internal` link `xmpp_platform` explicitly (they
  include `sqlite/xmp_sqlite_internal.h`).
- **Async DB service (advanced API):** `include/xmpp_persistence_async.h` +
  `src/xmp_async.c` add an optional service over a borrowed open handle. One
  dedicated writer thread is the only thread calling
  `xmp_write_begin`/`commit`/`rollback` in service mode; `reader_threads`
  reader threads each run `xmp_read_begin`/commit/rollback per request using
  leased pool connections. Requests are request arenas (token, consumer id, op,
  copied payload) sent over plain SPSC `rq_ring` pairs: one request ring per
  (consumer, executor) and one completion ring per (consumer, executor), where
  executor 0 is the writer and 1..N are readers. Writes are FIFO per consumer;
  reads dispatch round-robin and may complete out of order. Completions are
  owned response arenas carrying status, `xmp_error` (code/kind/id), executor
  and payload bounded by the submitter's `response_cap`
  (`XMP_ASYNC_MAX_RESPONSE_CAP`, `XMP_ASYNC_MAX_REQUEST_PAYLOAD`);
  callback writers use `xmp_async_response_*` helpers only. Callback returns
  `XMP_OK` then commit must succeed before an OK completion is posted; other
  returns roll back, and begin/commit/read-lease failures propagate in status/
  error (`err.code` normalized to the status if unset). Per-(consumer, executor)
  outstanding window is min(request, completion ring caps), so completion rings
  cannot overflow; full window/ring -> `XMP_UNAVAILABLE`. Optional consumer wake
  callback runs under the service registry lock after posting (fast,
  thread-safe, no service calls). Shutdown stops submits (`XMP_WRONG_STATE`),
  lets claimed in-flight requests finish/commit or rollback, posts
  `XMP_UNAVAILABLE` cancellation completions for queued requests, joins threads
  and is idempotent; remaining completions stay pollable/releasable. Order:
  shutdown -> drain/release completions -> consumer_destroy ->
  service_destroy (destroy also cleans still-attached consumers). Consumer
  destroy frees its unconsumed completions/queued requests and late completions
  for it are dropped. `tests/test_async.c` covers round trips, per-consumer
  writer FIFO, concurrent readers with exclusive-lease proof, error/rollback/
  commit-failure mapping, response-capacity/OOM/full-window rejection, multiple
  consumers/wakes, shutdown with in-flight+queued requests, destroy ordering and
  concurrent stress (ASan/TSan clean).
- **Boundaries:** callers include only `include/xmpp_persistence.h` /
  `xmpp_persistence_sqlite.h` (and the additive advanced
  `xmpp_persistence_async.h` for the async service); `sqlite3.h` comes from
  `xmpp-sqlite/third_party/sqlite/` and is used only under `src/sqlite/` and
  SQLite-specific tests. `seq` is internal ordering only. `room_get_config` is an
  intentional API extension beyond spec §4.3.
- **Header quirk:** `xmp_room_list` and `xmp_orphan_list` types collide with the
  operation names, so the exported functions are `xmp_room_list_op` /
  `xmp_orphan_list_op` with compatibility macros for call spelling; function pointers
  or bindings must use the `_op` names.
- **Runtime invariants:** one process per DB via exclusive `<path>.lock`; one
  serialized writer plus per-read-transaction connections; WAL is verified at open;
  `xmp_sqlite_open()` uses `synchronous=FULL` (deliberate for D7) and
  `xmp_sqlite_open_with_sync()` also accepts `XMP_SQLITE_SYNC_NORMAL` (can
  lose recent commits on power loss/OS crash), `foreign_keys=ON`,
  `busy_timeout=5000`, `user_version=5`. Commit before emit/ack; never hold a
  write txn across network I/O.
- **Threading contract:** one write transaction at a time on the writer
  connection: `xmp_write_begin()` holds `impl->mutex` from `BEGIN IMMEDIATE`
  until `xmp_commit()`/`xmp_rollback()` on the same thread, so concurrent
  writers block and cached writer statements are never touched concurrently.
  Each `xmp_read_begin()` leases one read-only `query_only` connection
  exclusively from the `xs_pool` (`impl->shared`); reader operations prepare
  per-transaction statements on that leased connection, so concurrent read
  transactions never share a connection or prepared statement. `xmp_read_begin`,
  `xmp_commit`, and `xmp_rollback` are safe from multiple threads when each
  thread uses its own `xmp_txn`; a single `xmp_txn` must never cross threads or
  be committed/rolled back from another thread. A successful read commit or
  rollback returns the lease to the pool; a failed read or write commit rolls
  back, discards a failed reader lease, consumes/frees `tx`, releases the writer
  mutex if held, and propagates `XMP_UNAVAILABLE`/error in `err` (never returns
  success after a failed commit). Open transactions keep the backend alive via
  `impl` refcount after `xmp_close()`; callers must not close a handle
  concurrently with `xmp_read_begin`/`xmp_write_begin` on that same handle.
  `tests/test_concurrency.c` (`xmp_concurrency`) runs 4 reader threads
  (filtered pages, filter-id pages, roster, prefs reads) against one writer
  committing message/roster/prefs transactions, tracks active read leases to
  prove uniqueness, checks writer serialization with two writer threads, and
  covers failed read-commit status propagation and lease discard under TSan/ASan.
  The async DB service (`xmp_async`) relies on this contract: only its writer
  thread touches the writer transaction path; readers lease exclusive
  connections per read transaction; no transaction/connection crosses threads.
  Callers using the service must not start write transactions on the borrowed
  handle from other threads, and must keep the handle open until after
  `xmp_async_service_destroy()`.
