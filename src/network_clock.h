#pragma once
#include <stdint.h>

namespace network {
using CancelCheck=bool (*)();
bool ensureClockSynced(uint32_t timeoutMs,CancelCheck cancelled=nullptr);
}
