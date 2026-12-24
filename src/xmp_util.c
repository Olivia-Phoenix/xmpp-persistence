#include "xmp_internal.h"

#include <stdlib.h>
#include <string.h>

char *xmp_strdup(const char *s)
{
    if (!s) {
        return NULL;
    }
    size_t len = strlen(s) + 1;
    char *copy = malloc(len);
    if (!copy) {
        return NULL;
    }
    memcpy(copy, s, len);
    return copy;
}

void *xmp_memdup(const void *data, size_t len)
{
    if (!data) {
        return NULL;
    }
    void *copy = malloc(len ? len : 1);
    if (!copy) {
        return NULL;
    }
    if (len) {
        memcpy(copy, data, len);
    }
    return copy;
}

bool xmp_uid_valid(const char *uid)
{
    if (!uid) {
        return false;
    }
    for (size_t i = 0; i < XMP_UID_LEN; i++) {
        char c = uid[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') {
                return false;
            }
            continue;
        }
        bool lower_hex =
            (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!lower_hex) {
            return false;
        }
        if (i == 14 && c != '4') {
            return false;
        }
        if (i == 19 && c != '8' && c != '9' && c != 'a' && c != 'b') {
            return false;
        }
    }
    return uid[XMP_UID_LEN] == '\0';
}

void xmp_err_set(xmp_error *err, xmp_status code)
{
    if (!err) {
        return;
    }
    memset(err, 0, sizeof(*err));
    err->code = code;
}

void xmp_err_not_found(xmp_error *err, xmp_not_found_kind kind, const char *id)
{
    if (!err) {
        return;
    }
    memset(err, 0, sizeof(*err));
    err->code = XMP_NOT_FOUND;
    err->kind = kind;
    if (id) {
        size_t len = strlen(id);
        if (len > XMP_ERROR_ID_MAX - 1) {
            len = XMP_ERROR_ID_MAX - 1;
        }
        memcpy(err->id, id, len);
        err->id[len] = '\0';
    }
}

void xmp_err_no_memory(xmp_error *err)
{
    xmp_err_set(err, XMP_NO_MEMORY);
}
