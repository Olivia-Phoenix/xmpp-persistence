#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "xmp_platform.h"

#ifdef _WIN32
void xmp_mutex_init(xmp_mutex *m)
{
    InitializeSRWLock(&m->lock);
}

void xmp_mutex_destroy(xmp_mutex *m)
{
    (void)m;
}

void xmp_mutex_lock(xmp_mutex *m)
{
    AcquireSRWLockExclusive(&m->lock);
}

void xmp_mutex_unlock(xmp_mutex *m)
{
    ReleaseSRWLockExclusive(&m->lock);
}
#else
void xmp_mutex_init(xmp_mutex *m)
{
    (void)pthread_mutex_init(&m->lock, NULL);
}

void xmp_mutex_destroy(xmp_mutex *m)
{
    (void)pthread_mutex_destroy(&m->lock);
}

void xmp_mutex_lock(xmp_mutex *m)
{
    (void)pthread_mutex_lock(&m->lock);
}

void xmp_mutex_unlock(xmp_mutex *m)
{
    (void)pthread_mutex_unlock(&m->lock);
}
#endif
