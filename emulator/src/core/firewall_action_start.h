// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

#include "common/types.h"

/// Firewall Zero Hour 1.83: an action of the hands begins once, and one throw is one grenade.
///
/// The animation node that plays the actions (FFCAnimNode_SequencePlayer) goes back to the
/// beginning when it is given another sequence, but looks at what it had been given a frame ago:
/// the engine reads the new one only after that. So an action played its first frame, began again
/// on the next, and told twice of whatever lay in the first. Nobody noticed as long as that frame
/// was short. When it took over 0.2 seconds, a grenade was thrown in it, and then once more. The
/// node now begins again as the new sequence is read.
namespace Core::KnownTitle::FirewallActionStart {

// FAnimNode_SequencePlayer::UpdateAssetPlayer: lea rdi, [rbx + 8]; mov rax, [r12];
// mov [rbp - 0x30], rax; call FExposedValueHandler::Execute
constexpr u32 ReadAt = 0x1b55dbe;
constexpr std::array<u8, 17> ReadCode{0x48, 0x8d, 0x7b, 0x08, 0x49, 0x8b, 0x04, 0x24, 0x48,
                                      0x89, 0x45, 0xd0, 0xe8, 0x01, 0xe0, 0xff, 0xff};
constexpr u32 CallAt = ReadAt + 12;
constexpr u32 ReadInputs = 0x1b53dd0;
constexpr u32 Spare = 0x4b7c900; ///< unused bytes at the end of the code, past the others'
constexpr size_t SpareSize = 12;

// FFCAnimNode_SequencePlayer: its virtual table, and its own UpdateAssetPlayer, which compares the
// sequences and leaves the rest to the engine's: this is how the offsets below are known.
constexpr u32 NodeTable = 0x50fc470;
constexpr u32 NodeUpdate = 0x35516f0;
constexpr std::array<u8, 44> NodeUpdateCode{
    0x55, 0x48, 0x89, 0xe5, 0x80, 0x7f, 0x70, 0x00, 0x74, 0x07, 0xc7, 0x47, 0x40, 0x00, 0x00,
    0x00, 0x00, 0x48, 0x8b, 0x47, 0x58, 0x48, 0x3b, 0x47, 0x78, 0x74, 0x0b, 0x48, 0x89, 0x47,
    0x78, 0xc7, 0x47, 0x40, 0x00, 0x00, 0x00, 0x00, 0x5d, 0xe9, 0x84, 0x46, 0x60, 0xfe};
// Offsets in the node.
constexpr size_t NodeInputs = 0x8;
constexpr size_t NodeTime = 0x40;
constexpr size_t NodeSequence = 0x58;
constexpr size_t NodeLastSequence = 0x78;

inline u8* image_base{};

inline void PS4_SYSV_ABI OnRead(u8* inputs, const void* context) {
    using Execute = void PS4_SYSV_ABI (*)(u8*, const void*);
    reinterpret_cast<Execute>(image_base + ReadInputs)(inputs, context);
    u8* const node = inputs - NodeInputs;
    const u8* table;
    std::memcpy(&table, node, sizeof(table));
    if (table != image_base + NodeTable ||
        std::memcmp(node + NodeSequence, node + NodeLastSequence, sizeof(u64)) == 0) {
        return;
    }
    // Noted, so that the node does not begin again on the next frame.
    std::memcpy(node + NodeLastSequence, node + NodeSequence, sizeof(u64));
    std::memset(node + NodeTime, 0, sizeof(float));
}

/// All or nothing: false, with nothing written, where the image is not as expected.
inline bool Apply(std::span<u8> image) {
    const auto holds = [&](u32 at, const auto& code) {
        return std::memcmp(image.data() + at, code.data(), code.size()) == 0;
    };
    if (image.size() < NodeTable || !holds(ReadAt, ReadCode) ||
        !holds(NodeUpdate, NodeUpdateCode) ||
        !std::ranges::all_of(image.subspan(Spare, SpareSize), [](u8 b) { return b == 0; })) {
        return false;
    }
    image_base = image.data();
    // mov rax, OnRead; jmp rax
    const auto address = reinterpret_cast<u64>(&OnRead);
    std::ranges::copy(std::array<u8, 2>{0x48, 0xb8}, image.data() + Spare);
    std::memcpy(image.data() + Spare + 2, &address, sizeof(address));
    std::ranges::copy(std::array<u8, 2>{0xff, 0xe0}, image.data() + Spare + 10);
    const s32 distance = static_cast<s32>(Spare - (CallAt + 5));
    std::memcpy(image.data() + CallAt + 1, &distance, sizeof(distance));
    return true;
}

} // namespace Core::KnownTitle::FirewallActionStart
