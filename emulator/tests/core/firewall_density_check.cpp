// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of the pixel density a map sets, run through the changed code itself in an image that
// holds nothing else of the title. A plain program, as the other checks built with the emulator:
// it prints each failed check and exits with 1 if there was one.

#include <cstdio>
#include <initializer_list>

#include <windows.h>

#include "core/firewall_density.h"

using namespace Core::KnownTitle::FirewallDensity;

namespace {

int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                    \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

constexpr size_t ImageSize = 0x4b80000;

/// What the title sets when a map asks for `asked` and the player has chosen `chosen`.
float Sets(double chosen, float asked) {
    u8* const image = static_cast<u8*>(
        VirtualAlloc(nullptr, ImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    std::ranges::copy(SetCode, image + SetAt);
    // In the place of the rest: pop r15; pop rbp; ret, and the density is what comes back.
    std::ranges::copy(std::initializer_list<u8>{0x41, 0x5f, 0x5d, 0xc3}, image + SetAt + 6);
    image[SetAt + 1] ^= 0x55;
    CHECK(!Apply({image, ImageSize}, chosen) && image[Spare] == 0);
    image[SetAt + 1] ^= 0x55;
    CHECK(Apply({image, ImageSize}, chosen));
    const float set = reinterpret_cast<float (*)(float)>(image + SetAt)(asked);
    // Not twice.
    CHECK(!Apply({image, ImageSize}, chosen));
    VirtualFree(image, 0, MEM_RELEASE);
    return set;
}

} // namespace

int main() {
    CHECK(Sets(1.0, 1.12f) == 1.12f);
    CHECK(Sets(0.5, 1.12f) == 0.56f);
    CHECK(Sets(1.5, 0.8f) == 0.8f * 1.5f);
    CHECK(Sets(2.0, 0.9f) == 1.8f);
    CHECK(Sets(1.4, 1.23f) == 1.4f);  // no higher than the player's
    CHECK(Sets(1.2, 1.23f) == 1.23f); // nor lower than the map's
    CHECK(Sets(9.0, 0.8f) == 1.6f);  // nonsense in the pak
    CHECK(Sets(0.0, 1.0f) == 0.25f);
    if (failures == 0) {
        std::printf("density checks passed\n");
    }
    return failures != 0;
}
