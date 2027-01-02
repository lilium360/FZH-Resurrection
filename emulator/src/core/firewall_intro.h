// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <span>

#include "common/types.h"

/// Firewall Zero Hour 1.83: the legal text, the publisher's logo and First Contact's film before
/// the title can be skipped.
///
/// The title level's blueprint (BP_StartupUIController) shows them one after the other, with a
/// delay of the engine between each and the next, over twenty seconds in all, and has a way of its
/// own straight to the title for when the game is not to play them. A press ends the delay that is
/// running and has the blueprint go on from there.
namespace Core::KnownTitle::FirewallIntro {

// UFWGameInstance::ShouldPlayStartupMovies, whole: return this->bPlayStartupMovies. The title level
// asks as it begins, and nobody else does.
constexpr u32 AskAt = 0x373eed0;
constexpr std::array<u8, 12> AskCode{0x55, 0x48, 0x89, 0xe5, 0x8a, 0x87,
                                     0x5d, 0x0d, 0x00, 0x00, 0x5d, 0xc3};
constexpr size_t InstancePlays = 0xd5d;
// FDelayAction::UpdateOperation: push rbp; mov rbp, rsp; push r15
constexpr u32 UpdateAt = 0x1f99430;
constexpr std::array<u8, 6> UpdateCode{0x55, 0x48, 0x89, 0xe5, 0x41, 0x57};
constexpr u32 Spare = 0x4b7c940; ///< unused bytes at the end of the code, past the others'
constexpr size_t SpareSize = 35;

// Offsets in the delay: the seconds left, and where which function goes on afterwards.
constexpr size_t DelaySeconds = 0x8;
constexpr size_t DelayFunction = 0x10;
constexpr size_t DelayLink = 0x18;
constexpr size_t DelayTarget = 0x1c;
// Places in the blueprint: what follows the legal text, what follows the film's end, and the title
// without any of them.
constexpr u32 AfterLegal = 144;
constexpr u32 AfterAll = 596;
constexpr u32 StraightToTitle = 5057;

/// What is done outside the game's code: called as the intro begins, and once it is over.
struct Events {
    void (*begins)() = nullptr;
    void (*ends)(bool skipped) = nullptr;
};

inline Events events;
inline std::atomic<bool> playing{};
inline std::atomic<bool> wanted{};
/// The blueprint the delays belong to, once its first one is known (the game's thread only).
inline u64 function{};
inline u64 target{};

template <typename T>
T Read(const u8* from, size_t offset) {
    T value;
    std::memcpy(&value, from + offset, sizeof(T));
    return value;
}

inline void End(bool skipped) {
    playing = false;
    if (events.ends != nullptr) {
        events.ends(skipped);
    }
}

inline bool PS4_SYSV_ABI OnAsk(const u8* instance) {
    const bool plays = instance[InstancePlays] != 0;
    function = target = 0;
    wanted = false;
    playing = plays;
    if (plays && events.begins != nullptr) {
        events.begins();
    }
    return plays;
}

inline void PS4_SYSV_ABI OnDelay(u8* delay) {
    if (!playing.load(std::memory_order_relaxed)) {
        return;
    }
    const u32 link = Read<u32>(delay, DelayLink);
    const u64 its_function = Read<u64>(delay, DelayFunction);
    const u64 its_target = Read<u64>(delay, DelayTarget);
    if (target == 0 && link == AfterLegal) {
        function = its_function;
        target = its_target;
    }
    if (target == 0 || its_function != function || its_target != target) {
        return;
    }
    if (link == AfterAll) {
        End(false);
    } else if (wanted) {
        std::memset(delay + DelaySeconds, 0, sizeof(float));
        std::memcpy(delay + DelayLink, &StraightToTitle, sizeof(StraightToTitle));
        End(true);
    }
}

/// One controller, at each of the title's reads: whether its skip buttons are to be kept from the
/// game. The press that skips is, until it is let go, for LOGIN is under the same buttons. One that
/// was there before the intro does not skip it.
class Press {
public:
    bool Takes(bool pressed) {
        const bool plays = playing.load(std::memory_order_relaxed);
        if (!pressed) {
            ready = plays;
            taken = false;
            return false;
        }
        if (plays && ready) {
            wanted = true;
            taken = true;
        }
        ready = false;
        return taken;
    }

private:
    bool ready{};
    bool taken{};
};

/// All or nothing: false, with nothing written, where the image is not as expected.
inline bool Apply(std::span<u8> image, Events told) {
    const auto holds = [&](u32 at, const auto& code) {
        return std::memcmp(image.data() + at, code.data(), code.size()) == 0;
    };
    if (image.size() < Spare + SpareSize || !holds(AskAt, AskCode) ||
        !holds(UpdateAt, UpdateCode) ||
        !std::ranges::all_of(image.subspan(Spare, SpareSize), [](u8 b) { return b == 0; })) {
        return false;
    }
    events = told;
    const auto address = [&](u32 at, auto* to) {
        const auto value = reinterpret_cast<u64>(to);
        std::memcpy(image.data() + at, &value, sizeof(value));
    };
    const auto jump = [&](u32 from, u32 to) {
        const s32 distance = static_cast<s32>(to - (from + 5));
        image[from] = 0xe9;
        std::memcpy(image.data() + from + 1, &distance, sizeof(distance));
    };
    // mov rax, OnAsk; jmp rax
    std::ranges::copy(std::array<u8, 2>{0x48, 0xb8}, image.data() + AskAt);
    address(AskAt + 2, &OnAsk);
    std::ranges::copy(std::array<u8, 2>{0xff, 0xe0}, image.data() + AskAt + 10);
    // push rdi; push rsi; sub rsp, 8; mov rax, OnDelay; call rax; add rsp, 8; pop rsi; pop rdi;
    // what was there; jmp back
    std::ranges::copy(std::array<u8, 8>{0x57, 0x56, 0x48, 0x83, 0xec, 0x08, 0x48, 0xb8},
                      image.data() + Spare);
    address(Spare + 8, &OnDelay);
    std::ranges::copy(std::array<u8, 8>{0xff, 0xd0, 0x48, 0x83, 0xc4, 0x08, 0x5e, 0x5f},
                      image.data() + Spare + 16);
    std::ranges::copy(UpdateCode, image.data() + Spare + 24);
    jump(Spare + 30, static_cast<u32>(UpdateAt + UpdateCode.size()));
    jump(UpdateAt, Spare);
    image[UpdateAt + 5] = 0x90;
    return true;
}

} // namespace Core::KnownTitle::FirewallIntro
