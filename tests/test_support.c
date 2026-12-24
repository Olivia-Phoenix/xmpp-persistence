#include "test_support.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#else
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
