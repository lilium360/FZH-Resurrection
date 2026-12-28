// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

#include "common/types.h"

/// Firewall Zero Hour 1.83: a player who leaves while the others are loading no longer ends the
/// match, which only the host decides.
///
/// Whenever a player leaves, the CONTRACTS game mode counts who is on their feet and ends the match
/// when that is nobody for one of the teams. It does so before the match has begun too, when the
/// players still loading have no body to be counted. Between players, who leaves before the match
/// is officially in progress now decides nothing; if somebody did, the teams are looked at once
/// when it begins, by who belongs to them. Matches against the guards are left as they are.
namespace Core::KnownTitle::FirewallMatchStart {

// AFWGameModeDownload::Logout, once the engine has let the player go and the bodies are counted:
// the tail call of the check of the teams.
constexpr u32 LeaveAt = 0x379bf5a;
constexpr std::array<u8, 25> LeaveCode{0x48, 0x8b, 0x03, 0x31, 0xf6, 0x31, 0xd2, 0x48, 0x89,
                                       0xdf, 0x48, 0x8b, 0x80, 0xf0, 0x09, 0x00, 0x00, 0x48,
                                       0x83, 0xc4, 0x08, 0x5b, 0x5d, 0xff, 0xe0};
// AFWGameModeGameplay::OnMatchStateSet: the call of what to do once officially in progress.
constexpr u32 BeginAt = 0x378be43;
constexpr std::array<u8, 9> BeginCode{0x48, 0x89, 0xdf, 0xff, 0x90, 0x90, 0x09, 0x00, 0x00};
constexpr u32 Spare = 0x4b7c800; ///< unused bytes at the end of the code, past move.cpp's
constexpr size_t SpareSize = 12;

constexpr u32 DownloadCheckTeams = 0x379e540; ///< of the CONTRACTS game mode alone
constexpr u32 IsAttacker = 0x38a0ef0;
constexpr u32 IsDefender = 0x38a1000;
// The names of the match states after the beginning.
constexpr std::array<u32, 4> BegunStates{
    0x59031c8, // OfficiallyInProgress
    0x5898d08, // WaitingPostMatch
    0x5898d10, // LeavingMap
    0x5898d18, // Aborted
};

// Offsets in the game mode and the game state.
constexpr size_t ObjectName = 0x18;
constexpr size_t ModeGameState = 0x378;
constexpr size_t ModeMatchState = 0x3b8;
constexpr size_t ModeAttackersUp = 0x988;
constexpr size_t StatePlayers = 0x330;
// Offsets in the game mode's virtual table.
constexpr size_t VirtualIsPvp = 0x938;
constexpr size_t VirtualBegin = 0x990;
constexpr size_t VirtualCheckTeams = 0x9f0;
constexpr size_t VirtualCountBodies = 0xac0;

inline u8* image_base{};

template <typename T>
T Read(const void* from, size_t offset = 0) {
    T value;
    std::memcpy(&value, static_cast<const u8*>(from) + offset, sizeof(T));
    return value;
}

template <typename Result = void, typename... Args>
Result CallVirtual(void* object, size_t offset, Args... args) {
    using Function = Result PS4_SYSV_ABI (*)(void*, Args...);
    return Read<Function>(Read<const void*>(object), offset)(object, args...);
}

/// The game mode of the match that somebody left before it began. The name tells it from a later
/// one at the same address.
struct LeftEarly {
    const void* mode{};
    u64 name{};
};
inline LeftEarly left_early;

inline void CheckTeams(void* mode) {
    CallVirtual<void, void*, void*>(mode, VirtualCheckTeams, nullptr, nullptr);
}

inline void PS4_SYSV_ABI OnLeave(void* mode) {
    const u64 state = Read<u64>(mode, ModeMatchState);
    const bool begun = std::ranges::any_of(
        BegunStates, [&](u32 name) { return Read<u64>(image_base, name) == state; });
    if (begun || !CallVirtual<bool>(mode, VirtualIsPvp)) {
        CheckTeams(mode);
        return;
    }
    left_early = {mode, Read<u64>(mode, ObjectName)};
}

inline void PS4_SYSV_ABI OnBegin(void* mode) {
    CallVirtual(mode, VirtualBegin);
    const bool left = left_early.mode == mode && left_early.name == Read<u64>(mode, ObjectName);
    left_early = {};
    const auto* state = Read<const u8*>(mode, ModeGameState);
    if (!left || state == nullptr ||
        Read<u8*>(Read<const void*>(mode), VirtualCheckTeams) != image_base + DownloadCheckTeams) {
        return;
    }
    using Belongs = bool PS4_SYSV_ABI (*)(const void*);
    const auto is_attacker = reinterpret_cast<Belongs>(image_base + IsAttacker);
    const auto is_defender = reinterpret_cast<Belongs>(image_base + IsDefender);
    const auto* const* players = Read<const void* const*>(state, StatePlayers);
    const s32 count = Read<s32>(state, StatePlayers + 8);
    bool attackers = false;
    bool defenders = false;
    for (s32 i = 0; i < count; ++i) {
        if (players[i] != nullptr) {
            attackers |= is_attacker(players[i]);
            defenders |= is_defender(players[i]);
        }
    }
    CallVirtual(mode, VirtualCountBodies);
    // The title's check looks at the attackers first: with none on their feet yet it would have
    // them lose even though it is the defenders who are gone.
    if (!attackers || (!defenders && Read<s32>(mode, ModeAttackersUp) > 0)) {
        CheckTeams(mode);
    }
}

/// All or nothing: false, with nothing written, where the image is not as expected.
inline bool Apply(std::span<u8> image) {
    const auto holds = [&](u32 at, const auto& code) {
        return std::memcmp(image.data() + at, code.data(), code.size()) == 0;
    };
    if (image.size() < BegunStates[0] + sizeof(u64) || !holds(LeaveAt, LeaveCode) ||
        !holds(BeginAt, BeginCode) || !holds(Spare, std::array<u8, SpareSize>{})) {
        return false;
    }
    image_base = image.data();
    // mov rax, function; jmp rax
    const auto jump = [&](u32 from, void PS4_SYSV_ABI (*function)(void*)) {
        const auto address = reinterpret_cast<u64>(function);
        std::ranges::copy(std::array<u8, 2>{0x48, 0xb8}, image.data() + from);
        std::memcpy(image.data() + from + 2, &address, sizeof(address));
        std::ranges::copy(std::array<u8, 2>{0xff, 0xe0}, image.data() + from + 10);
    };
    // mov rdi, rbx; add rsp, 8; pop rbx; pop rbp
    const std::array<u8, 9> leave{0x48, 0x89, 0xdf, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x5d};
    std::ranges::copy(leave, image.data() + LeaveAt);
    jump(LeaveAt + leave.size(), OnLeave);
    std::fill_n(image.data() + LeaveAt + leave.size() + SpareSize,
                LeaveCode.size() - leave.size() - SpareSize, u8{0xcc});
    // mov rdi, rbx; call spare; nop
    const s32 distance = static_cast<s32>(Spare - (BeginAt + 8));
    image[BeginAt + 3] = 0xe8;
    std::memcpy(image.data() + BeginAt + 4, &distance, sizeof(distance));
    image[BeginAt + 8] = 0x90;
    jump(Spare, OnBegin);
    return true;
}

} // namespace Core::KnownTitle::FirewallMatchStart
