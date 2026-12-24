#include <stdio.h>
#include <string.h>

#include "xmpp_persistence.h"

int main(void)
{
    if (strcmp(xmp_version(), XMP_VERSION_STRING) != 0) {
        fprintf(stderr, "version mismatch\n");
        return 1;
    }
    puts("xmpp-persistence scaffold ok");
    return 0;
}
