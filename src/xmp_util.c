#include "xmp_internal.h"

#include <stdint.h>
#include <stdio.h>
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

bool xmp_grow_array(void **items, size_t *cap, size_t need, size_t elem_size,
                    size_t initial)
{
    if (!items || !cap || elem_size == 0) {
        return false;
    }
    if (need <= *cap) {
        return true;
    }
    size_t next = *cap == 0 ? initial : *cap;
    if (next == 0) {
        return false;
    }
    while (next < need) {
        if (next > SIZE_MAX / 2) {
            return false;
        }
        next *= 2;
    }
    if (next > SIZE_MAX / elem_size) {
        return false;
    }
    void *grown = realloc(*items, next * elem_size);
    if (!grown) {
        return false;
    }
    *items = grown;
    *cap = next;
    return true;
}

xmp_status xmp_format_archive(const char *room, int64_t generation,
                              char **out, xmp_error *err)
{
    *out = NULL;
    size_t room_len = strlen(room);
    if (room_len > SIZE_MAX - 32) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    size_t size = room_len + 1 + 20 + 1;
    char *buf = malloc(size);
    if (!buf) {
        xmp_err_no_memory(err);
        return XMP_NO_MEMORY;
    }
    int n = snprintf(buf, size, "%s#%lld", room, (long long)generation);
    if (n < 0 || (size_t)n >= size) {
        free(buf);
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    *out = buf;
    return XMP_OK;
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
