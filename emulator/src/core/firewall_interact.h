// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <span>

#include "common/types.h"

/// Firewall Zero Hour 1.83: whether a press of the action button found something to use.
///
/// The game looks for the thing in front of the player as the button goes down and at no other
/// time: held from before a door is near enough, the button does nothing. So the free hand's grip
/// presses again until something is taken (FullVr::Mapper), and without the full VR controls the
/// button held opens an invitation only when it took nothing (ImGui::InviteXrInput::Gesture).
namespace Core::KnownTitle::FirewallInteract {

// UFCInteractComponent::Interact, its way out to the thing found: mov rax, r13; add rsp, 8; the
// registers back; jmp rax.
constexpr u32 TakeAt = 0x35fb7f1;
constexpr std::array<u8, 19> TakeCode{0x4c, 0x89, 0xe8, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x41, 0x5c,
                                      0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xff, 0xe0};
// AFWVoIPPlayerCharacter::Tick: the call of AFCPlayerCharacter::Tick. (Not the component's own
// tick: it is on only for a character already played as it begins, which a host's is not.)
constexpr u32 TickAt = 0x393def2;
constexpr std::array<u8, 5> TickCode{0xe8, 0x09, 0x4b, 0xc8, 0xff};
constexpr u32 CharacterTick = 0x35c2a00;
constexpr u32 TakeSpare = 0x4b7c840; ///< unused bytes at the end of the code, past move.cpp's
constexpr u32 TickSpare = 0x4b7c880;
constexpr size_t SpareSize = 32;

// Offsets in the component's virtual table, and the thing's.
constexpr size_t VirtualHolds = 0x910;
constexpr size_t VirtualPointer = 0x948;
constexpr size_t VirtualTouch = 0x958;
constexpr size_t VirtualOwnerIsLocal = 0x988;
constexpr size_t VirtualThingInteract = 0x838;
// The component's pointer, and whether that has a button of a page under it.
constexpr size_t ComponentPointer = 0xaa0;
constexpr size_t PointerOnButton = 0x478;
// The character's: whether it is played here, and its left, right and default components.
constexpr size_t VirtualPlayedHere = 0x688;
constexpr size_t CharacterComponents = 0xae0;

struct State {
    /// The image is the one known: the rest can be told.
    bool known{};
    /// The player's character is there and none of its pointers is on a button (of the menus' pages,
    /// of the tablet on the wrist), which the press would push.
    bool acts{};
    /// Counts the presses that found something.
    u64 takes{};
};

inline u8* image_base{};
inline std::atomic<bool> applied{};
inline std::atomic<u64> takes{};
inline std::atomic<s64> acted_ms{};

inline s64 NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

inline State Now() {
    const s64 acted = acted_ms.load();
    return {.known = applied.load(),
            .acts = acted != 0 && NowMs() - acted < 250,
            .takes = takes.load()};
}

template <typename Function>
Function Virtual(const void* object, size_t offset) {
    const u8* table;
    std::memcpy(&table, object, sizeof(table));
    Function function;
    std::memcpy(&function, table + offset, sizeof(function));
    return function;
}
inline bool Ask(void* object, size_t offset) {
    return Virtual<bool PS4_SYSV_ABI (*)(void*)>(object, offset)(object);
}

inline bool PS4_SYSV_ABI OnTake(void* thing, void* instigator, void* component, u32 input,
                                u32 event) {
    // (What a hand holds is what it has in front of it: the gun, in the one that holds it.)
    if (event == 0 && Ask(component, VirtualOwnerIsLocal) && !Ask(component, VirtualHolds)) {
        takes.fetch_add(1);
    }
    return Virtual<bool PS4_SYSV_ABI (*)(void*, void*, void*, u32, u32)>(
        thing, VirtualThingInteract)(thing, instigator, component, input, event);
}

inline void PS4_SYSV_ABI OnTick(void* character, float seconds) {
    if (Ask(character, VirtualPlayedHere)) {
        std::array<void*, 3> components;
        std::memcpy(components.data(), static_cast<const u8*>(character) + CharacterComponents,
                    sizeof(components));
        // (The pointer is one hand's; the others know nothing of it. One that is only on says
        // nothing: the warning for standing still leaves the right hand's on for the rest of the
        // match, and the doors open all the same.)
        const bool points = std::ranges::any_of(components, [](void* component) {
            if (component == nullptr ||
                (!Ask(component, VirtualPointer) && !Ask(component, VirtualTouch))) {
                return false;
            }
            const u8* pointer; // there: both ask it
            std::memcpy(&pointer, static_cast<const u8*>(component) + ComponentPointer,
                        sizeof(pointer));
            return pointer[PointerOnButton] != 0;
        });
        acted_ms.store(points ? 0 : NowMs());
    }
    reinterpret_cast<void PS4_SYSV_ABI (*)(void*, float)>(image_base + CharacterTick)(character,
                                                                                      seconds);
}

/// All or nothing: false, with nothing written, where the image is not as expected.
inline bool Apply(std::span<u8> image) {
    const auto holds = [&](u32 at, const auto& code) {
        return std::memcmp(image.data() + at, code.data(), code.size()) == 0;
    };
    if (image.size() < TickSpare + SpareSize || !holds(TakeAt, TakeCode) ||
        !holds(TickAt, TickCode) || !holds(TakeSpare, std::array<u8, SpareSize>{}) ||
        !holds(TickSpare, std::array<u8, SpareSize>{})) {
        return false;
    }
    image_base = image.data();
    const auto relative = [&](u32 from, u8 opcode, u32 to) {
        const s32 distance = static_cast<s32>(to - (from + 5));
        image[from] = opcode;
        std::memcpy(image.data() + from + 1, &distance, sizeof(distance));
    };
    // mov rax, function; jmp rax
    const auto leave_for = [&](u32 from, u64 function) {
        std::ranges::copy(std::array<u8, 2>{0x48, 0xb8}, image.data() + from);
        std::memcpy(image.data() + from + 2, &function, sizeof(function));
        std::ranges::copy(std::array<u8, 2>{0xff, 0xe0}, image.data() + from + 10);
    };
    // The way out as it is, but for where it goes.
    std::copy(TakeCode.begin() + 3, TakeCode.end() - 2, image.data() + TakeSpare);
    leave_for(TakeSpare + TakeCode.size() - 5, reinterpret_cast<u64>(OnTake));
    relative(TakeAt, 0xe9, TakeSpare);
    relative(TickAt, 0xe8, TickSpare);
    leave_for(TickSpare, reinterpret_cast<u64>(OnTick));
    applied.store(true);
    return true;
}

} // namespace Core::KnownTitle::FirewallInteract
