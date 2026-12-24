#ifndef XMPP_PERSISTENCE_SQLITE_H
#define XMPP_PERSISTENCE_SQLITE_H

#include "xmpp_persistence.h"

xmp_status xmp_sqlite_open(const char *path, xmp_persistence **out,
                           xmp_error *err);

#endif
