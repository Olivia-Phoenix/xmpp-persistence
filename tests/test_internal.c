#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "test_support.h"
#include "xmp_internal.h"

static int test_format_archive(void)
{
    xmp_error e;
    char *archive = NULL;

    xmp_error_clear(&e);
    XMP_CHECK(xmp_format_archive("r@muc", 1, &archive, &e) == XMP_OK);
    XMP_CHECK(archive != NULL && strcmp(archive, "r@muc#1") == 0);
    free(archive);
    archive = NULL;

    xmp_error_clear(&e);
    XMP_CHECK(xmp_format_archive("harfleur@chat.shakespeare.lit", 12,
                                 &archive, &e) == XMP_OK);
    XMP_CHECK(archive != NULL &&
              strcmp(archive, "harfleur@chat.shakespeare.lit#12") == 0);
    free(archive);
    archive = NULL;

    xmp_error_clear(&e);
    XMP_CHECK(xmp_format_archive("r@muc", INT64_MAX, &archive, &e) == XMP_OK);
    XMP_CHECK(archive != NULL &&
              strcmp(archive, "r@muc#9223372036854775807") == 0);
    free(archive);
    return 0;
}

int main(void)
{
    if (test_format_archive() != 0) return 1;
    return 0;
}
