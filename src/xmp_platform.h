#ifndef XMP_PLATFORM_H
#define XMP_PLATFORM_H

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef struct {
    SRWLOCK lock;
} xmp_mutex;
#else
#include <pthread.h>

typedef struct {
    pthread_mutex_t lock;
} xmp_mutex;
#endif

void xmp_mutex_init(xmp_mutex *m);
void xmp_mutex_destroy(xmp_mutex *m);
void xmp_mutex_lock(xmp_mutex *m);
void xmp_mutex_unlock(xmp_mutex *m);

#endif
