// SPDX-License-Identifier: GPL-3.0-or-later
#include "../ProcessTime.h"

#include <windows.h>

#include <cstdint>

namespace opus::app::platform {

namespace {
std::uint64_t ticks(const FILETIME& time) noexcept {
    return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}
} // namespace

double millisecondsSinceProcessStart() noexcept {
    FILETIME creation{};
    FILETIME exitTime{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetProcessTimes(GetCurrentProcess(), &creation, &exitTime, &kernel, &user) == 0) {
        return -1.0;
    }
    FILETIME now{};
    GetSystemTimePreciseAsFileTime(&now);
    // FILETIME counts 100 ns intervals.
    return static_cast<double>(ticks(now) - ticks(creation)) / 10'000.0;
}

} // namespace opus::app::platform
