#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "test_support.h"
#include "xmpp_persistence.h"
#include "xmpp_persistence_sqlite.h"

int main(int argc, char **argv)
{
    if (argc != 2) {
        return 2;
    }
    xmp_persistence *p = NULL;
    xmp_error e;
    xmp_txn *tx = NULL;
    xmp_append_result r;
    char u1[XMP_UID_BUF];
    char u2[XMP_UID_BUF];
    xmp_test_uid(u1, 1);
    xmp_test_uid(u2, 2);
    if (xmp_sqlite_open(argv[1], &p, &e) != XMP_OK) {
        return 3;
    }
    xmp_new_message m = xmp_test_msg(
        "bob@x", 1000, "<message>committed</message>", "committed");
    if (xmp_write_begin(p, &tx, &e) != XMP_OK) {
        return 4;
    }
    if (xmp_append(tx, "alice@x", u1, &m, &r, &e) != XMP_OK) {
        return 5;
    }
    if (xmp_commit(tx, &e) != XMP_OK) {
        return 6;
    }
    m.ts = 2000;
    m.stanza.data = (const uint8_t *)"<message>uncommitted</message>";
    m.stanza.len = strlen((const char *)m.stanza.data);
    m.body = "uncommitted";
    if (xmp_write_begin(p, &tx, &e) != XMP_OK) {
        return 7;
    }
    if (xmp_append(tx, "alice@x", u2, &m, &r, &e) != XMP_OK) {
        return 8;
    }
    _exit(0); /* hard exit with open uncommitted write txn */
}
