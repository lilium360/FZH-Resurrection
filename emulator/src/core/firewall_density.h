// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

#include "common/types.h"

/// Firewall Zero Hour 1.83: the pixel density the player chose holds in the matches too.
///
/// The launcher sets vr.PixelDensity in a pak. Nearly every map sets it again as it begins
/// (UFCGameUserSettings::SetSuperSampling), each to its own value and with a higher priority, so
/// that what the player had chosen was seen in the menus only: a slow PC gained nothing from a lower
/// one, and a headset much finer than the PlayStation VR nothing from a higher one (the maps ask for
/// 0.8 or 0.9, about 1100 pixels across for each eye, and what is far off crawls and breaks up).
/// The map's value is now multiplied by the player's, but goes no higher than the larger of the two:
/// the lobby asks for 1.23 already, and the game's memory is made for the player's (ExtraMemoryMb in
/// known_title.cpp).
namespace Core::KnownTitle::FirewallDensity {

// UFCGameUserSettings, slot 0x2e0 (the density to set, in xmm0): push rbp; mov rbp, rsp; push r15
constexpr u32 SetAt = 0x35a8650;
constexpr std::array<u8, 6> SetCode{0x55, 0x48, 0x89, 0xe5, 0x41, 0x57};
constexpr u32 Spare = 0x4b7c8c0; ///< unused bytes at the end of the code, past the others'
constexpr size_t SpareSize = 36;
constexpr size_t ChosenAt = 32; ///< in them

/// All or nothing: false, with nothing written, where the image is not as expected.
inline bool Apply(std::span<u8> image, double chosen) {
    if (image.size() < Spare + SpareSize ||
        std::memcmp(image.data() + SetAt, SetCode.data(), SetCode.size()) != 0 ||
        !std::ranges::all_of(image.subspan(Spare, SpareSize), [](u8 b) { return b == 0; })) {
        return false;
    }
    u8* const spare = image.data() + Spare;
    const float value = static_cast<float>(std::clamp(chosen, 0.25, 2.0));
    std::memcpy(spare + ChosenAt, &value, sizeof(value));
    // vmaxss xmm1, xmm0, [chosen]; vmulss xmm0, xmm0, [chosen]; vminss xmm0, xmm0, xmm1;
    // what was there; jmp back
    std::ranges::copy(std::array<u8, 20>{0xc5, 0xfa, 0x5f, 0x0d, ChosenAt - 8, 0, 0, 0,
                                         0xc5, 0xfa, 0x59, 0x05, ChosenAt - 16, 0, 0, 0,
                                         0xc5, 0xfa, 0x5d, 0xc1},
                      spare);
    std::ranges::copy(SetCode, spare + 20);
    const auto jump = [&](u32 from, u32 to) {
        const s32 distance = static_cast<s32>(to - (from + 5));
        image[from] = 0xe9;
        std::memcpy(image.data() + from + 1, &distance, sizeof(distance));
    };
    jump(Spare + 26, SetAt + 6);
    jump(SetAt, Spare);
    image[SetAt + 5] = 0x90;
    return true;
}

} // namespace Core::KnownTitle::FirewallDensity
