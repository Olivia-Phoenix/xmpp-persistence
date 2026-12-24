#include "contract.h"
#include "xmpp_persistence_sqlite.h"

int main(void)
{
    xmp_test_backend backend = { "sqlite", xmp_sqlite_open };
    return xmp_contract_archive(&backend) == 0 ? 0 : 1;
}
