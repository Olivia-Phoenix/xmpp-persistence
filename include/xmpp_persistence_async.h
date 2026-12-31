#ifndef XMPP_PERSISTENCE_ASYNC_H
#define XMPP_PERSISTENCE_ASYNC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "xmpp_persistence.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Async DB service (advanced/internal API).
 *
 * Additive layer over an open, borrowed xmp_persistence handle. It owns one
 * dedicated writer thread and reader_threads reader threads:
 *   - Every WRITE request is executed on the writer thread, which is the only
 *     thread that calls xmp_write_begin/commit/rollback on the borrowed
 *     handle. In service mode no other thread may start a write transaction on
 *     that handle.
 *   - Every READ request is executed on one of the reader threads using
 *     xmp_read_begin and the per-transaction leased reader connection;
 *     xmp_commit/rollback return or discard the lease. No transaction,
 *     reader connection or writer connection is shared across threads.
 *   - The handle is borrowed: the caller keeps p open until after
 *     xmp_async_service_destroy() (and after all consumers are destroyed).
 *
 * Threading and delivery model:
 *   - Each request is an rq_arena allocated by xmp_async_submit() on the
 *     producer (consumer) thread, carrying the completion token, consumer id,
 *     op kind and copied payload. It travels through one plain SPSC rq_ring
 *     per (consumer, executor): executor 0 is the writer, 1..reader_threads
 *     are readers.
 *   - Each completion is an rq_arena allocated on the executor thread,
 *     carrying status, xmp_error (including kind/id), token, consumer id,
 *     executor index and the arena-copied response payload. It travels
 *     through one plain SPSC rq_ring per (consumer, executor) in the reverse
 *     direction.
 *   - Writes from one consumer are processed in submission (FIFO) order on
 *     the writer. Reads are dispatched round-robin over the reader threads
 *     and may complete out of submission order. Completions are posted to a
 *     consumer's completion rings in execution order per executor.
 *   - A write commits before its completion is posted: commit success is
 *     required for an XMP_OK completion on XMP_OK callback return. Callback
 *     failure rolls the transaction back; commit failure propagates the
 *     commit error/status; read commit/lease failure is propagated the same
 *     way. If a callback returns non-OK without setting err->code, the
 *     service normalizes err->code to the returned status.
 *   - xmp_async_submit() enforces a per-(consumer, executor) outstanding
 *     window of min(request_ring_cap, completion_ring_cap), so a completion
 *     ring can never overflow; a full window/ring returns XMP_UNAVAILABLE.
 *     Response payloads are written only through xmp_async_response_* helpers
 *     into the completion arena bounded by the submitter's response_cap.
 *
 * Wake callback:
 *   - A consumer may supply a wake callback, invoked after a completion is
 *     posted (e.g. xp_io_wake(ctx) in a game/XMPP server loop). It runs on an
 *     executor thread while the service registration lock is held; it must be
 *     thread-safe, fast, non-blocking and must not call any xmp_async_* API.
 *     Its ctx must remain valid until the consumer is destroyed.
 *
 * Ownership and shutdown policy:
 *   - Consumers are owned by the caller but registered with the service. A
 *     consumer handle has one submitter role and one poller role (normally the
 *     same thread); do not call submit concurrently from two threads on one
 *     consumer, and do not submit/poll concurrently with its destroy.
 *   - xmp_async_service_shutdown() stops accepting submissions (submits then
 *     return XMP_WRONG_STATE), lets already-claimed in-flight transactions
 *     finish normally (commit/rollback as appropriate), completes every
 *     queued-but-unstarted request with a clean cancellation completion
 *     (status XMP_UNAVAILABLE, err.code XMP_UNAVAILABLE, empty payload),
 *     joins all executor threads and returns. It is idempotent and must not
 *     be called from an executor callback. Pending completions remain
 *     pollable/releasable after shutdown.
 *   - Typical order: shutdown -> poll/release remaining completions ->
 *     xmp_async_consumer_destroy -> xmp_async_service_destroy.
 *     xmp_async_consumer_destroy() releases any unconsumed completions and
 *     queued requests still owned by that consumer; if the service is still
 *     running, late completions for that consumer are dropped safely.
 *     xmp_async_service_destroy() calls shutdown if needed and then destroys
 *     any consumers still attached (their handles become invalid).
 *   - xmp_async_completion_release() must be called exactly once for every
 *     completion returned by xmp_async_consumer_poll(); payload and error
 *     pointers are valid only until then.
 */

#define XMP_ASYNC_MAX_READERS 16u
#define XMP_ASYNC_DEFAULT_RING_CAP 64u
#define XMP_ASYNC_MAX_RING_CAP 1048576u
#define XMP_ASYNC_MAX_REQUEST_PAYLOAD ((size_t)16u * 1024u * 1024u)
#define XMP_ASYNC_MAX_RESPONSE_CAP ((size_t)16u * 1024u * 1024u)

typedef struct xmp_async_service xmp_async_service;
typedef struct xmp_async_consumer xmp_async_consumer;
typedef struct xmp_async_completion xmp_async_completion;
typedef struct xmp_async_response xmp_async_response;

typedef enum {
    XMP_ASYNC_OP_READ = 0,
    XMP_ASYNC_OP_WRITE = 1
} xmp_async_op;

/* View of one request, valid only for the duration of the exec callback.
 * payload points into the request arena owned by the executor; it must not be
 * retained after the callback returns. */
typedef struct xmp_async_request_view {
    uint64_t token;
    uint32_t consumer_id;
    uint32_t executor; /* 0 = writer, 1..reader_threads = readers */
    xmp_async_op op;
    const void *payload;
    size_t payload_len;
    size_t response_cap;
} xmp_async_request_view;

/* Executes one operation on an executor thread with an already-open
 * transaction tx of the request's kind. Return XMP_OK to commit; any other
 * status rolls back and is reported in the completion together with *err.
 * Payload/error output must be built via resp or copied into the completion
 * arena; caller-owned pointers must not escape. */
typedef xmp_status (*xmp_async_exec_fn)(void *ctx,
                                        const xmp_async_request_view *req,
                                        xmp_txn *tx,
                                        xmp_async_response *resp,
                                        xmp_error *err);

/* Completion doorbell; see wake callback contract above. */
typedef void (*xmp_async_wake_fn)(void *ctx);

typedef struct xmp_async_config {
    size_t reader_threads;      /* 1..XMP_ASYNC_MAX_READERS */
    size_t request_ring_cap;    /* power of two >= 2; 0 => default 64 */
    size_t completion_ring_cap; /* power of two >= 2; 0 => default 64 */
    xmp_async_exec_fn exec;     /* required */
    void *exec_ctx;
} xmp_async_config;

/* Defaults: reader_threads = 1, ring caps = 64, exec/exec_ctx = NULL. */
void xmp_async_config_init(xmp_async_config *config);

/* Starts the writer + reader executor threads. p is borrowed and must stay
 * open until after xmp_async_service_destroy(). On failure *out = NULL and
 * err is filled. */
xmp_status xmp_async_service_new(xmp_persistence *p,
                                 const xmp_async_config *config,
                                 xmp_async_service **out, xmp_error *err);

/* Stops accepting submissions, completes/cancels outstanding requests and
 * joins all executor threads. Idempotent; safe to call concurrently. Returns
 * XMP_OK (or XMP_INVALID_ARGUMENT for NULL). */
xmp_status xmp_async_service_shutdown(xmp_async_service *svc);

/* Shuts down if needed, destroys any consumers still attached and frees the
 * service. No calls on consumers/service may follow. NULL is a no-op. */
void xmp_async_service_destroy(xmp_async_service *svc);

/* Registers a consumer with a unique consumer_id. wake/wake_ctx may be NULL
 * (poll-only). Fails with XMP_INVALID_ARGUMENT for duplicate ids or invalid
 * arguments, XMP_WRONG_STATE after shutdown. */
xmp_status xmp_async_consumer_new(xmp_async_service *svc,
                                  uint32_t consumer_id,
                                  xmp_async_wake_fn wake, void *wake_ctx,
                                  xmp_async_consumer **out, xmp_error *err);

/* Unregisters and frees the consumer, releasing unconsumed completions and
 * queued requests still owned by it. Do not submit/poll concurrently. */
void xmp_async_consumer_destroy(xmp_async_consumer *consumer);

uint32_t xmp_async_consumer_id(const xmp_async_consumer *consumer);

/* Producer-side submit: allocates and owns a request arena, copies the
 * payload, and hands it to the selected executor (writer for WRITE,
 * round-robin reader for READ). Rejects invalid op/payload, size overflow
 * (XMP_INVALID_ARGUMENT), oversized payload/response_cap (XMP_NO_MEMORY),
 * full window/ring (XMP_UNAVAILABLE) and shutdown (XMP_WRONG_STATE) without
 * leaking an arena. */
xmp_status xmp_async_submit(xmp_async_consumer *consumer, xmp_async_op op,
                            uint64_t token, const void *payload,
                            size_t payload_len, size_t response_cap,
                            xmp_error *err);

/* Consumer-side poll: returns the next owned completion arena (NULL when
 * none is queued). Caller must release it with
 * xmp_async_completion_release(). */
xmp_async_completion *xmp_async_consumer_poll(xmp_async_consumer *consumer);

uint64_t xmp_async_completion_token(const xmp_async_completion *c);
uint32_t xmp_async_completion_consumer_id(const xmp_async_completion *c);
uint32_t xmp_async_completion_executor(const xmp_async_completion *c);
xmp_async_op xmp_async_completion_op(const xmp_async_completion *c);
xmp_status xmp_async_completion_status(const xmp_async_completion *c);
const xmp_error *xmp_async_completion_error(const xmp_async_completion *c);
/* Returns arena-owned response payload (NULL and *len = 0 when absent). */
const void *xmp_async_completion_payload(const xmp_async_completion *c,
                                         size_t *len);
void xmp_async_completion_release(xmp_async_completion *c);

/* Response builder, valid only inside the exec callback. The payload budget
 * is bounded exactly by the submitter's response_cap; exceeding it fails
 * cleanly (NULL / XMP_NO_MEMORY) like an OOM allocation, without partial
 * output. All returned pointers live in the completion arena and remain valid
 * until xmp_async_completion_release(). */
void *xmp_async_response_alloc(xmp_async_response *resp, size_t size,
                               size_t align);
xmp_status xmp_async_response_set_payload(xmp_async_response *resp,
                                          const void *data, size_t len);
void *xmp_async_response_alloc_payload(xmp_async_response *resp, size_t len);
size_t xmp_async_response_capacity(const xmp_async_response *resp);
size_t xmp_async_response_used(const xmp_async_response *resp);

#ifdef __cplusplus
}
#endif

#endif
