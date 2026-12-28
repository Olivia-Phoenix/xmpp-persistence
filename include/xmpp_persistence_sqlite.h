#ifndef XMPP_PERSISTENCE_SQLITE_H
#define XMPP_PERSISTENCE_SQLITE_H

#include "xmpp_persistence.h"

typedef enum {
    XMP_SQLITE_SYNC_FULL = 0,
    XMP_SQLITE_SYNC_NORMAL = 1
} xmp_sqlite_sync_mode;

/* xmp_sqlite_open uses synchronous=FULL. NORMAL can lose recent commits on
 * power loss or OS crash. */
xmp_status xmp_sqlite_open(const char *path, xmp_persistence **out,
                           xmp_error *err);
xmp_status xmp_sqlite_open_with_sync(const char *path,
                                     xmp_sqlite_sync_mode sync,
                                     xmp_persistence **out, xmp_error *err);

#endif
