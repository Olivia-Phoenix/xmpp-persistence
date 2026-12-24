#include "xmp_internal.h"

#include <stdlib.h>
#include <string.h>

void xmp_error_clear(xmp_error *err)
{
    if (err) {
        memset(err, 0, sizeof(*err));
    }
}

void xmp_close(xmp_persistence *p)
{
    if (!p) {
        return;
    }
    if (p->ops && p->ops->close) {
        p->ops->close(p);
        return;
    }
    free(p);
}

xmp_status xmp_read_begin(xmp_persistence *p, xmp_txn **out, xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    if (!p || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!p->ops || !p->ops->read_begin) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = p->ops->read_begin(p, out, err);
    if (status != XMP_OK) {
        *out = NULL;
    }
    return status;
}

xmp_status xmp_write_begin(xmp_persistence *p, xmp_txn **out, xmp_error *err)
{
    if (out) {
        *out = NULL;
    }
    if (!p || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!p->ops || !p->ops->write_begin) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = p->ops->write_begin(p, out, err);
    if (status != XMP_OK) {
        *out = NULL;
    }
    return status;
}

xmp_status xmp_commit(xmp_txn *tx, xmp_error *err)
{
    if (!tx) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->commit) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    return tx->ops->commit(tx, err);
}

void xmp_rollback(xmp_txn *tx)
{
    if (!tx) {
        return;
    }
    if (tx->ops && tx->ops->rollback) {
        tx->ops->rollback(tx);
    }
}
