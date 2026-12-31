#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif

#include "xmpp_persistence_async.h"

#include "regionq.h"
#include "xmp_internal.h"
#include "xmpp_platform.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

typedef struct xmp_async_cond {
#ifdef _WIN32
    CONDITION_VARIABLE cv;
#else
    pthread_cond_t cv;
#endif
} xmp_async_cond;

typedef struct xmp_async_wait {
    xp_mutex mu;
    xmp_async_cond cv;
    bool notified;
} xmp_async_wait;

typedef struct xmp_async_request {
    uint64_t token;
    uint32_t consumer_id;
    uint32_t op;
    size_t response_cap;
    size_t payload_len;
    const void *payload;
} xmp_async_request;

struct xmp_async_completion {
    rq_arena *arena;
    uint64_t token;
    uint32_t consumer_id;
    uint32_t executor;
    xmp_async_op op;
    xmp_status status;
    xmp_error error;
    const void *payload;
    size_t payload_len;
};

struct xmp_async_response {
    rq_arena *arena;
    size_t payload_base;
    size_t capacity;
    size_t used;
    const void *payload;
    size_t payload_len;
};

typedef struct xmp_async_executor {
    struct xmp_async_service *svc;
    uint32_t index;
    xmp_async_wait wait;
#ifdef _WIN32
    HANDLE thread;
#else
    pthread_t thread;
#endif
    bool thread_started;
    size_t consumer_cursor;
} xmp_async_executor;

typedef struct xmp_async_consumer {
    xmp_async_service *svc;
    uint32_t id;
    xmp_async_wake_fn wake;
    void *wake_ctx;
    rq_ring *req_rings;
    rq_ring *done_rings;
    size_t *pending;
    size_t reader_cursor;
    size_t poll_cursor;
    struct xmp_async_consumer *next;
} xmp_async_consumer;

struct xmp_async_service {
    xmp_persistence *p;
    xmp_async_config config;
    size_t exec_count;
    unsigned request_cap;
    unsigned completion_cap;
    size_t outstanding_limit;
    xmp_async_executor *executors;
    xp_mutex mu;
    xmp_async_cond shutdown_cv;
    xmp_async_consumer *consumers;
    bool stopping;
    bool shutdown_started;
    bool shutdown_done;
};

static void cond_init(xmp_async_cond *c)
{
#ifdef _WIN32
    InitializeConditionVariable(&c->cv);
#else
    (void)pthread_cond_init(&c->cv, NULL);
#endif
}

static void cond_destroy(xmp_async_cond *c)
{
#ifdef _WIN32
    (void)c;
#else
    (void)pthread_cond_destroy(&c->cv);
#endif
}

static void cond_wait(xmp_async_cond *c, xp_mutex *m)
{
#ifdef _WIN32
    (void)SleepConditionVariableSRW(&c->cv, m, INFINITE, 0);
#else
    (void)pthread_cond_wait(&c->cv, m);
#endif
}

static void cond_broadcast(xmp_async_cond *c)
{
#ifdef _WIN32
    WakeAllConditionVariable(&c->cv);
#else
    (void)pthread_cond_broadcast(&c->cv);
#endif
}

static void wait_init(xmp_async_wait *w)
{
    xp_mutex_init(&w->mu);
    cond_init(&w->cv);
    w->notified = false;
}

static void wait_destroy(xmp_async_wait *w)
{
    cond_destroy(&w->cv);
    xp_mutex_destroy(&w->mu);
}

/* Caller holds svc->mu. */
static void executor_signal(xmp_async_executor *ex)
{
    xp_mutex_lock(&ex->wait.mu);
    ex->wait.notified = true;
    cond_broadcast(&ex->wait.cv);
    xp_mutex_unlock(&ex->wait.mu);
}

static void executor_wait(xmp_async_executor *ex)
{
    xp_mutex_lock(&ex->wait.mu);
    if (!ex->wait.notified) {
        cond_wait(&ex->wait.cv, &ex->wait.mu);
    }
    ex->wait.notified = false;
    xp_mutex_unlock(&ex->wait.mu);
}

static size_t align_up(size_t value, size_t align)
{
    return (value + align - 1u) & ~(align - 1u);
}

/* Creates a completion arena: completion header first, then a 64-byte aligned
 * payload area with the caller-requested response capacity. */
static rq_arena *completion_arena_new(size_t response_cap,
                                      xmp_async_completion **out_comp,
                                      xmp_async_response *out_resp)
{
    const size_t extra = 160u;
    if (response_cap >
        SIZE_MAX - sizeof(xmp_async_completion) - extra) {
        return NULL;
    }
    size_t need = sizeof(xmp_async_completion) + response_cap + extra;
    rq_arena *arena = rq_arena_new(need);
    if (!arena) {
        return NULL;
    }
    xmp_async_completion *comp = rq_alloc(arena, sizeof(*comp), 8);
    if (!comp) {
        rq_arena_destroy(arena);
        return NULL;
    }
    memset(comp, 0, sizeof(*comp));
    comp->arena = arena;
    rq_set_root(arena, comp);
    if (out_resp) {
        size_t pad = (64u - (rq_used(arena) % 64u)) % 64u;
        if (pad > 0 && !rq_alloc(arena, pad, 8)) {
            rq_arena_destroy(arena);
            return NULL;
        }
        memset(out_resp, 0, sizeof(*out_resp));
        out_resp->arena = arena;
        out_resp->payload_base = rq_used(arena);
        out_resp->capacity = response_cap;
    }
    *out_comp = comp;
    return arena;
}

static xmp_async_consumer *find_consumer_locked(xmp_async_service *svc,
                                                 uint32_t consumer_id)
{
    for (xmp_async_consumer *c = svc->consumers; c; c = c->next) {
        if (c->id == consumer_id) {
            return c;
        }
    }
    return NULL;
}

static void post_completion(xmp_async_service *svc, xmp_async_executor *ex,
                            uint32_t consumer_id, rq_arena *comp_arena)
{
    bool destroy = false;

    xp_mutex_lock(&svc->mu);
    xmp_async_consumer *consumer = find_consumer_locked(svc, consumer_id);
    if (!consumer) {
        destroy = true;
    } else {
        rq_arena *to_send = comp_arena;
        int rc = rq_handoff(&consumer->done_rings[ex->index], &to_send);
        if (rc != 0) {
            destroy = true;
        } else if (consumer->wake) {
            consumer->wake(consumer->wake_ctx);
        }
    }
    xp_mutex_unlock(&svc->mu);
    if (destroy) {
        rq_arena_destroy(comp_arena);
    }
}

/* Caller holds svc->mu; picks the next queued request for executor ex in
 * round-robin consumer order (FIFO within each consumer's SPSC ring). */
static rq_arena *take_request_locked(xmp_async_service *svc,
                                     xmp_async_executor *ex)
{
    size_t count = 0;
    for (xmp_async_consumer *c = svc->consumers; c; c = c->next) {
        count++;
    }
    if (count == 0) {
        return NULL;
    }
    size_t start = ex->consumer_cursor % count;
    ex->consumer_cursor++;
    xmp_async_consumer *c = svc->consumers;
    for (size_t i = 0; i < start && c; i++) {
        c = c->next;
    }
    for (size_t n = 0; n < count && c; n++) {
        rq_arena *arena = rq_accept(&c->req_rings[ex->index]);
        if (arena) {
            return arena;
        }
        c = c->next ? c->next : svc->consumers;
    }
    return NULL;
}

static void cancel_request(xmp_async_service *svc, xmp_async_executor *ex,
                           rq_arena *req_arena)
{
    xmp_async_request *req = rq_root(req_arena);
    if (!req) {
        return;
    }
    xmp_async_completion *comp = NULL;
    rq_arena *comp_arena = completion_arena_new(0, &comp, NULL);
    if (!comp_arena) {
        return;
    }
    comp->token = req->token;
    comp->consumer_id = req->consumer_id;
    comp->executor = ex->index;
    comp->op = (xmp_async_op)req->op;
    comp->status = XMP_UNAVAILABLE;
    xmp_err_set(&comp->error, XMP_UNAVAILABLE);
    post_completion(svc, ex, req->consumer_id, comp_arena);
}

static void executor_drain_cancellations(xmp_async_service *svc,
                                         xmp_async_executor *ex)
{
    for (;;) {
        xp_mutex_lock(&svc->mu);
        rq_arena *req_arena = take_request_locked(svc, ex);
        xp_mutex_unlock(&svc->mu);
        if (!req_arena) {
            break;
        }
        cancel_request(svc, ex, req_arena);
        rq_arena_destroy(req_arena);
    }
}

static void execute_request(xmp_async_service *svc, xmp_async_executor *ex,
                            rq_arena *req_arena)
{
    xmp_async_request *req = rq_root(req_arena);
    if (!req) {
        return;
    }
    xmp_async_completion *comp = NULL;
    xmp_async_response resp;
    memset(&resp, 0, sizeof(resp));
    rq_arena *comp_arena =
        completion_arena_new(req->response_cap, &comp, &resp);
    if (!comp_arena) {
        xmp_async_completion *fallback = NULL;
        rq_arena *fallback_arena =
            completion_arena_new(0, &fallback, NULL);
        if (fallback_arena) {
            fallback->token = req->token;
            fallback->consumer_id = req->consumer_id;
            fallback->executor = ex->index;
            fallback->op = (xmp_async_op)req->op;
            fallback->status = XMP_NO_MEMORY;
            xmp_err_no_memory(&fallback->error);
            post_completion(svc, ex, req->consumer_id, fallback_arena);
        }
        return;
    }
    comp->token = req->token;
    comp->consumer_id = req->consumer_id;
    comp->executor = ex->index;
    comp->op = (xmp_async_op)req->op;

    xmp_txn *tx = NULL;
    xmp_error errbuf;
    xmp_error_clear(&errbuf);
    xmp_status status;
    if (req->op == (uint32_t)XMP_ASYNC_OP_WRITE) {
        status = xmp_write_begin(svc->p, &tx, &errbuf);
    } else {
        status = xmp_read_begin(svc->p, &tx, &errbuf);
    }
    if (status != XMP_OK || !tx) {
        if (tx) {
            xmp_rollback(tx);
        }
        if (status == XMP_OK) {
            status = XMP_UNAVAILABLE;
            xmp_err_set(&errbuf, status);
        }
        comp->status = status;
        comp->error = errbuf;
        if (comp->error.code == XMP_OK) {
            comp->error.code = status;
        }
        post_completion(svc, ex, req->consumer_id, comp_arena);
        return;
    }

    xmp_async_request_view view;
    memset(&view, 0, sizeof(view));
    view.token = req->token;
    view.consumer_id = req->consumer_id;
    view.executor = ex->index;
    view.op = (xmp_async_op)req->op;
    view.payload = req->payload;
    view.payload_len = req->payload_len;
    view.response_cap = req->response_cap;
    status = svc->config.exec(svc->config.exec_ctx, &view, tx, &resp,
                              &errbuf);

    if (status == XMP_OK) {
        xmp_error commit_err;
        xmp_error_clear(&commit_err);
        xmp_status commit_status = xmp_commit(tx, &commit_err);
        if (commit_status != XMP_OK) {
            comp->status = commit_status;
            comp->error = commit_err;
            if (comp->error.code == XMP_OK) {
                comp->error.code = commit_status;
            }
        } else {
            comp->status = XMP_OK;
            xmp_error_clear(&comp->error);
        }
    } else {
        xmp_rollback(tx);
        comp->status = status;
        comp->error = errbuf;
        if (comp->error.code == XMP_OK) {
            comp->error.code = status;
        }
    }
    comp->payload = resp.payload;
    comp->payload_len = resp.payload_len;
    post_completion(svc, ex, req->consumer_id, comp_arena);
}

static void executor_run(xmp_async_executor *ex)
{
    xmp_async_service *svc = ex->svc;

    for (;;) {
        rq_arena *req_arena = NULL;
        bool stopping;
        xp_mutex_lock(&svc->mu);
        stopping = svc->stopping;
        if (!stopping) {
            req_arena = take_request_locked(svc, ex);
        }
        xp_mutex_unlock(&svc->mu);
        if (req_arena) {
            execute_request(svc, ex, req_arena);
            rq_arena_destroy(req_arena);
            continue;
        }
        if (stopping) {
            executor_drain_cancellations(svc, ex);
            break;
        }
        executor_wait(ex);
    }
}

#ifdef _WIN32
static DWORD WINAPI executor_thread_entry(LPVOID vp)
{
    executor_run((xmp_async_executor *)vp);
    return 0;
}
#else
static void *executor_thread_entry(void *vp)
{
    executor_run((xmp_async_executor *)vp);
    return NULL;
}
#endif

static bool executor_start(xmp_async_executor *ex)
{
#ifdef _WIN32
    ex->thread = CreateThread(NULL, 0, executor_thread_entry, ex, 0, NULL);
    if (!ex->thread) {
        return false;
    }
#else
    if (pthread_create(&ex->thread, NULL, executor_thread_entry, ex) != 0) {
        return false;
    }
#endif
    ex->thread_started = true;
    return true;
}

static void executor_join(xmp_async_executor *ex)
{
    if (!ex->thread_started) {
        return;
    }
#ifdef _WIN32
    (void)WaitForSingleObject(ex->thread, INFINITE);
    (void)CloseHandle(ex->thread);
    ex->thread = NULL;
#else
    (void)pthread_join(ex->thread, NULL);
#endif
    ex->thread_started = false;
}

void xmp_async_config_init(xmp_async_config *config)
{
    if (!config) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->reader_threads = 1;
    config->request_ring_cap = XMP_ASYNC_DEFAULT_RING_CAP;
    config->completion_ring_cap = XMP_ASYNC_DEFAULT_RING_CAP;
}

static bool valid_ring_cap(size_t cap)
{
    if (cap < 2 || cap > XMP_ASYNC_MAX_RING_CAP) {
        return false;
    }
    return (cap & (cap - 1u)) == 0;
}

xmp_status xmp_async_service_new(xmp_persistence *p,
                                 const xmp_async_config *config,
                                 xmp_async_service **out, xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    if (!p || !config || !config->exec || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (config->reader_threads < 1 ||
        config->reader_threads > XMP_ASYNC_MAX_READERS) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    size_t req_cap = config->request_ring_cap;
    size_t done_cap = config->completion_ring_cap;
    if (req_cap == 0) {
        req_cap = XMP_ASYNC_DEFAULT_RING_CAP;
    }
    if (done_cap == 0) {
        done_cap = XMP_ASYNC_DEFAULT_RING_CAP;
    }
    if (!valid_ring_cap(req_cap) || !valid_ring_cap(done_cap)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }

    xmp_async_service *svc = calloc(1, sizeof(*svc));
    if (!svc) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    svc->p = p;
    svc->config = *config;
    svc->request_cap = (unsigned)req_cap;
    svc->completion_cap = (unsigned)done_cap;
    svc->outstanding_limit = req_cap < done_cap ? req_cap : done_cap;
    svc->exec_count = 1u + config->reader_threads;
    svc->executors = calloc(svc->exec_count, sizeof(*svc->executors));
    if (!svc->executors) {
        free(svc);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    xp_mutex_init(&svc->mu);
    cond_init(&svc->shutdown_cv);
    for (size_t i = 0; i < svc->exec_count; i++) {
        xmp_async_executor *ex = &svc->executors[i];
        ex->svc = svc;
        ex->index = (uint32_t)i;
        ex->thread_started = false;
        ex->consumer_cursor = 0;
        wait_init(&ex->wait);
    }

    for (size_t i = 0; i < svc->exec_count; i++) {
        if (!executor_start(&svc->executors[i])) {
            xp_mutex_lock(&svc->mu);
            svc->stopping = true;
            for (size_t j = 0; j < i; j++) {
                executor_signal(&svc->executors[j]);
            }
            xp_mutex_unlock(&svc->mu);
            for (size_t j = 0; j < i; j++) {
                executor_join(&svc->executors[j]);
            }
            for (size_t j = 0; j < svc->exec_count; j++) {
                wait_destroy(&svc->executors[j].wait);
            }
            cond_destroy(&svc->shutdown_cv);
            xp_mutex_destroy(&svc->mu);
            free(svc->executors);
            free(svc);
            xmp_err_set(err, XMP_UNAVAILABLE);
            return XMP_UNAVAILABLE;
        }
    }
    *out = svc;
    return XMP_OK;
}

xmp_status xmp_async_service_shutdown(xmp_async_service *svc)
{
    if (!svc) {
        return XMP_INVALID_ARGUMENT;
    }
    xp_mutex_lock(&svc->mu);
    if (svc->shutdown_done) {
        xp_mutex_unlock(&svc->mu);
        return XMP_OK;
    }
    if (svc->shutdown_started) {
        while (!svc->shutdown_done) {
            cond_wait(&svc->shutdown_cv, &svc->mu);
        }
        xp_mutex_unlock(&svc->mu);
        return XMP_OK;
    }
    svc->shutdown_started = true;
    svc->stopping = true;
    for (size_t i = 0; i < svc->exec_count; i++) {
        executor_signal(&svc->executors[i]);
    }
    xp_mutex_unlock(&svc->mu);

    for (size_t i = 0; i < svc->exec_count; i++) {
        executor_join(&svc->executors[i]);
    }

    xp_mutex_lock(&svc->mu);
    svc->shutdown_done = true;
    cond_broadcast(&svc->shutdown_cv);
    xp_mutex_unlock(&svc->mu);
    return XMP_OK;
}

static void consumer_free_contents(xmp_async_consumer *consumer)
{
    xmp_async_service *svc = consumer->svc;
    size_t exec_count = svc->exec_count;
    for (size_t i = 0; i < exec_count; i++) {
        rq_arena *arena;
        while ((arena = rq_accept(&consumer->req_rings[i])) != NULL) {
            rq_arena_destroy(arena);
        }
        while ((arena = rq_accept(&consumer->done_rings[i])) != NULL) {
            rq_arena_destroy(arena);
        }
        rq_ring_destroy(&consumer->req_rings[i]);
        rq_ring_destroy(&consumer->done_rings[i]);
    }
    free(consumer->req_rings);
    free(consumer->done_rings);
    free(consumer->pending);
    consumer->req_rings = NULL;
    consumer->done_rings = NULL;
    consumer->pending = NULL;
}

void xmp_async_service_destroy(xmp_async_service *svc)
{
    if (!svc) {
        return;
    }
    (void)xmp_async_service_shutdown(svc);
    xp_mutex_lock(&svc->mu);
    while (svc->consumers) {
        xmp_async_consumer *c = svc->consumers;
        svc->consumers = c->next;
        consumer_free_contents(c);
        free(c);
    }
    xp_mutex_unlock(&svc->mu);
    for (size_t i = 0; i < svc->exec_count; i++) {
        wait_destroy(&svc->executors[i].wait);
    }
    cond_destroy(&svc->shutdown_cv);
    xp_mutex_destroy(&svc->mu);
    free(svc->executors);
    free(svc);
}

xmp_status xmp_async_consumer_new(xmp_async_service *svc,
                                  uint32_t consumer_id,
                                  xmp_async_wake_fn wake, void *wake_ctx,
                                  xmp_async_consumer **out, xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    if (!svc || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    xmp_async_consumer *consumer = calloc(1, sizeof(*consumer));
    if (!consumer) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    consumer->svc = svc;
    consumer->id = consumer_id;
    consumer->wake = wake;
    consumer->wake_ctx = wake_ctx;
    consumer->reader_cursor = 0;
    consumer->poll_cursor = 0;
    consumer->next = NULL;
    size_t exec_count = svc->exec_count;
    consumer->req_rings = calloc(exec_count, sizeof(*consumer->req_rings));
    consumer->done_rings = calloc(exec_count, sizeof(*consumer->done_rings));
    consumer->pending = calloc(exec_count, sizeof(*consumer->pending));
    if (!consumer->req_rings || !consumer->done_rings ||
        !consumer->pending) {
        free(consumer->req_rings);
        free(consumer->done_rings);
        free(consumer->pending);
        free(consumer);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    size_t initialized = 0;
    for (; initialized < exec_count; initialized++) {
        if (rq_ring_init(&consumer->req_rings[initialized],
                         svc->request_cap) != 0 ||
            rq_ring_init(&consumer->done_rings[initialized],
                         svc->completion_cap) != 0) {
            break;
        }
    }
    if (initialized != exec_count) {
        for (size_t i = 0; i <= initialized && i < exec_count; i++) {
            if (i < initialized ||
                consumer->req_rings[i].slot != NULL) {
                rq_ring_destroy(&consumer->req_rings[i]);
            }
            if (i < initialized ||
                consumer->done_rings[i].slot != NULL) {
                rq_ring_destroy(&consumer->done_rings[i]);
            }
        }
        free(consumer->req_rings);
        free(consumer->done_rings);
        free(consumer->pending);
        free(consumer);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    xp_mutex_lock(&svc->mu);
    if (svc->stopping) {
        xp_mutex_unlock(&svc->mu);
        consumer_free_contents(consumer);
        free(consumer);
        xmp_err_set(err, XMP_WRONG_STATE);
        return XMP_WRONG_STATE;
    }
    if (find_consumer_locked(svc, consumer_id)) {
        xp_mutex_unlock(&svc->mu);
        consumer_free_contents(consumer);
        free(consumer);
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    consumer->next = svc->consumers;
    svc->consumers = consumer;
    xp_mutex_unlock(&svc->mu);
    *out = consumer;
    return XMP_OK;
}

void xmp_async_consumer_destroy(xmp_async_consumer *consumer)
{
    if (!consumer) {
        return;
    }
    xmp_async_service *svc = consumer->svc;
    xp_mutex_lock(&svc->mu);
    xmp_async_consumer **pp = &svc->consumers;
    while (*pp && *pp != consumer) {
        pp = &(*pp)->next;
    }
    if (*pp == consumer) {
        *pp = consumer->next;
    }
    consumer_free_contents(consumer);
    xp_mutex_unlock(&svc->mu);
    free(consumer);
}

uint32_t xmp_async_consumer_id(const xmp_async_consumer *consumer)
{
    return consumer ? consumer->id : 0;
}

xmp_status xmp_async_submit(xmp_async_consumer *consumer, xmp_async_op op,
                            uint64_t token, const void *payload,
                            size_t payload_len, size_t response_cap,
                            xmp_error *err)
{
    if (err) {
        xmp_error_clear(err);
    }
    if (!consumer) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (op != XMP_ASYNC_OP_READ && op != XMP_ASYNC_OP_WRITE) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (payload_len > 0 && payload == NULL) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (payload_len > SIZE_MAX - sizeof(xmp_async_request)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (payload_len > XMP_ASYNC_MAX_REQUEST_PAYLOAD ||
        response_cap > XMP_ASYNC_MAX_RESPONSE_CAP) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }

    xmp_async_service *svc = consumer->svc;
    xp_mutex_lock(&svc->mu);
    if (svc->stopping) {
        xp_mutex_unlock(&svc->mu);
        xmp_err_set(err, XMP_WRONG_STATE);
        return XMP_WRONG_STATE;
    }
    size_t ex_index;
    if (op == XMP_ASYNC_OP_WRITE) {
        ex_index = 0;
    } else {
        ex_index = 1u +
                   (consumer->reader_cursor % svc->config.reader_threads);
    }
    if (consumer->pending[ex_index] >= svc->outstanding_limit) {
        xp_mutex_unlock(&svc->mu);
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    size_t cap = sizeof(xmp_async_request) + payload_len;
    rq_arena *arena = rq_arena_new(cap);
    if (!arena) {
        xp_mutex_unlock(&svc->mu);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    xmp_async_request *req = rq_alloc(arena, sizeof(*req), 8);
    void *copy = NULL;
    if (req && payload_len > 0) {
        copy = rq_alloc(arena, payload_len, 8);
        if (!copy) {
            req = NULL;
        }
    }
    if (!req) {
        rq_arena_destroy(arena);
        xp_mutex_unlock(&svc->mu);
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    memset(req, 0, sizeof(*req));
    req->token = token;
    req->consumer_id = consumer->id;
    req->op = (uint32_t)op;
    req->response_cap = response_cap;
    req->payload_len = payload_len;
    if (payload_len > 0 && copy) {
        memcpy(copy, payload, payload_len);
    }
    req->payload = copy;
    rq_set_root(arena, req);
    rq_arena *to_send = arena;
    int rc = rq_handoff(&consumer->req_rings[ex_index], &to_send);
    if (rc != 0) {
        rq_arena_destroy(arena);
        xp_mutex_unlock(&svc->mu);
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    consumer->pending[ex_index]++;
    if (op == XMP_ASYNC_OP_READ) {
        consumer->reader_cursor++;
    }
    executor_signal(&svc->executors[ex_index]);
    xp_mutex_unlock(&svc->mu);
    return XMP_OK;
}

xmp_async_completion *xmp_async_consumer_poll(xmp_async_consumer *consumer)
{
    if (!consumer) {
        return NULL;
    }
    xmp_async_service *svc = consumer->svc;
    xmp_async_completion *result = NULL;
    xp_mutex_lock(&svc->mu);
    for (size_t n = 0; n < svc->exec_count; n++) {
        size_t idx = (consumer->poll_cursor + n) % svc->exec_count;
        rq_arena *arena = rq_accept(&consumer->done_rings[idx]);
        if (arena) {
            xmp_async_completion *comp = rq_root(arena);
            if (comp) {
                result = comp;
                if (consumer->pending[idx] > 0) {
                    consumer->pending[idx]--;
                }
            } else {
                rq_arena_destroy(arena);
            }
            consumer->poll_cursor = (idx + 1) % svc->exec_count;
            break;
        }
    }
    xp_mutex_unlock(&svc->mu);
    return result;
}

uint64_t xmp_async_completion_token(const xmp_async_completion *c)
{
    return c ? c->token : 0;
}

uint32_t xmp_async_completion_consumer_id(const xmp_async_completion *c)
{
    return c ? c->consumer_id : 0;
}

uint32_t xmp_async_completion_executor(const xmp_async_completion *c)
{
    return c ? c->executor : 0;
}

xmp_async_op xmp_async_completion_op(const xmp_async_completion *c)
{
    return c ? c->op : XMP_ASYNC_OP_READ;
}

xmp_status xmp_async_completion_status(const xmp_async_completion *c)
{
    return c ? c->status : XMP_UNAVAILABLE;
}

const xmp_error *xmp_async_completion_error(const xmp_async_completion *c)
{
    return c ? &c->error : NULL;
}

const void *xmp_async_completion_payload(const xmp_async_completion *c,
                                         size_t *len)
{
    if (len) {
        *len = 0;
    }
    if (!c || !c->payload) {
        return NULL;
    }
    if (len) {
        *len = c->payload_len;
    }
    return c->payload;
}

void xmp_async_completion_release(xmp_async_completion *c)
{
    if (!c) {
        return;
    }
    rq_arena *arena = c->arena;
    if (arena) {
        rq_arena_destroy(arena);
    }
}

void *xmp_async_response_alloc(xmp_async_response *resp, size_t size,
                               size_t align)
{
    if (!resp || !resp->arena) {
        return NULL;
    }
    if (align < 8) {
        align = 8;
    }
    if ((align & (align - 1u)) != 0 || align > 64) {
        return NULL;
    }
    if (size > SIZE_MAX - 7u) {
        return NULL;
    }
    size_t sz8 = (size + 7u) & ~(size_t)7u;
    if (resp->used > SIZE_MAX - (align - 1u)) {
        return NULL;
    }
    size_t aligned = align_up(resp->used, align);
    if (aligned < resp->used || aligned > resp->capacity) {
        return NULL;
    }
    if (sz8 > resp->capacity - aligned) {
        return NULL;
    }
    void *p = rq_alloc(resp->arena, size, align);
    if (!p) {
        return NULL;
    }
    resp->used = aligned + sz8;
    return p;
}

void *xmp_async_response_alloc_payload(xmp_async_response *resp, size_t len)
{
    if (!resp) {
        return NULL;
    }
    void *p = xmp_async_response_alloc(resp, len, 8);
    if (!p) {
        return NULL;
    }
    resp->payload = p;
    resp->payload_len = len;
    return p;
}

xmp_status xmp_async_response_set_payload(xmp_async_response *resp,
                                          const void *data, size_t len)
{
    if (!resp) {
        return XMP_INVALID_ARGUMENT;
    }
    if (len == 0) {
        resp->payload = NULL;
        resp->payload_len = 0;
        return XMP_OK;
    }
    if (!data) {
        return XMP_INVALID_ARGUMENT;
    }
    void *p = xmp_async_response_alloc(resp, len, 8);
    if (!p) {
        return XMP_NO_MEMORY;
    }
    memcpy(p, data, len);
    resp->payload = p;
    resp->payload_len = len;
    return XMP_OK;
}

size_t xmp_async_response_capacity(const xmp_async_response *resp)
{
    return resp ? resp->capacity : 0;
}

size_t xmp_async_response_used(const xmp_async_response *resp)
{
    return resp ? resp->used : 0;
}
