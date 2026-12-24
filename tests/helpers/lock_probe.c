#include <string.h>

#include "test_support.h"
#include "xmpp_persistence.h"
#include "xmpp_persistence_sqlite.h"

int main(int argc, char **argv)
{
    if (argc != 3) {
        return 2;
    }
    const char *mode = argv[1];
    const char *path = argv[2];
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_status status = xmp_sqlite_open(path, &p, &e);
    if (strcmp(mode, "locked") == 0) {
        int ok = (status == XMP_UNAVAILABLE && p == NULL);
        if (status == XMP_OK) {
            xmp_close(p);
        }
        return ok ? 0 : 1;
    }
    if (strcmp(mode, "free") == 0) {
        if (status != XMP_OK) {
            return 1;
        }
        xmp_close(p);
        return 0;
    }
    if (status == XMP_OK) {
        xmp_close(p);
    }
    return 2;
}
