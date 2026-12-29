// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

#include "common/types.h"

/// Firewall Zero Hour 1.83: the "NETWORK ERROR" after a purchase that went well.
///
/// The shop's screens ask a job on another thread for the items of a category and draw again at
/// once, before the answer. A list that is empty at that moment is taken for a network failure:
/// the message comes up, its CONFIRM leaves the page, and the player has to go back in to equip
/// what they bought, though the list is there a few milliseconds later. Each of the two
/// screens (the loadout's list, the contractor's and weapon's cosmetics) shows the message in a
/// place of its own; there it now looks first whether a list is still to come (+0x63a wanted,
/// +0x63b asked for) and then shows nothing. An empty list with none to come is still an error.
///
/// The same message came for a second reason. After every purchase the list of what is owned comes
/// back, and the game then claims by itself the rewards the player has earned, several at once
/// (AFWPurchaseManager::PurchaseMultipleItems, which nothing else calls). One that wants a higher
/// rank than the player's is refused, and the open page showed the refusal as its own. Rewards that
/// cannot be claimed yet are now passed over in silence, and tried again the next time as before.
namespace Core::KnownTitle::FirewallShop {

struct Screen {
    u32 at;    ///< where the message begins: lea rdi, [screen+0x2c8]
    u32 quiet; ///< the function's own way out without a message
    u32 spare; ///< unused bytes at the end of the code
    u8 screen; ///< the register with the screen, as the last byte of the opcode has it
};

constexpr std::array<Screen, 2> Screens{{
    {0x38e60e7, 0x38e67a8, 0x4b7c400, 0xbd}, // the loadout, in r13
    {0x38df476, 0x38df44a, 0x4b7c440, 0xbf}, // the cosmetics, in r15
}};

// The refusal: mov r13, [the stack's guard]; lea r14, [the text's place]. From the second on it
// makes the text and tells whoever listens, which is the pages alone.
constexpr u32 RefusalAt = 0x392d36e;
constexpr std::array<u8, 14> RefusalCode{0x4c, 0x8b, 0x2d, 0x2b, 0x3c, 0x97, 0x01,
                                         0x4c, 0x8d, 0xb5, 0x10, 0xfe, 0xff, 0xff};
constexpr u32 RefusalTells = RefusalAt + 7;
constexpr u32 RefusalOut = 0x392de20; ///< the function's own way out

constexpr size_t LeaSize = 7;
constexpr size_t LookSize = 27;

inline std::array<u8, LeaSize> Lea(const Screen& s) {
    return {0x49, 0x8d, s.screen, 0xc8, 0x02, 0x00, 0x00};
}

/// All or nothing: false, with nothing written, where the image is not as expected.
inline bool Apply(std::span<u8> image) {
    for (const Screen& s : Screens) {
        const auto lea = Lea(s);
        if (image.size() < s.spare + LookSize ||
            std::memcmp(image.data() + s.at, lea.data(), lea.size()) != 0 ||
            !std::ranges::all_of(image.subspan(s.spare, LookSize), [](u8 b) { return b == 0; })) {
            return false;
        }
    }
    if (std::memcmp(image.data() + RefusalAt, RefusalCode.data(), RefusalCode.size()) != 0) {
        return false;
    }
    const auto jump = [&](u32 from, u32 to, std::initializer_list<u8> opcode) {
        const s32 distance = static_cast<s32>(to - (from + opcode.size() + sizeof(s32)));
        std::ranges::copy(opcode, image.data() + from);
        std::memcpy(image.data() + from + opcode.size(), &distance, sizeof(distance));
    };
    jump(RefusalTells, RefusalOut, {0xe9});
    image[RefusalTells + 5] = image[RefusalTells + 6] = 0x90;
    for (const Screen& s : Screens) {
        // cmp word [screen+0x63a], 0; jne quiet; the original lea; jmp back
        const std::array<u8, 9> pending{0x66, 0x41, 0x83, s.screen, 0x3a, 0x06, 0x00, 0x00, 0x00};
        std::ranges::copy(pending, image.data() + s.spare);
        jump(s.spare + 9, s.quiet, {0x0f, 0x85});
        std::ranges::copy(Lea(s), image.data() + s.spare + 15);
        jump(s.spare + 22, s.at + LeaSize, {0xe9});
        jump(s.at, s.spare, {0xe9});
        image[s.at + 5] = image[s.at + 6] = 0x90;
    }
    return true;
}

} // namespace Core::KnownTitle::FirewallShop
