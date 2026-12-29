#include "contract.h"
#include "xmpp_persistence_sqlite.h"

int main(void)
{
    xmp_test_backend backend = { "sqlite", xmp_sqlite_open };
    int archive_failures = xmp_contract_archive(&backend);
    int room_failures = xmp_contract_room(&backend);
    int admin_failures = xmp_contract_admin(&backend);
    int roster_failures = xmp_contract_roster(&backend);
    int prefs_failures = xmp_contract_prefs(&backend);
    return (archive_failures == 0 && room_failures == 0 &&
            admin_failures == 0 && roster_failures == 0 &&
            prefs_failures == 0)
               ? 0
               : 1;
}
