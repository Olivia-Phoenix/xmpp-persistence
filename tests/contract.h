#ifndef XMP_TEST_CONTRACT_H
#define XMP_TEST_CONTRACT_H

#include "test_support.h"

int xmp_contract_archive(const xmp_test_backend *backend);
int xmp_contract_room(const xmp_test_backend *backend);
int xmp_contract_admin(const xmp_test_backend *backend);
int xmp_contract_roster(const xmp_test_backend *backend);
int xmp_contract_prefs(const xmp_test_backend *backend);

#endif
