#include "sqlite/xmp_sqlite_internal.h"
#include "contract.h"
#include "test_support.h"

#include <stdio.h>
#include <string.h>

static xmp_status alt_open(const char *path, xmp_persistence **out,
                           xmp_error *err)
{
    return xmp_sqlite_open_variant(path, XMP_SQLITE_ORDER_TEXT,
                                   XMP_SQLITE_SYNC_FULL, out, err);
}

static int alt_text_order_schema_check(void)
{
    xmp_test_backend backend = { "sqlite-text-order-schema", alt_open };
    xmp_test_db db;
    memset(&db, 0, sizeof(db));
    xmp_persistence *p = NULL;
    sqlite3 *raw = NULL;
    sqlite3_stmt *stmt = NULL;
    int ok = 0;

    if (xmp_test_open(&backend, "alt-schema", &db, &p) != XMP_OK) {
        return 1;
    }

    xmp_txn *tx = xmp_test_write(p);
    int append_ok = 1;
    for (unsigned i = 0; i < 3; i++) {
        char uid[XMP_UID_BUF];
        xmp_test_uid(uid, i + 1);
        xmp_new_message msg =
            xmp_test_msg("bob@example.com", (int64_t)(1000 + i),
                         "<message>text</message>", "body");
        xmp_append_result result;
        xmp_error err;
        xmp_error_clear(&err);
        xmp_status status =
            xmp_append(tx, "alice@example.com", uid, &msg, &result, &err);
        if (status != XMP_OK || !result.stored) {
            append_ok = 0;
            break;
        }
    }
    if (!append_ok) {
        xmp_test_rollback(tx);
        goto cleanup;
    }
    xmp_test_commit(tx);

    xmp_close(p);
    p = NULL;

    int rc = sqlite3_open_v2(db.path, &raw, SQLITE_OPEN_READONLY, NULL);
    if (rc != SQLITE_OK) {
        goto cleanup;
    }

    rc = sqlite3_prepare_v2(
        raw,
        "SELECT type FROM pragma_table_info('messages') WHERE name='seq'",
        -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        goto cleanup;
    }
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        goto cleanup;
    }
    const unsigned char *type = sqlite3_column_text(stmt, 0);
    if (!type || sqlite3_column_bytes(stmt, 0) != 4 ||
        memcmp(type, "TEXT", 4) != 0) {
        goto cleanup;
    }
    (void)sqlite3_finalize(stmt);
    stmt = NULL;

    rc = sqlite3_prepare_v2(
        raw, "SELECT seq FROM messages ORDER BY rowid ASC", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        goto cleanup;
    }
    char prev[21];
    prev[0] = '\0';
    int rows = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const unsigned char *seq_text = sqlite3_column_text(stmt, 0);
        int bytes = sqlite3_column_bytes(stmt, 0);
        if (!seq_text || bytes != 20) {
            goto cleanup;
        }
        char current[21];
        memcpy(current, seq_text, 20);
        current[20] = '\0';
        for (int i = 0; i < 20; i++) {
            if (current[i] < '0' || current[i] > '9') {
                goto cleanup;
            }
        }
        if (rows > 0 && strcmp(prev, current) >= 0) {
            goto cleanup;
        }
        memcpy(prev, current, sizeof(prev));
        rows++;
    }
    if (rc != SQLITE_DONE || rows != 3) {
        goto cleanup;
    }
    ok = 1;

cleanup:
    if (stmt) {
        (void)sqlite3_finalize(stmt);
    }
    if (raw) {
        sqlite3_close(raw);
    }
    if (p) {
        xmp_close(p);
    }
    xmp_test_db_cleanup(&db);
    return ok ? 0 : 1;
}

int main(void)
{
    xmp_test_backend backend = { "sqlite-text-order", alt_open };
    int failures = 0;
    failures += xmp_contract_archive(&backend);
    failures += xmp_contract_room(&backend);
    failures += xmp_contract_admin(&backend);
    failures += xmp_contract_roster(&backend);
    failures += xmp_contract_prefs(&backend);
    if (alt_text_order_schema_check() != 0) {
        failures++;
    }
    return failures == 0 ? 0 : 1;
}
