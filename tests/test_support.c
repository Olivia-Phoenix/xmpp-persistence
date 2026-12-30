#include "test_support.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifndef XMP_TEST_TMP_DIR
#define XMP_TEST_TMP_DIR "test-tmp"
#endif

static int ensure_tmp_dir(void)
{
    static int ready = 0;
    if (ready) {
        return 0;
    }
#ifdef _WIN32
    if (_mkdir(XMP_TEST_TMP_DIR) != 0 && errno != EEXIST) {
        return 1;
    }
#else
    if (mkdir(XMP_TEST_TMP_DIR, 0777) != 0 && errno != EEXIST) {
        return 1;
    }
#endif
    ready = 1;
    return 0;
}

int xmp_test_db_path(xmp_test_db *db, const char *label)
{
    static unsigned long counter = 0;
    long pid;

    if (!db || !label) {
        return 1;
    }
    memset(db, 0, sizeof(*db));
    if (ensure_tmp_dir() != 0) {
        return 1;
    }
#ifdef _WIN32
    pid = (long)_getpid();
#else
    pid = (long)getpid();
#endif
    counter++;
    int n = snprintf(db->path, sizeof(db->path), "%s/%s-%ld-%lu.sqlite3",
                     XMP_TEST_TMP_DIR, label, pid, counter);
    if (n < 0 || (size_t)n >= sizeof(db->path)) {
        db->path[0] = '\0';
        return 1;
    }
    return 0;
}

void xmp_test_db_cleanup(xmp_test_db *db)
{
    static const char *const suffixes[] = { "", "-wal", "-shm", ".lock" };
    char path[XMP_TEST_PATH_MAX + 16];

    if (!db || db->path[0] == '\0') {
        return;
    }
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
        int n = snprintf(path, sizeof(path), "%s%s", db->path, suffixes[i]);
        if (n > 0 && (size_t)n < sizeof(path)) {
            (void)remove(path);
        }
    }
    memset(db, 0, sizeof(*db));
}

int xmp_test_system(const char *command)
{
    if (!command) {
        return -1;
    }
    int raw = system(command);
    if (raw == -1) {
        return -1;
    }
#ifdef _WIN32
    return raw;
#else
    if (WIFEXITED(raw)) {
        return WEXITSTATUS(raw);
    }
    if (WIFSIGNALED(raw)) {
        return 128 + WTERMSIG(raw);
    }
    return -1;
#endif
}

int xmp_test_open(const xmp_test_backend *b, const char *label,
                  xmp_test_db *db, xmp_persistence **out)
{
    if (out) {
        *out = NULL;
    }
    if (!b || !b->open || !db || !out) {
        return XMP_INVALID_ARGUMENT;
    }
    if (xmp_test_db_path(db, label) != 0) {
        return XMP_UNAVAILABLE;
    }
    xmp_error err;
    xmp_error_clear(&err);
    xmp_status status = b->open(db->path, out, &err);
    if (status != XMP_OK) {
        *out = NULL;
        xmp_test_db_cleanup(db);
        return (int)status;
    }
    return XMP_OK;
}

int xmp_test_close(xmp_persistence *p, const xmp_test_db *db)
{
    xmp_close(p);
    if (db) {
        xmp_test_db copy = *db;
        xmp_test_db_cleanup(&copy);
    }
    return XMP_OK;
}

void xmp_test_uid(char out[XMP_UID_BUF], unsigned n)
{
    snprintf(out, XMP_UID_BUF, "00000000-0000-4000-8000-%012u", n);
}

xmp_new_message xmp_test_msg(const char *with_jid, int64_t ts,
                             const char *stanza, const char *body)
{
    xmp_new_message m;
    memset(&m, 0, sizeof(m));
    m.kind = XMP_KIND_CHAT;
    m.with_jid = with_jid;
    m.ts = ts;
    m.stanza.data = (const uint8_t *)stanza;
    m.stanza.len = stanza ? strlen(stanza) : 0;
    m.body = body;
    m.mirror_of = NULL;
    m.offline = false;
    return m;
}

xmp_txn *xmp_test_write(xmp_persistence *p)
{
    xmp_txn *tx = NULL;
    xmp_error err;
    xmp_error_clear(&err);
    xmp_status status = xmp_write_begin(p, &tx, &err);
    if (status != XMP_OK || !tx) {
        fprintf(stderr, "xmp_test_write: write_begin failed (%d)\n",
                (int)status);
        abort();
    }
    return tx;
}

xmp_txn *xmp_test_read(xmp_persistence *p)
{
    xmp_txn *tx = NULL;
    xmp_error err;
    xmp_error_clear(&err);
    xmp_status status = xmp_read_begin(p, &tx, &err);
    if (status != XMP_OK || !tx) {
        fprintf(stderr, "xmp_test_read: read_begin failed (%d)\n",
                (int)status);
        abort();
    }
    return tx;
}

void xmp_test_commit(xmp_txn *tx)
{
    xmp_error err;
    xmp_error_clear(&err);
    xmp_status status = xmp_commit(tx, &err);
    if (status != XMP_OK) {
        fprintf(stderr, "xmp_test_commit: commit failed (%d)\n",
                (int)status);
        abort();
    }
}

void xmp_test_rollback(xmp_txn *tx)
{
    xmp_rollback(tx);
}

#ifdef _WIN32
typedef struct {
    xmp_test_thread_fn fn;
    void *arg;
    HANDLE start;
} win_thread_ctx;

static DWORD WINAPI win_thread_entry(LPVOID vp)
{
    win_thread_ctx *ctx = vp;
    (void)WaitForSingleObject(ctx->start, INFINITE);
    ctx->fn(ctx->arg);
    return 0;
}

int xmp_test_run_two_threads(xmp_test_thread_fn a, void *a_arg,
                             xmp_test_thread_fn b, void *b_arg)
{
    if (!a || !b) {
        return 1;
    }
    HANDLE start = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!start) {
        return 1;
    }
    win_thread_ctx ca = { a, a_arg, start };
    win_thread_ctx cb = { b, b_arg, start };
    HANDLE ta = CreateThread(NULL, 0, win_thread_entry, &ca, 0, NULL);
    if (!ta) {
        CloseHandle(start);
        return 1;
    }
    HANDLE tb = CreateThread(NULL, 0, win_thread_entry, &cb, 0, NULL);
    if (!tb) {
        (void)SetEvent(start);
        (void)WaitForSingleObject(ta, INFINITE);
        CloseHandle(ta);
        CloseHandle(start);
        return 1;
    }
    (void)SetEvent(start);
    HANDLE handles[2] = { ta, tb };
    DWORD wait = WaitForMultipleObjects(2, handles, TRUE, INFINITE);
    CloseHandle(ta);
    CloseHandle(tb);
    CloseHandle(start);
    return wait == WAIT_OBJECT_0 ? 0 : 1;
}
#else
typedef struct {
    xmp_test_thread_fn fn;
    void *arg;
    pthread_mutex_t *mutex;
    pthread_cond_t *cond;
    int *arrived;
} posix_thread_ctx;

static void *posix_thread_entry(void *vp)
{
    posix_thread_ctx *ctx = vp;
    pthread_mutex_lock(ctx->mutex);
    (*ctx->arrived)++;
    pthread_cond_broadcast(ctx->cond);
    while (*ctx->arrived < 2) {
        pthread_cond_wait(ctx->cond, ctx->mutex);
    }
    pthread_mutex_unlock(ctx->mutex);
    ctx->fn(ctx->arg);
    return NULL;
}

int xmp_test_run_two_threads(xmp_test_thread_fn a, void *a_arg,
                             xmp_test_thread_fn b, void *b_arg)
{
    if (!a || !b) {
        return 1;
    }
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    if (pthread_mutex_init(&mutex, NULL) != 0) {
        return 1;
    }
    if (pthread_cond_init(&cond, NULL) != 0) {
        pthread_mutex_destroy(&mutex);
        return 1;
    }
    int arrived = 0;
    posix_thread_ctx ca = { a, a_arg, &mutex, &cond, &arrived };
    posix_thread_ctx cb = { b, b_arg, &mutex, &cond, &arrived };
    pthread_t ta;
    pthread_t tb;
    if (pthread_create(&ta, NULL, posix_thread_entry, &ca) != 0) {
        pthread_cond_destroy(&cond);
        pthread_mutex_destroy(&mutex);
        return 1;
    }
    if (pthread_create(&tb, NULL, posix_thread_entry, &cb) != 0) {
        pthread_mutex_lock(&mutex);
        arrived = 2;
        pthread_cond_broadcast(&cond);
        pthread_mutex_unlock(&mutex);
        (void)pthread_join(ta, NULL);
        pthread_cond_destroy(&cond);
        pthread_mutex_destroy(&mutex);
        return 1;
    }
    int joined_a = pthread_join(ta, NULL) == 0;
    int joined_b = pthread_join(tb, NULL) == 0;
    pthread_cond_destroy(&cond);
    pthread_mutex_destroy(&mutex);
    return (joined_a && joined_b) ? 0 : 1;
}
#endif

#ifdef _WIN32
typedef struct {
    xmp_test_thread_fn fn;
    void *arg;
    HANDLE start;
} win_group_ctx;

static DWORD WINAPI win_group_entry(LPVOID vp)
{
    win_group_ctx *ctx = vp;
    (void)WaitForSingleObject(ctx->start, INFINITE);
    ctx->fn(ctx->arg);
    return 0;
}

int xmp_test_run_threads(size_t count, xmp_test_thread_fn fn,
                         void *const *args)
{
    if (count == 0 || count > (size_t)MAXIMUM_WAIT_OBJECTS || fn == NULL ||
        args == NULL) {
        return 1;
    }
    HANDLE start = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (start == NULL) {
        return 1;
    }
    win_group_ctx *ctxs = calloc(count, sizeof(*ctxs));
    HANDLE *threads = calloc(count, sizeof(*threads));
    if (ctxs == NULL || threads == NULL) {
        free(ctxs);
        free(threads);
        CloseHandle(start);
        return 1;
    }
    size_t created = 0;
    for (size_t i = 0; i < count; i++) {
        ctxs[i].fn = fn;
        ctxs[i].arg = args[i];
        ctxs[i].start = start;
        threads[i] = CreateThread(NULL, 0, win_group_entry, &ctxs[i], 0, NULL);
        if (threads[i] == NULL) {
            (void)SetEvent(start);
            for (size_t j = 0; j < created; j++) {
                (void)WaitForSingleObject(threads[j], INFINITE);
                CloseHandle(threads[j]);
            }
            free(ctxs);
            free(threads);
            CloseHandle(start);
            return 1;
        }
        created++;
    }
    (void)SetEvent(start);
    DWORD wait = WaitForMultipleObjects((DWORD)count, threads, TRUE, INFINITE);
    for (size_t i = 0; i < count; i++) {
        CloseHandle(threads[i]);
    }
    free(ctxs);
    free(threads);
    CloseHandle(start);
    return wait == WAIT_OBJECT_0 ? 0 : 1;
}
#else
typedef struct {
    xmp_test_thread_fn fn;
    void *arg;
    pthread_mutex_t *mutex;
    pthread_cond_t *cond;
    size_t *arrived;
    size_t target;
} posix_group_ctx;

static void *posix_group_entry(void *vp)
{
    posix_group_ctx *ctx = vp;
    pthread_mutex_lock(ctx->mutex);
    (*ctx->arrived)++;
    pthread_cond_broadcast(ctx->cond);
    while (*ctx->arrived < ctx->target) {
        pthread_cond_wait(ctx->cond, ctx->mutex);
    }
    pthread_mutex_unlock(ctx->mutex);
    ctx->fn(ctx->arg);
    return NULL;
}

int xmp_test_run_threads(size_t count, xmp_test_thread_fn fn,
                         void *const *args)
{
    if (count == 0 || count > 64 || fn == NULL || args == NULL) {
        return 1;
    }
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    if (pthread_mutex_init(&mutex, NULL) != 0) {
        return 1;
    }
    if (pthread_cond_init(&cond, NULL) != 0) {
        pthread_mutex_destroy(&mutex);
        return 1;
    }
    posix_group_ctx *ctxs = calloc(count, sizeof(*ctxs));
    pthread_t *threads = calloc(count, sizeof(*threads));
    if (ctxs == NULL || threads == NULL) {
        free(ctxs);
        free(threads);
        pthread_cond_destroy(&cond);
        pthread_mutex_destroy(&mutex);
        return 1;
    }
    size_t arrived = 0;
    size_t created = 0;
    for (size_t i = 0; i < count; i++) {
        ctxs[i].fn = fn;
        ctxs[i].arg = args[i];
        ctxs[i].mutex = &mutex;
        ctxs[i].cond = &cond;
        ctxs[i].arrived = &arrived;
        ctxs[i].target = count;
        if (pthread_create(&threads[i], NULL, posix_group_entry, &ctxs[i]) !=
            0) {
            pthread_mutex_lock(&mutex);
            arrived = count;
            pthread_cond_broadcast(&cond);
            pthread_mutex_unlock(&mutex);
            for (size_t j = 0; j < created; j++) {
                (void)pthread_join(threads[j], NULL);
            }
            free(ctxs);
            free(threads);
            pthread_cond_destroy(&cond);
            pthread_mutex_destroy(&mutex);
            return 1;
        }
        created++;
    }
    int ok = 1;
    for (size_t i = 0; i < count; i++) {
        if (pthread_join(threads[i], NULL) != 0) {
            ok = 0;
        }
    }
    free(ctxs);
    free(threads);
    pthread_cond_destroy(&cond);
    pthread_mutex_destroy(&mutex);
    return ok ? 0 : 1;
}
#endif
