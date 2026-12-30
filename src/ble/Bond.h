#pragma once
#include <LEBondStore.h>

namespace Bluetooth {
status_t SaveRadioBond(const char* directory, const uint8 local[6], const uint8 peer[6], uint8 type,
    const LELegacyBondKey& bond);
}
