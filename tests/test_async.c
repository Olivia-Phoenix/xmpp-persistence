#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sqlite/xmp_sqlite_internal.h"
#include "test_support.h"
#include "xmp_internal.h"
#include "xmpp_persistence_async.h"
#include "xmpp_persistence_sqlite.h"
#include "xmpp_platform.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

enum {
    DEADLINE_MS = 10000,
    CONCURRENT_READERS = 3,
    LOG_CAPACITY = 512
};

typedef struct {
    uint32_t cmd;
    uint32_t arg;
    uint64_t value;
    char text[64];
} test_payload;

typedef struct {
    uint64_t token;
    uint32_t executor;
    uint32_t aux;
    uint64_t value;
} test_resp;

enum {
    CMD_DB_WRITE = 1,
    CMD_DB_READ,
    CMD_LOG_ORDER,
    CMD_GATE_DB,
    CMD_CONCURRENT_READ,
    CMD_ERR_ROLLBACK,
    CMD_ERR_EMPTY,
    CMD_BREAK_WRITE_COMMIT,
    CMD_BREAK_READ_COMMIT,
    CMD_RESP_EXACT,
    CMD_RESP_OVERFLOW,
    CMD_RESP_ALLOC_COPY,
    CMD_ECHO
};

typedef struct {
    xmp_sqlite_impl *impl;
    xp_mutex mu;
    uint64_t log_tokens[LOG_CAPACITY];
    uint32_t log_consumers[LOG_CAPACITY];
    size_t log_count;
    bool log_overflow;
    bool gate_released;
    int gate_entered;
    int active_reads;
    int max_active_reads;
    int readers_expected;
    sqlite3 *active_dbs[8];
    bool barrier_reached;
    bool concurrent_fail;
} test_ctx;

typedef struct {
    xp_mutex mu;
    unsigned count;
} wake_counter;

static void test_sleep_ms(unsigned ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) != 0) {
    }
#endif
}

static void ctx_init(test_ctx *ctx, xmp_sqlite_impl *impl)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->impl = impl;
    xp_mutex_init(&ctx->mu);
    ctx->gate_released = true;
}

static void ctx_destroy(test_ctx *ctx)
{
    xp_mutex_destroy(&ctx->mu);
}

static void wake_counter_init(wake_counter *w)
{
    xp_mutex_init(&w->mu);
    w->count = 0;
}

static void wake_counter_destroy(wake_counter *w)
{
    xp_mutex_destroy(&w->mu);
}

static void wake_increment(wake_counter *w)
{
    xp_mutex_lock(&w->mu);
    w->count++;
    xp_mutex_unlock(&w->mu);
}

static unsigned wake_counter_get(wake_counter *w)
{
    unsigned n;
    xp_mutex_lock(&w->mu);
    n = w->count;
    xp_mutex_unlock(&w->mu);
    return n;
}

static void wake_cb_a(void *vp)
{
    wake_increment((wake_counter *)vp);
}

static void wake_cb_b(void *vp)
{
    wake_increment((wake_counter *)vp);
}

static xmp_status respond_struct(xmp_async_response *resp,
                                 uint64_t token, uint32_t executor,
                                 uint32_t aux, uint64_t value)
{
    test_resp r;
    memset(&r, 0, sizeof(r));
    r.token = token;
    r.executor = executor;
    r.aux = aux;
    r.value = value;
    return xmp_async_response_set_payload(resp, &r, sizeof(r));
}

static void make_uid_str(uint32_t index, char out[XMP_UID_BUF])
{
    xmp_test_uid(out, (unsigned)index);
}

static xmp_status append_message(xmp_txn *tx, uint32_t uid_index,
                                 uint64_t ts, const char *body,
                                 xmp_error *err, bool *stored,
                                 int64_t *stored_ts)
{
    char uid[XMP_UID_BUF];
    char stanza[96];
    make_uid_str(uid_index, uid);
    (void)snprintf(stanza, sizeof(stanza), "<message>%llu</message>",
                   (unsigned long long)ts);
    xmp_new_message m =
        xmp_test_msg("bob@x", (int64_t)ts, stanza, body);
    xmp_append_result ar;
    memset(&ar, 0, sizeof(ar));
    xmp_status status = xmp_append(tx, "alice@x", uid, &m, &ar, err);
    if (status != XMP_OK) {
        return status;
    }
    if (stored) {
        *stored = ar.stored;
    }
    if (stored_ts) {
        *stored_ts = ar.ts;
    }
    return XMP_OK;
}

static xmp_status do_gate_wait(test_ctx *ctx, xmp_error *err)
{
    xp_mutex_lock(&ctx->mu);
    ctx->gate_entered++;
    xp_mutex_unlock(&ctx->mu);
    uint64_t start = xp_wall_ms();
    for (;;) {
        xp_mutex_lock(&ctx->mu);
        bool released = ctx->gate_released;
        xp_mutex_unlock(&ctx->mu);
        if (released) {
            return XMP_OK;
        }
        if (xp_wall_ms() - start > DEADLINE_MS) {
            xmp_err_set(err, XMP_UNAVAILABLE);
            return XMP_UNAVAILABLE;
        }
        test_sleep_ms(1);
    }
}

static xmp_status test_exec(void *vp, const xmp_async_request_view *req,
                            xmp_txn *tx, xmp_async_response *resp,
                            xmp_error *err)
{
    test_ctx *ctx = vp;
    test_payload pl;

    if (!tx) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    if (!req->payload || req->payload_len != sizeof(pl)) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    memcpy(&pl, req->payload, sizeof(pl));

    switch (pl.cmd) {
    case CMD_DB_WRITE: {
        bool stored = false;
        int64_t stored_ts = 0;
        xmp_status status =
            append_message(tx, pl.arg, pl.value, pl.text, err,
                           &stored, &stored_ts);
        if (status != XMP_OK) {
            return status;
        }
        return respond_struct(resp, req->token, req->executor,
                              stored ? 1u : 0u, (uint64_t)stored_ts);
    }
    case CMD_DB_READ: {
        xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
        if (!state || state->is_write) {
            xmp_err_set(err, XMP_UNAVAILABLE);
            return XMP_UNAVAILABLE;
        }
        char uid[XMP_UID_BUF];
        bool exists = false;
        make_uid_str(pl.arg, uid);
        xmp_status status =
            xmp_exists(tx, "alice@x", uid, &exists, err);
        if (status != XMP_OK) {
            return status;
        }
        return respond_struct(resp, req->token, req->executor,
                              exists ? 1u : 0u, pl.value);
    }
    case CMD_LOG_ORDER: {
        xp_mutex_lock(&ctx->mu);
        if (ctx->log_count < LOG_CAPACITY) {
            ctx->log_tokens[ctx->log_count] = req->token;
            ctx->log_consumers[ctx->log_count] = req->consumer_id;
            ctx->log_count++;
        } else {
            ctx->log_overflow = true;
        }
        xp_mutex_unlock(&ctx->mu);
        return respond_struct(resp, req->token, req->executor, 0, pl.value);
    }
    case CMD_GATE_DB: {
        xmp_status status = do_gate_wait(ctx, err);
        if (status != XMP_OK) {
            return status;
        }
        if (req->op == XMP_ASYNC_OP_WRITE) {
            bool stored = false;
            int64_t stored_ts = 0;
            status = append_message(tx, pl.arg, pl.value, pl.text, err,
                                    &stored, &stored_ts);
            if (status != XMP_OK) {
                return status;
            }
            return respond_struct(resp, req->token, req->executor,
                                  stored ? 1u : 0u, (uint64_t)stored_ts);
        }
        char uid[XMP_UID_BUF];
        bool exists = false;
        make_uid_str(pl.arg, uid);
        status = xmp_exists(tx, "alice@x", uid, &exists, err);
        if (status != XMP_OK) {
            return status;
        }
        return respond_struct(resp, req->token, req->executor,
                              exists ? 1u : 0u, pl.value);
    }
    case CMD_CONCURRENT_READ: {
        xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
        xp_mutex_lock(&ctx->mu);
        if (!state || state->is_write || !state->db ||
            state->db == ctx->impl->write_db ||
            pl.arg >= CONCURRENT_READERS) {
            ctx->concurrent_fail = true;
        } else {
            uint32_t slot = pl.arg;
            for (uint32_t i = 0; i < CONCURRENT_READERS; i++) {
                if (i != slot && ctx->active_dbs[i] == state->db) {
                    ctx->concurrent_fail = true;
                }
            }
            ctx->active_dbs[slot] = state->db;
            ctx->active_reads++;
            if (ctx->active_reads > ctx->max_active_reads) {
                ctx->max_active_reads = ctx->active_reads;
            }
            if (ctx->active_reads >= ctx->readers_expected) {
                ctx->barrier_reached = true;
            }
            uint64_t deadline = xp_wall_ms() + 3000;
            while (!ctx->barrier_reached && xp_wall_ms() < deadline) {
                xp_mutex_unlock(&ctx->mu);
                test_sleep_ms(1);
                xp_mutex_lock(&ctx->mu);
            }
            if (!ctx->barrier_reached) {
                ctx->concurrent_fail = true;
            }
            ctx->active_reads--;
            ctx->active_dbs[slot] = NULL;
        }
        uint32_t peak = (uint32_t)ctx->max_active_reads;
        bool fail = ctx->concurrent_fail;
        xp_mutex_unlock(&ctx->mu);
        return respond_struct(resp, req->token, req->executor, peak,
                              fail ? 0u : 1u);
    }
    case CMD_ERR_ROLLBACK: {
        bool stored = false;
        int64_t stored_ts = 0;
        xmp_status status =
            append_message(tx, pl.arg, pl.value, pl.text, err,
                           &stored, &stored_ts);
        if (status != XMP_OK) {
            return status;
        }
        (void)xmp_async_response_set_payload(resp, "partial", 7);
        xmp_err_not_found(err, XMP_NF_ITEM, pl.text);
        return XMP_NOT_FOUND;
    }
    case CMD_ERR_EMPTY:
        /* Deliberately leave err untouched (service cleared it). */
        return XMP_NO_MEMORY;
    case CMD_BREAK_WRITE_COMMIT: {
        bool stored = false;
        int64_t stored_ts = 0;
        xmp_status status =
            append_message(tx, pl.arg, pl.value, pl.text, err,
                           &stored, &stored_ts);
        if (status != XMP_OK) {
            return status;
        }
        xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
        if (!state || !state->db ||
            sqlite3_exec(state->db, "ROLLBACK;", NULL, NULL, NULL) !=
                SQLITE_OK) {
            xmp_err_set(err, XMP_UNAVAILABLE);
            return XMP_UNAVAILABLE;
        }
        return XMP_OK;
    }
    case CMD_BREAK_READ_COMMIT: {
        xmp_sqlite_txn *state = xmp_sqlite_tx(tx);
        if (!state || state->is_write || !state->db ||
            sqlite3_exec(state->db, "ROLLBACK;", NULL, NULL, NULL) !=
                SQLITE_OK) {
            xmp_err_set(err, XMP_UNAVAILABLE);
            return XMP_UNAVAILABLE;
        }
        return XMP_OK;
    }
    case CMD_RESP_EXACT: {
        size_t cap = (size_t)pl.arg;
        if (xmp_async_response_capacity(resp) != cap ||
            xmp_async_response_used(resp) != 0) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        unsigned char *p = xmp_async_response_alloc_payload(resp, cap);
        if (!p) {
            xmp_err_no_memory(err);
            return XMP_NO_MEMORY;
        }
        for (size_t i = 0; i < cap; i++) {
            p[i] = (unsigned char)(i & 0xffu);
        }
        if (xmp_async_response_used(resp) != cap) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        return XMP_OK;
    }
    case CMD_RESP_OVERFLOW: {
        size_t cap = (size_t)pl.arg;
        unsigned char tmp[128];
        if (cap + 1 > sizeof(tmp)) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        if (xmp_async_response_alloc_payload(resp, cap + 1) != NULL) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        if (xmp_async_response_used(resp) != 0) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i <= cap && i < sizeof(tmp); i++) {
            tmp[i] = (unsigned char)i;
        }
        if (xmp_async_response_set_payload(resp, tmp, cap + 1) !=
            XMP_NO_MEMORY) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        if (xmp_async_response_used(resp) != 0) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    case CMD_RESP_ALLOC_COPY: {
        unsigned char *p = xmp_async_response_alloc(resp, 16, 8);
        if (!p) {
            xmp_err_no_memory(err);
            return XMP_NO_MEMORY;
        }
        for (size_t i = 0; i < 16; i++) {
            p[i] = (unsigned char)(0xa0u + i);
        }
        if (xmp_async_response_used(resp) != 16) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        xmp_status status = xmp_async_response_set_payload(resp, p, 16);
        if (status != XMP_OK) {
            return status;
        }
        if (xmp_async_response_used(resp) != 32) {
            xmp_err_set(err, XMP_INVALID_ARGUMENT);
            return XMP_INVALID_ARGUMENT;
        }
        return XMP_OK;
    }
    case CMD_ECHO:
        return respond_struct(resp, req->token, req->executor, pl.arg,
                              pl.value);
    default:
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
}

static xmp_status make_service(xmp_persistence *p, test_ctx *ctx,
                               size_t readers, size_t req_cap,
                               size_t done_cap, xmp_async_service **out)
{
    xmp_async_config config;
    xmp_error err;
    xmp_async_config_init(&config);
    config.reader_threads = readers;
    config.request_ring_cap = req_cap;
    config.completion_ring_cap = done_cap;
    config.exec = test_exec;
    config.exec_ctx = ctx;
    xmp_error_clear(&err);
    return xmp_async_service_new(p, &config, out, &err);
}

static xmp_async_completion *wait_completion(xmp_async_consumer *consumer,
                                             unsigned timeout_ms)
{
    uint64_t deadline = xp_wall_ms() + timeout_ms;
    for (;;) {
        xmp_async_completion *c = xmp_async_consumer_poll(consumer);
        if (c) {
            return c;
        }
        if (xp_wall_ms() >= deadline) {
            return NULL;
        }
        test_sleep_ms(1);
    }
}

static bool wait_ctx_gate_entered(test_ctx *ctx, int target,
                                  unsigned timeout_ms)
{
    uint64_t deadline = xp_wall_ms() + timeout_ms;
    for (;;) {
        xp_mutex_lock(&ctx->mu);
        int entered = ctx->gate_entered;
        xp_mutex_unlock(&ctx->mu);
        if (entered >= target) {
            return true;
        }
        if (xp_wall_ms() >= deadline) {
            return false;
        }
        test_sleep_ms(1);
    }
}

static int submit_op(xmp_async_consumer *consumer, xmp_async_op op,
                     uint64_t token, uint32_t cmd, uint32_t arg,
                     uint64_t value, const char *text, size_t response_cap)
{
    test_payload pl;
    xmp_error err;

    memset(&pl, 0, sizeof(pl));
    pl.cmd = cmd;
    pl.arg = arg;
    pl.value = value;
    if (text) {
        (void)snprintf(pl.text, sizeof(pl.text), "%s", text);
    }
    xmp_error_clear(&err);
    xmp_status status = xmp_async_submit(consumer, op, token, &pl,
                                         sizeof(pl), response_cap, &err);
    if (status != XMP_OK) {
        fprintf(stderr, "submit token %llu failed: %d (err.code=%d)\n",
                (unsigned long long)token, (int)status, (int)err.code);
        return 1;
    }
    return 0;
}

static int test_basic_roundtrip(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error err;
    xmp_async_service *svc = NULL;
    xmp_async_consumer *consumer = NULL;
    test_ctx ctx;
    wake_counter wake;

    XMP_CHECK(xmp_test_db_path(&db, "async-basic") == 0);
    xmp_error_clear(&err);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &err) == XMP_OK && p != NULL);
    ctx_init(&ctx, (xmp_sqlite_impl *)p->impl);
    wake_counter_init(&wake);
    XMP_CHECK(make_service(p, &ctx, 2, 16, 16, &svc) == XMP_OK && svc);
    XMP_CHECK(xmp_async_consumer_new(svc, 7, wake_cb_a, &wake, &consumer,
                                     &err) == XMP_OK &&
              consumer);
    XMP_CHECK(xmp_async_consumer_id(consumer) == 7);

    /* Write round trip. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_WRITE, 102, CMD_DB_WRITE, 5,
                        1005, "hello-write", 128) == 0);
    xmp_async_completion *c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
    const xmp_error *ce = xmp_async_completion_error(c);
    XMP_CHECK(ce != NULL && ce->code == XMP_OK && ce->kind == XMP_NF_NONE &&
              ce->id[0] == '\0');
    XMP_CHECK(xmp_async_completion_token(c) == 102);
    XMP_CHECK(xmp_async_completion_consumer_id(c) == 7);
    XMP_CHECK(xmp_async_completion_op(c) == XMP_ASYNC_OP_WRITE);
    XMP_CHECK(xmp_async_completion_executor(c) == 0);
    size_t len = 0;
    const test_resp *r = (const test_resp *)xmp_async_completion_payload(c,
                                                                         &len);
    XMP_CHECK(r != NULL && len == sizeof(*r) && r->token == 102 &&
              r->aux == 1 && r->value == 1005);
    xmp_async_completion_release(c);

    /* Read round trip sees the committed row on a read transaction. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 101, CMD_DB_READ, 5, 0,
                        NULL, 128) == 0);
    c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
    XMP_CHECK(xmp_async_completion_token(c) == 101);
    XMP_CHECK(xmp_async_completion_op(c) == XMP_ASYNC_OP_READ);
    uint32_t ex = xmp_async_completion_executor(c);
    XMP_CHECK(ex >= 1 && ex <= 2);
    r = (const test_resp *)xmp_async_completion_payload(c, &len);
    XMP_CHECK(r != NULL && len == sizeof(*r) && r->token == 101 &&
              r->aux == 1);
    xmp_async_completion_release(c);

    XMP_CHECK(xmp_async_consumer_poll(consumer) == NULL);
    XMP_CHECK(wake_counter_get(&wake) == 2);

    XMP_CHECK(xmp_async_service_shutdown(svc) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);
    char uid[XMP_UID_BUF];
    make_uid_str(5, uid);
    bool exists = false;
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &err) == XMP_OK &&
              exists);
    xmp_test_commit(tx);

    xmp_async_consumer_destroy(consumer);
    xmp_async_service_destroy(svc);
    wake_counter_destroy(&wake);
    ctx_destroy(&ctx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_write_fifo_per_producer(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error err;
    xmp_async_service *svc = NULL;
    xmp_async_consumer *c1 = NULL;
    xmp_async_consumer *c2 = NULL;
    test_ctx ctx;

    XMP_CHECK(xmp_test_db_path(&db, "async-fifo") == 0);
    xmp_error_clear(&err);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &err) == XMP_OK && p != NULL);
    ctx_init(&ctx, (xmp_sqlite_impl *)p->impl);
    XMP_CHECK(make_service(p, &ctx, 1, 32, 32, &svc) == XMP_OK && svc);
    XMP_CHECK(xmp_async_consumer_new(svc, 1, NULL, NULL, &c1, &err) ==
              XMP_OK);
    XMP_CHECK(xmp_async_consumer_new(svc, 2, NULL, NULL, &c2, &err) ==
              XMP_OK);

    for (uint64_t i = 0; i < 20; i++) {
        XMP_CHECK(submit_op(c1, XMP_ASYNC_OP_WRITE, i + 1, CMD_LOG_ORDER,
                            0, i, NULL, 64) == 0);
        XMP_CHECK(submit_op(c2, XMP_ASYNC_OP_WRITE, i + 101, CMD_LOG_ORDER,
                            0, i, NULL, 64) == 0);
    }

    for (uint64_t i = 0; i < 20; i++) {
        xmp_async_completion *c = wait_completion(c1, DEADLINE_MS);
        XMP_CHECK(c != NULL);
        XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
        XMP_CHECK(xmp_async_completion_op(c) == XMP_ASYNC_OP_WRITE);
        XMP_CHECK(xmp_async_completion_token(c) == i + 1);
        xmp_async_completion_release(c);
        c = wait_completion(c2, DEADLINE_MS);
        XMP_CHECK(c != NULL);
        XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
        XMP_CHECK(xmp_async_completion_token(c) == i + 101);
        xmp_async_completion_release(c);
    }
    XMP_CHECK(xmp_async_consumer_poll(c1) == NULL);
    XMP_CHECK(xmp_async_consumer_poll(c2) == NULL);

    xp_mutex_lock(&ctx.mu);
    XMP_CHECK(!ctx.log_overflow && ctx.log_count == 40);
    uint64_t next1 = 1;
    uint64_t next2 = 101;
    for (size_t i = 0; i < ctx.log_count; i++) {
        if (ctx.log_consumers[i] == 1) {
            XMP_CHECK(ctx.log_tokens[i] == next1);
            next1++;
        } else {
            XMP_CHECK(ctx.log_consumers[i] == 2);
            XMP_CHECK(ctx.log_tokens[i] == next2);
            next2++;
        }
    }
    XMP_CHECK(next1 == 21 && next2 == 121);
    xp_mutex_unlock(&ctx.mu);

    XMP_CHECK(xmp_async_service_shutdown(svc) == XMP_OK);
    xmp_async_consumer_destroy(c1);
    xmp_async_consumer_destroy(c2);
    xmp_async_service_destroy(svc);
    ctx_destroy(&ctx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_concurrent_readers_exclusive(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error err;
    xmp_async_service *svc = NULL;
    xmp_async_consumer *consumer = NULL;
    test_ctx ctx;

    XMP_CHECK(xmp_test_db_path(&db, "async-readers") == 0);
    xmp_error_clear(&err);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &err) == XMP_OK && p != NULL);
    ctx_init(&ctx, (xmp_sqlite_impl *)p->impl);
    ctx.readers_expected = CONCURRENT_READERS;
    XMP_CHECK(make_service(p, &ctx, CONCURRENT_READERS, 16, 16, &svc) ==
              XMP_OK);
    XMP_CHECK(xmp_async_consumer_new(svc, 5, NULL, NULL, &consumer, &err) ==
              XMP_OK);

    for (uint32_t i = 0; i < CONCURRENT_READERS; i++) {
        XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 10 + i,
                            CMD_CONCURRENT_READ, i, 0, NULL, 64) == 0);
    }
    for (int i = 0; i < CONCURRENT_READERS; i++) {
        xmp_async_completion *c = wait_completion(consumer, DEADLINE_MS);
        XMP_CHECK(c != NULL);
        XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
        uint32_t ex = xmp_async_completion_executor(c);
        XMP_CHECK(ex >= 1 && ex <= CONCURRENT_READERS);
        size_t len = 0;
        const test_resp *r =
            (const test_resp *)xmp_async_completion_payload(c, &len);
        if (!r || len != sizeof(*r) ||
            r->aux != CONCURRENT_READERS || r->value != 1) {
            fprintf(stderr,
                    "concurrent read completion bad: len=%zu aux=%u value=%llu status=%d err=%d\n",
                    len, r ? r->aux : 0u,
                    (unsigned long long)(r ? r->value : 0u),
                    (int)xmp_async_completion_status(c),
                    (int)xmp_async_completion_error(c)->code);
            return 1;
        }
        xmp_async_completion_release(c);
    }
    xp_mutex_lock(&ctx.mu);
    XMP_CHECK(!ctx.concurrent_fail);
    XMP_CHECK(ctx.max_active_reads == CONCURRENT_READERS);
    XMP_CHECK(ctx.active_reads == 0);
    xp_mutex_unlock(&ctx.mu);

    /* Balanced round-robin dispatch across reader threads. */
    unsigned counts[CONCURRENT_READERS + 1];
    memset(counts, 0, sizeof(counts));
    for (uint64_t i = 0; i < 7; i++) {
        XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 20 + i, CMD_ECHO,
                            0, i, NULL, 64) == 0);
    }
    for (int i = 0; i < 7; i++) {
        xmp_async_completion *c = wait_completion(consumer, DEADLINE_MS);
        XMP_CHECK(c != NULL);
        XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
        uint32_t ex = xmp_async_completion_executor(c);
        XMP_CHECK(ex >= 1 && ex <= CONCURRENT_READERS);
        counts[ex]++;
        xmp_async_completion_release(c);
    }
    unsigned min = 1000;
    unsigned max = 0;
    for (uint32_t ex = 1; ex <= CONCURRENT_READERS; ex++) {
        XMP_CHECK(counts[ex] > 0);
        if (counts[ex] < min) {
            min = counts[ex];
        }
        if (counts[ex] > max) {
            max = counts[ex];
        }
    }
    XMP_CHECK(max - min <= 1);

    XMP_CHECK(xmp_async_service_shutdown(svc) == XMP_OK);
    xmp_async_consumer_destroy(consumer);
    xmp_async_service_destroy(svc);
    ctx_destroy(&ctx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_errors_rollback_and_commit_failure(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error err;
    xmp_async_service *svc = NULL;
    xmp_async_consumer *consumer = NULL;
    test_ctx ctx;

    XMP_CHECK(xmp_test_db_path(&db, "async-errors") == 0);
    xmp_error_clear(&err);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &err) == XMP_OK && p != NULL);
    ctx_init(&ctx, (xmp_sqlite_impl *)p->impl);
    XMP_CHECK(make_service(p, &ctx, 1, 16, 16, &svc) == XMP_OK && svc);
    XMP_CHECK(xmp_async_consumer_new(svc, 1, NULL, NULL, &consumer, &err) ==
              XMP_OK);

    /* Callback error with kind/id propagates and rolls back the write. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_WRITE, 1, CMD_ERR_ROLLBACK,
                        7, 1700, "rollback-id", 64) == 0);
    xmp_async_completion *c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_NOT_FOUND);
    const xmp_error *ce = xmp_async_completion_error(c);
    XMP_CHECK(ce->code == XMP_NOT_FOUND && ce->kind == XMP_NF_ITEM &&
              strcmp(ce->id, "rollback-id") == 0);
    size_t len = 0;
    const void *payload = xmp_async_completion_payload(c, &len);
    XMP_CHECK(payload != NULL && len == 7 &&
              memcmp(payload, "partial", 7) == 0);
    xmp_async_completion_release(c);

    /* Callback returns non-OK without filling err: code is normalized. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 2, CMD_ERR_EMPTY, 0, 0,
                        NULL, 64) == 0);
    c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_NO_MEMORY);
    ce = xmp_async_completion_error(c);
    XMP_CHECK(ce->code == XMP_NO_MEMORY && ce->kind == XMP_NF_NONE &&
              ce->id[0] == '\0');
    xmp_async_completion_release(c);

    /* Write commit failure propagates and leaves the writer usable. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_WRITE, 3,
                        CMD_BREAK_WRITE_COMMIT, 9, 1800, "commit-fail",
                        64) == 0);
    c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_UNAVAILABLE);
    ce = xmp_async_completion_error(c);
    XMP_CHECK(ce->code == XMP_UNAVAILABLE);
    xmp_async_completion_release(c);

    /* Read commit failure propagates and leaves the reader pool usable. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 4,
                        CMD_BREAK_READ_COMMIT, 0, 0, NULL, 64) == 0);
    c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_UNAVAILABLE);
    ce = xmp_async_completion_error(c);
    XMP_CHECK(ce->code == XMP_UNAVAILABLE);
    xmp_async_completion_release(c);

    /* Normal write after failures commits. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_WRITE, 5, CMD_DB_WRITE, 11,
                        1900, "after-fail", 64) == 0);
    c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
    xmp_async_completion_release(c);

    XMP_CHECK(xmp_async_service_shutdown(svc) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);
    char uid[XMP_UID_BUF];
    bool exists = true;
    make_uid_str(7, uid);
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &err) == XMP_OK &&
              !exists);
    make_uid_str(9, uid);
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &err) == XMP_OK &&
              !exists);
    make_uid_str(11, uid);
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &err) == XMP_OK &&
              exists);
    xmp_test_commit(tx);

    xmp_async_consumer_destroy(consumer);
    xmp_async_service_destroy(svc);
    ctx_destroy(&ctx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_response_capacity_and_submit_failures(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error err;
    xmp_async_service *svc = NULL;
    xmp_async_consumer *consumer = NULL;
    test_ctx ctx;

    XMP_CHECK(xmp_test_db_path(&db, "async-capacity") == 0);
    xmp_error_clear(&err);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &err) == XMP_OK && p != NULL);
    ctx_init(&ctx, (xmp_sqlite_impl *)p->impl);

    /* Service/config validation. */
    xmp_async_config bad;
    xmp_async_config_init(&bad);
    bad.exec = test_exec;
    bad.exec_ctx = &ctx;
    bad.reader_threads = 0;
    XMP_CHECK(xmp_async_service_new(p, &bad, &svc, &err) ==
                  XMP_INVALID_ARGUMENT &&
              svc == NULL && err.code == XMP_INVALID_ARGUMENT);
    bad.reader_threads = 1;
    bad.request_ring_cap = 3;
    XMP_CHECK(xmp_async_service_new(p, &bad, &svc, &err) ==
                  XMP_INVALID_ARGUMENT &&
              svc == NULL);
    bad.request_ring_cap = 0;
    bad.exec = NULL;
    XMP_CHECK(xmp_async_service_new(p, &bad, &svc, &err) ==
                  XMP_INVALID_ARGUMENT &&
              svc == NULL);

    XMP_CHECK(make_service(p, &ctx, 1, 2, 2, &svc) == XMP_OK && svc);
    XMP_CHECK(xmp_async_consumer_new(svc, 1, NULL, NULL, &consumer, &err) ==
              XMP_OK);
    xmp_async_consumer *dup = NULL;
    XMP_CHECK(xmp_async_consumer_new(svc, 1, NULL, NULL, &dup, &err) ==
                  XMP_INVALID_ARGUMENT &&
              dup == NULL);

    /* Exact capacity response builder boundary. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 1, CMD_RESP_EXACT, 64,
                        0, NULL, 64) == 0);
    xmp_async_completion *c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
    size_t len = 0;
    const unsigned char *payload =
        (const unsigned char *)xmp_async_completion_payload(c, &len);
    XMP_CHECK(payload != NULL && len == 64);
    for (size_t i = 0; i < 64; i++) {
        XMP_CHECK(payload[i] == (unsigned char)(i & 0xffu));
    }
    xmp_async_completion_release(c);

    /* One over capacity fails cleanly with NO_MEMORY. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 2, CMD_RESP_OVERFLOW,
                        64, 0, NULL, 64) == 0);
    c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_NO_MEMORY);
    XMP_CHECK(xmp_async_completion_error(c)->code == XMP_NO_MEMORY);
    XMP_CHECK(xmp_async_completion_payload(c, &len) == NULL && len == 0);
    xmp_async_completion_release(c);

    /* alloc scratch + set_payload copy accounting. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 3, CMD_RESP_ALLOC_COPY,
                        32, 0, NULL, 32) == 0);
    c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL);
    XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
    payload = (const unsigned char *)xmp_async_completion_payload(c, &len);
    XMP_CHECK(payload != NULL && len == 16);
    for (size_t i = 0; i < 16; i++) {
        XMP_CHECK(payload[i] == (unsigned char)(0xa0u + i));
    }
    xmp_async_completion_release(c);

    /* Submit rejections: invalid op, overflow, hard response cap (OOM). */
    test_payload pl;
    memset(&pl, 0, sizeof(pl));
    pl.cmd = CMD_ECHO;
    XMP_CHECK(xmp_async_submit(NULL, XMP_ASYNC_OP_READ, 4, &pl,
                               sizeof(pl), 0, &err) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_async_submit(consumer, (xmp_async_op)99, 4, &pl,
                               sizeof(pl), 0, &err) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_async_submit(consumer, XMP_ASYNC_OP_READ, 4, NULL,
                               sizeof(pl), 0, &err) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_async_submit(consumer, XMP_ASYNC_OP_READ, 4, &pl,
                               SIZE_MAX, 0, &err) == XMP_INVALID_ARGUMENT);
    XMP_CHECK(xmp_async_submit(consumer, XMP_ASYNC_OP_READ, 4, &pl,
                               sizeof(pl), XMP_ASYNC_MAX_RESPONSE_CAP + 1,
                               &err) == XMP_NO_MEMORY);
    XMP_CHECK(err.code == XMP_NO_MEMORY);
    XMP_CHECK(xmp_async_consumer_poll(consumer) == NULL);

    /* Full window / ring backpressure with the single callback blocked. */
    xp_mutex_lock(&ctx.mu);
    ctx.gate_released = false;
    ctx.gate_entered = 0;
    xp_mutex_unlock(&ctx.mu);
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 10, CMD_GATE_DB, 0, 0,
                        NULL, 64) == 0);
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 11, CMD_GATE_DB, 0, 0,
                        NULL, 64) == 0);
    XMP_CHECK(xmp_async_submit(consumer, XMP_ASYNC_OP_READ, 12, &pl,
                               sizeof(pl), 64, &err) == XMP_UNAVAILABLE);
    XMP_CHECK(err.code == XMP_UNAVAILABLE);
    xp_mutex_lock(&ctx.mu);
    ctx.gate_released = true;
    xp_mutex_unlock(&ctx.mu);
    for (int i = 0; i < 2; i++) {
        c = wait_completion(consumer, DEADLINE_MS);
        XMP_CHECK(c != NULL);
        XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
        xmp_async_completion_release(c);
    }
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 12, CMD_ECHO, 0, 1, NULL,
                        64) == 0);
    c = wait_completion(consumer, DEADLINE_MS);
    XMP_CHECK(c != NULL && xmp_async_completion_status(c) == XMP_OK);
    xmp_async_completion_release(c);

    XMP_CHECK(xmp_async_service_shutdown(svc) == XMP_OK);
    xmp_async_consumer_destroy(consumer);
    xmp_async_service_destroy(svc);
    ctx_destroy(&ctx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_multiple_consumers_and_wakes(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error err;
    xmp_async_service *svc = NULL;
    xmp_async_consumer *c1 = NULL;
    xmp_async_consumer *c2 = NULL;
    xmp_async_consumer *c3 = NULL;
    test_ctx ctx;
    wake_counter w1, w2;

    XMP_CHECK(xmp_test_db_path(&db, "async-consumers") == 0);
    xmp_error_clear(&err);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &err) == XMP_OK && p != NULL);
    ctx_init(&ctx, (xmp_sqlite_impl *)p->impl);
    wake_counter_init(&w1);
    wake_counter_init(&w2);
    XMP_CHECK(make_service(p, &ctx, 2, 16, 16, &svc) == XMP_OK && svc);
    XMP_CHECK(xmp_async_consumer_new(svc, 11, wake_cb_a, &w1, &c1, &err) ==
              XMP_OK);
    XMP_CHECK(xmp_async_consumer_new(svc, 22, wake_cb_b, &w2, &c2, &err) ==
              XMP_OK);
    XMP_CHECK(xmp_async_consumer_new(svc, 33, NULL, NULL, &c3, &err) ==
              XMP_OK);

    for (uint64_t i = 0; i < 8; i++) {
        XMP_CHECK(submit_op(c1, XMP_ASYNC_OP_WRITE, 1 + i, CMD_ECHO, 0, i,
                            NULL, 64) == 0);
        XMP_CHECK(submit_op(c2, XMP_ASYNC_OP_READ, 101 + i, CMD_ECHO, 0, i,
                            NULL, 64) == 0);
    }
    for (uint64_t i = 0; i < 4; i++) {
        XMP_CHECK(submit_op(c2, XMP_ASYNC_OP_WRITE, 201 + i, CMD_ECHO, 0, i,
                            NULL, 64) == 0);
        XMP_CHECK(submit_op(c3, XMP_ASYNC_OP_READ, 301 + i, CMD_ECHO, 0, i,
                            NULL, 64) == 0);
    }

    unsigned got1 = 0, got2 = 0, got3 = 0;
    uint64_t deadline = xp_wall_ms() + DEADLINE_MS;
    while ((got1 < 8 || got2 < 12 || got3 < 4) && xp_wall_ms() < deadline) {
        xmp_async_completion *c = xmp_async_consumer_poll(c1);
        if (c) {
            XMP_CHECK(xmp_async_completion_consumer_id(c) == 11);
            XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
            XMP_CHECK(xmp_async_completion_token(c) >= 1 &&
                      xmp_async_completion_token(c) <= 8);
            xmp_async_completion_release(c);
            got1++;
            continue;
        }
        c = xmp_async_consumer_poll(c2);
        if (c) {
            XMP_CHECK(xmp_async_completion_consumer_id(c) == 22);
            XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
            uint64_t token = xmp_async_completion_token(c);
            XMP_CHECK((token >= 101 && token <= 108) ||
                      (token >= 201 && token <= 204));
            xmp_async_completion_release(c);
            got2++;
            continue;
        }
        c = xmp_async_consumer_poll(c3);
        if (c) {
            XMP_CHECK(xmp_async_completion_consumer_id(c) == 33);
            XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
            uint64_t token = xmp_async_completion_token(c);
            XMP_CHECK(token >= 301 && token <= 304);
            xmp_async_completion_release(c);
            got3++;
            continue;
        }
        test_sleep_ms(1);
    }
    XMP_CHECK(got1 == 8 && got2 == 12 && got3 == 4);
    XMP_CHECK(wake_counter_get(&w1) == 8);
    XMP_CHECK(wake_counter_get(&w2) == 12);
    XMP_CHECK(xmp_async_consumer_poll(c1) == NULL);
    XMP_CHECK(xmp_async_consumer_poll(c2) == NULL);
    XMP_CHECK(xmp_async_consumer_poll(c3) == NULL);

    XMP_CHECK(xmp_async_service_shutdown(svc) == XMP_OK);
    xmp_async_consumer_destroy(c1);
    xmp_async_consumer_destroy(c2);
    xmp_async_consumer_destroy(c3);
    xmp_async_service_destroy(svc);
    wake_counter_destroy(&w1);
    wake_counter_destroy(&w2);
    ctx_destroy(&ctx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

typedef struct {
    xmp_async_service *svc;
    test_ctx *ctx;
    xmp_status status;
} shutdown_arg;

static void shutdown_thread_fn(void *vp)
{
    shutdown_arg *a = vp;
    a->status = xmp_async_service_shutdown(a->svc);
}

static void releaser_thread_fn(void *vp)
{
    test_ctx *ctx = vp;
    test_sleep_ms(200);
    xp_mutex_lock(&ctx->mu);
    ctx->gate_released = true;
    xp_mutex_unlock(&ctx->mu);
}

static int test_shutdown_inflight_and_queued(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error err;
    xmp_async_service *svc = NULL;
    xmp_async_consumer *consumer = NULL;
    test_ctx ctx;
    wake_counter wake;

    XMP_CHECK(xmp_test_db_path(&db, "async-shutdown") == 0);
    xmp_error_clear(&err);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &err) == XMP_OK && p != NULL);
    ctx_init(&ctx, (xmp_sqlite_impl *)p->impl);
    wake_counter_init(&wake);
    ctx.gate_released = false;
    XMP_CHECK(make_service(p, &ctx, 2, 8, 8, &svc) == XMP_OK && svc);
    XMP_CHECK(xmp_async_consumer_new(svc, 3, wake_cb_a, &wake, &consumer,
                                     &err) == XMP_OK);

    /* Token 1 (writer) is in-flight; token 2 is queued behind it. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_WRITE, 1, CMD_GATE_DB, 1, 2001,
                        "inflight", 64) == 0);
    XMP_CHECK(wait_ctx_gate_entered(&ctx, 1, DEADLINE_MS));
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_WRITE, 2, CMD_GATE_DB, 2, 2002,
                        "queued", 64) == 0);
    /* Tokens 3 and 4 occupy both readers (in-flight); 5 and 6 are queued. */
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 3, CMD_GATE_DB, 1, 0,
                        NULL, 64) == 0);
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 4, CMD_GATE_DB, 1, 0,
                        NULL, 64) == 0);
    XMP_CHECK(wait_ctx_gate_entered(&ctx, 3, DEADLINE_MS));
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 5, CMD_GATE_DB, 1, 0,
                        NULL, 64) == 0);
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_READ, 6, CMD_GATE_DB, 1, 0,
                        NULL, 64) == 0);

    shutdown_arg sa = {svc, &ctx, XMP_UNAVAILABLE};
    XMP_CHECK(xmp_test_run_two_threads(shutdown_thread_fn, &sa,
                                       releaser_thread_fn, &ctx) == 0);
    XMP_CHECK(sa.status == XMP_OK);
    XMP_CHECK(xmp_async_service_shutdown(svc) == XMP_OK); /* idempotent */

    /* After shutdown all six requests have a completion. */
    bool seen[7];
    memset(seen, 0, sizeof(seen));
    for (int i = 0; i < 6; i++) {
        xmp_async_completion *c = wait_completion(consumer, DEADLINE_MS);
        XMP_CHECK(c != NULL);
        uint64_t token = xmp_async_completion_token(c);
        XMP_CHECK(token >= 1 && token <= 6 && !seen[token]);
        seen[token] = true;
        bool expect_inflight = (token == 1 || token == 3 || token == 4);
        if (expect_inflight) {
            XMP_CHECK(xmp_async_completion_status(c) == XMP_OK);
            size_t len = 0;
            const test_resp *r =
                (const test_resp *)xmp_async_completion_payload(c, &len);
            XMP_CHECK(r != NULL && len == sizeof(*r) && r->token == token);
        } else {
            XMP_CHECK(xmp_async_completion_status(c) == XMP_UNAVAILABLE);
            const xmp_error *ce = xmp_async_completion_error(c);
            XMP_CHECK(ce->code == XMP_UNAVAILABLE);
            size_t len = 99;
            XMP_CHECK(xmp_async_completion_payload(c, &len) == NULL &&
                      len == 0);
        }
        xmp_async_completion_release(c);
    }
    for (int i = 1; i <= 6; i++) {
        XMP_CHECK(seen[i]);
    }
    XMP_CHECK(xmp_async_consumer_poll(consumer) == NULL);
    XMP_CHECK(wake_counter_get(&wake) == 6);
    xp_mutex_lock(&ctx.mu);
    XMP_CHECK(ctx.gate_entered == 3);
    xp_mutex_unlock(&ctx.mu);

    /* New submissions after shutdown are rejected cleanly. */
    test_payload pl;
    memset(&pl, 0, sizeof(pl));
    pl.cmd = CMD_ECHO;
    XMP_CHECK(xmp_async_submit(consumer, XMP_ASYNC_OP_READ, 99, &pl,
                               sizeof(pl), 64, &err) == XMP_WRONG_STATE);
    XMP_CHECK(err.code == XMP_WRONG_STATE);

    /* Only the in-flight write token 1 committed; queued token 2 did not. */
    xmp_txn *tx = xmp_test_read(p);
    char uid[XMP_UID_BUF];
    bool exists = false;
    make_uid_str(1, uid);
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &err) == XMP_OK &&
              exists);
    make_uid_str(2, uid);
    XMP_CHECK(xmp_exists(tx, "alice@x", uid, &exists, &err) == XMP_OK &&
              !exists);
    xmp_test_commit(tx);

    xmp_async_consumer_destroy(consumer);
    xmp_async_service_destroy(svc);
    wake_counter_destroy(&wake);
    ctx_destroy(&ctx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

static int test_destroy_cleanup_ordering(void)
{
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error err;
    xmp_async_service *svc = NULL;
    xmp_async_consumer *consumer = NULL;
    test_ctx ctx;

    XMP_CHECK(xmp_test_db_path(&db, "async-destroy") == 0);
    xmp_error_clear(&err);
    XMP_CHECK(xmp_sqlite_open(db.path, &p, &err) == XMP_OK && p != NULL);
    ctx_init(&ctx, (xmp_sqlite_impl *)p->impl);

    /* Destroy service directly with a live consumer and unconsumed
     * completions; all arenas/rings must be released. */
    XMP_CHECK(make_service(p, &ctx, 2, 8, 8, &svc) == XMP_OK && svc);
    XMP_CHECK(xmp_async_consumer_new(svc, 1, NULL, NULL, &consumer, &err) ==
              XMP_OK);
    for (uint64_t i = 0; i < 12; i++) {
        XMP_CHECK(submit_op(consumer, (i & 1u) ? XMP_ASYNC_OP_READ
                                               : XMP_ASYNC_OP_WRITE,
                            1 + i, CMD_ECHO, 0, i, NULL, 16) == 0);
    }
    test_sleep_ms(20);
    xmp_async_service_destroy(svc);
    svc = NULL;
    consumer = NULL;

    /* Consumer destroyed while service still runs: queued requests and
     * completions are released; late completions for the removed consumer
     * are dropped without UAF/leak. */
    XMP_CHECK(make_service(p, &ctx, 2, 8, 8, &svc) == XMP_OK && svc);
    XMP_CHECK(xmp_async_consumer_new(svc, 2, NULL, NULL, &consumer, &err) ==
              XMP_OK);
    xp_mutex_lock(&ctx.mu);
    ctx.gate_released = false;
    ctx.gate_entered = 0;
    xp_mutex_unlock(&ctx.mu);
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_WRITE, 100, CMD_GATE_DB, 30,
                        3000, "gone", 32) == 0);
    XMP_CHECK(wait_ctx_gate_entered(&ctx, 1, DEADLINE_MS));
    XMP_CHECK(submit_op(consumer, XMP_ASYNC_OP_WRITE, 101, CMD_GATE_DB, 31,
                        3001, "gone2", 32) == 0);
    xp_mutex_lock(&ctx.mu);
    ctx.gate_released = true;
    xp_mutex_unlock(&ctx.mu);
    xmp_async_consumer_destroy(consumer);
    consumer = NULL;
    XMP_CHECK(xmp_async_service_shutdown(svc) == XMP_OK);
    xmp_async_service_destroy(svc);
    svc = NULL;

    ctx_destroy(&ctx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

typedef struct {
    xmp_async_consumer *consumer;
    uint32_t consumer_id;
    uint32_t ops;
    wake_counter wake;
    bool failed;
} stress_arg;

static void stress_consumer_thread(void *vp)
{
    stress_arg *a = vp;
    uint32_t submitted = 0;
    uint32_t completed = 0;
    uint32_t writes_expected = a->ops / 2;
    uint32_t writes_observed = 0;
    bool *seen = calloc(a->ops, sizeof(bool));
    if (!seen) {
        a->failed = true;
        return;
    }
    xmp_error err;
    uint64_t deadline = xp_wall_ms() + 20000;
    uint64_t base = (uint64_t)a->consumer_id * 1000u;

    while (completed < a->ops && xp_wall_ms() < deadline) {
        bool progress = false;
        while (submitted < a->ops && (submitted - completed) < 6) {
            uint32_t i = submitted;
            uint64_t token = base + i;
            bool write = (i % 2u) == 0u;
            uint32_t uid_index = (uint32_t)(base + i);
            test_payload pl;
            memset(&pl, 0, sizeof(pl));
            pl.cmd = write ? CMD_DB_WRITE : CMD_DB_READ;
            pl.arg = uid_index;
            pl.value = 5000u + i;
            (void)snprintf(pl.text, sizeof(pl.text), "stress-%u-%u",
                           a->consumer_id, i);
            xmp_error_clear(&err);
            xmp_status status =
                xmp_async_submit(a->consumer,
                                 write ? XMP_ASYNC_OP_WRITE
                                       : XMP_ASYNC_OP_READ,
                                 token, &pl, sizeof(pl), 64, &err);
            if (status == XMP_OK) {
                submitted++;
                progress = true;
            } else if (status == XMP_UNAVAILABLE) {
                break;
            } else {
                a->failed = true;
                break;
            }
        }
        if (a->failed) {
            break;
        }
        xmp_async_completion *c = xmp_async_consumer_poll(a->consumer);
        if (c) {
            uint64_t token = xmp_async_completion_token(c);
            if (xmp_async_completion_status(c) != XMP_OK ||
                xmp_async_completion_consumer_id(c) != a->consumer_id) {
                a->failed = true;
            } else if (token < base || token >= base + a->ops) {
                a->failed = true;
            } else {
                uint32_t idx = (uint32_t)(token - base);
                if (idx >= a->ops || seen[idx]) {
                    a->failed = true;
                } else {
                    seen[idx] = true;
                    bool write = (idx % 2u) == 0u;
                    if (xmp_async_completion_op(c) !=
                        (write ? XMP_ASYNC_OP_WRITE : XMP_ASYNC_OP_READ)) {
                        a->failed = true;
                    }
                    size_t len = 0;
                    const test_resp *r =
                        (const test_resp *)xmp_async_completion_payload(
                            c, &len);
                    if (!r || len != sizeof(*r) || r->token != token ||
                        r->executor > 3u) {
                        a->failed = true;
                    } else if (write && r->aux == 1u) {
                        writes_observed++;
                    }
                }
            }
            xmp_async_completion_release(c);
            completed++;
            progress = true;
        }
        if (!progress) {
            test_sleep_ms(1);
        }
    }
    if (completed != a->ops || submitted != a->ops ||
        writes_observed != writes_expected) {
        a->failed = true;
    }
    free(seen);
}

static int test_concurrent_stress(void)
{
    enum {
        STRESS_CONSUMERS = 2,
        STRESS_OPS = 80
    };
    xmp_test_db db;
    xmp_persistence *p = NULL;
    xmp_error err;
    xmp_async_service *svc = NULL;
    test_ctx ctx;
    xmp_async_consumer *consumers[STRESS_CONSUMERS];
    stress_arg args[STRESS_CONSUMERS];
    void *arg_ptrs[STRESS_CONSUMERS];

    memset(consumers, 0, sizeof(consumers));
    memset(args, 0, sizeof(args));
    XMP_CHECK(xmp_test_db_path(&db, "async-stress") == 0);
    xmp_error_clear(&err);
    XMP_CHECK(xmp_sqlite_open_with_sync(db.path, XMP_SQLITE_SYNC_NORMAL, &p,
                                        &err) == XMP_OK &&
              p != NULL);
    ctx_init(&ctx, (xmp_sqlite_impl *)p->impl);
    XMP_CHECK(make_service(p, &ctx, 3, 32, 32, &svc) == XMP_OK && svc);

    for (int i = 0; i < STRESS_CONSUMERS; i++) {
        uint32_t id = (uint32_t)(i + 1);
        wake_counter_init(&args[i].wake);
        args[i].consumer_id = id;
        args[i].ops = STRESS_OPS;
        args[i].failed = false;
        XMP_CHECK(xmp_async_consumer_new(svc, id, wake_cb_a, &args[i].wake,
                                         &consumers[i], &err) == XMP_OK);
        args[i].consumer = consumers[i];
        arg_ptrs[i] = &args[i];
    }
    XMP_CHECK(xmp_test_run_threads(STRESS_CONSUMERS,
                                   stress_consumer_thread, arg_ptrs) == 0);

    int failed = 0;
    for (int i = 0; i < STRESS_CONSUMERS; i++) {
        if (args[i].failed) {
            fprintf(stderr, "stress consumer %u failed\n",
                    args[i].consumer_id);
            failed = 1;
        }
        if (wake_counter_get(&args[i].wake) != STRESS_OPS) {
            fprintf(stderr, "stress consumer %u wake count %u != %d\n",
                    args[i].consumer_id, wake_counter_get(&args[i].wake),
                    STRESS_OPS);
            failed = 1;
        }
    }
    XMP_CHECK(failed == 0);

    XMP_CHECK(xmp_async_service_shutdown(svc) == XMP_OK);
    xmp_txn *tx = xmp_test_read(p);
    xmp_archive_query q;
    memset(&q, 0, sizeof(q));
    q.limit = XMP_MAX_PAGE;
    xmp_archive_page page;
    memset(&page, 0, sizeof(page));
    XMP_CHECK(xmp_page(tx, "alice@x", &q, &page, &err) == XMP_OK);
    XMP_CHECK(page.count == STRESS_CONSUMERS * (STRESS_OPS / 2) &&
              page.complete);
    xmp_archive_page_free(&page);
    xmp_test_commit(tx);

    for (int i = 0; i < STRESS_CONSUMERS; i++) {
        xmp_async_consumer_destroy(consumers[i]);
        wake_counter_destroy(&args[i].wake);
    }
    xmp_async_service_destroy(svc);
    ctx_destroy(&ctx);
    XMP_CHECK(xmp_test_close(p, &db) == XMP_OK);
    return 0;
}

int main(void)
{
    int failed = 0;
    if (test_basic_roundtrip() != 0) {
        failed = 1;
    }
    if (test_write_fifo_per_producer() != 0) {
        failed = 1;
    }
    if (test_concurrent_readers_exclusive() != 0) {
        failed = 1;
    }
    if (test_errors_rollback_and_commit_failure() != 0) {
        failed = 1;
    }
    if (test_response_capacity_and_submit_failures() != 0) {
        failed = 1;
    }
    if (test_multiple_consumers_and_wakes() != 0) {
        failed = 1;
    }
    if (test_shutdown_inflight_and_queued() != 0) {
        failed = 1;
    }
    if (test_destroy_cleanup_ordering() != 0) {
        failed = 1;
    }
    if (test_concurrent_stress() != 0) {
        failed = 1;
    }
    return failed ? 1 : 0;
}
