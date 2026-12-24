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

xmp_status xmp_new_uid(xmp_persistence *p, char out[XMP_UID_BUF],
                       xmp_error *err)
{
    if (out) {
        out[0] = '\0';
    }
    if (!p || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!p->ops || !p->ops->new_uid) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = p->ops->new_uid(p, out, err);
    if (status != XMP_OK) {
        out[0] = '\0';
    }
    return status;
}

xmp_status xmp_append(xmp_txn *tx, const char *archive, const char *uid,
                      const xmp_new_message *entry, xmp_append_result *out,
                      xmp_error *err)
{
    if (out) {
        out->stored = false;
        out->ts = 0;
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->append) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->append(tx, archive, uid, entry, out, err);
    if (status != XMP_OK) {
        out->stored = false;
        out->ts = 0;
    }
    return status;
}

xmp_status xmp_page(xmp_txn *tx, const char *archive,
                    const xmp_archive_query *q, xmp_archive_page *out,
                    xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!tx || !out) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->page) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->page(tx, archive, q, out, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return status;
}

xmp_status xmp_bounds(xmp_txn *tx, const char *archive,
                      xmp_archive_bounds *out, bool *has_bounds,
                      xmp_error *err)
{
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (has_bounds) {
        *has_bounds = false;
    }
    if (!tx || !out || !has_bounds) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->bounds) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->bounds(tx, archive, out, has_bounds, err);
    if (status != XMP_OK) {
        memset(out, 0, sizeof(*out));
        *has_bounds = false;
    }
    return status;
}

xmp_status xmp_exists(xmp_txn *tx, const char *archive, const char *uid,
                      bool *exists, xmp_error *err)
{
    if (exists) {
        *exists = false;
    }
    if (!tx || !exists) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->exists) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->exists(tx, archive, uid, exists, err);
    if (status != XMP_OK) {
        *exists = false;
    }
    return status;
}

xmp_status xmp_redact(xmp_txn *tx, const char *archive, const char *uid,
                      bool *redacted, xmp_error *err)
{
    if (redacted) {
        *redacted = false;
    }
    if (!tx || !redacted) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->redact) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->redact(tx, archive, uid, redacted, err);
    if (status != XMP_OK) {
        *redacted = false;
    }
    return status;
}

xmp_status xmp_trim(xmp_txn *tx, const char *archive, int64_t keep_since,
                    int64_t *deleted, xmp_error *err)
{
    if (deleted) {
        *deleted = 0;
    }
    if (!tx || !deleted) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->trim) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status = tx->ops->trim(tx, archive, keep_since, deleted, err);
    if (status != XMP_OK) {
        *deleted = 0;
    }
    return status;
}

xmp_status xmp_purge_archive(xmp_txn *tx, const char *archive,
                             int64_t *deleted, xmp_error *err)
{
    if (deleted) {
        *deleted = 0;
    }
    if (!tx || !deleted) {
        xmp_err_set(err, XMP_INVALID_ARGUMENT);
        return XMP_INVALID_ARGUMENT;
    }
    if (!tx->ops || !tx->ops->purge_archive) {
        xmp_err_set(err, XMP_UNAVAILABLE);
        return XMP_UNAVAILABLE;
    }
    xmp_status status =
        tx->ops->purge_archive(tx, archive, deleted, err);
    if (status != XMP_OK) {
        *deleted = 0;
    }
    return status;
}
