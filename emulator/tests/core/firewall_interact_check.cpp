// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of what is told of the action button, run through the changed code itself in an image that
// holds nothing else of the title. A plain program, as the other checks built with the emulator: it
// prints each failed check and exits with 1 if there was one.

#include <cstdio>
#include <initializer_list>

#include <windows.h>

#include "core/firewall_interact.h"
#include "core/firewall_match_start.h"

using namespace Core::KnownTitle::FirewallInteract;
namespace MatchStart = Core::KnownTitle::FirewallMatchStart;

namespace {

int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                    \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

constexpr size_t ImageSize = 0x5904000;
constexpr u32 TickEntry = TickAt - 4;
constexpr u32 TakeEntry = TakeAt - 11;
// The spare bytes that move.cpp and the shop write in.
constexpr u32 OthersFrom = 0x4b7c000;
constexpr u32 OthersTo = 0x4b7c5c0;

u8* image;

/// Something of the title's with a virtual table.
struct Object {
    void* const* table = functions;
    alignas(8) u8 rest[0xc00]{};
    void* functions[0xa00 / 8]{};

    void Put(size_t offset, const void* function) {
        functions[offset / 8] = const_cast<void*>(function);
    }
    void Point(size_t offset, void* to) {
        std::memcpy(reinterpret_cast<u8*>(this) + offset, &to, sizeof(to));
    }
};

bool PS4_SYSV_ABI Yes(void*) {
    return true;
}
bool PS4_SYSV_ABI No(void*) {
    return false;
}
const void* Answer(bool yes) {
    return reinterpret_cast<const void*>(yes ? Yes : No);
}

int ticks = 0;
float ticked = 0.0f;
void PS4_SYSV_ABI TitleTick(void*, float seconds) {
    ++ticks;
    ticked = seconds;
}

int used = 0;
bool PS4_SYSV_ABI ThingInteract(void*, void* instigator, void*, u32 input, u32 event) {
    ++used;
    return instigator == image && input == 3 && event <= 1;
}

void Put(u32 at, std::initializer_list<u8> code) {
    std::ranges::copy(code, image + at);
}

void MakeImage() {
    image = static_cast<u8*>(
        VirtualAlloc(nullptr, ImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    std::ranges::copy(TakeCode, image + TakeAt);
    std::ranges::copy(TickCode, image + TickAt);
    std::ranges::copy(MatchStart::LeaveCode, image + MatchStart::LeaveAt);
    std::ranges::copy(MatchStart::BeginCode, image + MatchStart::BeginAt);
    // push rbp, r15, r14, r13, r12, rbx, rax: what the way out puts back.
    Put(TakeEntry, {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50});
    Put(TickEntry, {0x48, 0x83, 0xec, 0x08});        // sub rsp, 8
    Put(TickAt + 5, {0x48, 0x83, 0xc4, 0x08, 0xc3}); // add rsp, 8; ret
    Put(CharacterTick, {0x48, 0xb8});                // mov rax, TitleTick; jmp rax
    const auto function = reinterpret_cast<u64>(TitleTick);
    std::memcpy(image + CharacterTick + 2, &function, sizeof(function));
    Put(CharacterTick + 10, {0xff, 0xe0});
    std::fill(image + OthersFrom, image + OthersTo, u8{0xaa});
}

void Tick(Object& character) {
    reinterpret_cast<void PS4_SYSV_ABI (*)(void*, float)>(image + TickEntry)(&character, 0.25f);
}

void ActsForTheCharacterPlayedHere() {
    Object character;
    std::array<Object, 3> components;
    std::array<Object, 3> pointers;
    for (size_t i = 0; i < 3; ++i) {
        components[i].Point(ComponentPointer, &pointers[i]);
        components[i].Put(VirtualPointer, Answer(false));
        components[i].Put(VirtualTouch, Answer(false));
        character.Point(CharacterComponents + 8 * i, &components[i]);
    }
    // Another player's, which ticks on a host too.
    character.Put(VirtualPlayedHere, Answer(false));
    Tick(character);
    CHECK(ticks == 1 && ticked == 0.25f && !Now().acts);
    // Played here, whatever it was as it began; not with any hand's pointer on a button.
    character.Put(VirtualPlayedHere, Answer(true));
    Tick(character);
    CHECK(ticks == 2 && Now().known && Now().acts);
    for (size_t i = 0; i < 3; ++i) {
        u8& on_button = reinterpret_cast<u8*>(&pointers[i])[PointerOnButton];
        for (const size_t pointer : {VirtualPointer, VirtualTouch}) {
            components[i].Put(pointer, Answer(true));
            Tick(character);
            CHECK(Now().acts); // on, over nothing
            on_button = 1;
            Tick(character);
            CHECK(!Now().acts);
            components[i].Put(pointer, Answer(false));
            Tick(character);
            CHECK(Now().acts); // what an unlit one was last on
            on_button = 0;
        }
    }
    // A hand without a pointer.
    components[0].Point(ComponentPointer, nullptr);
    Tick(character);
    CHECK(Now().acts);
    // Before it has its components.
    character.Point(CharacterComponents, nullptr);
    Tick(character);
    CHECK(Now().acts);
}

void WhatAPressTookIsCounted() {
    Object thing, component;
    thing.Put(VirtualThingInteract, reinterpret_cast<const void*>(ThingInteract));
    component.Put(VirtualOwnerIsLocal, Answer(true));
    component.Put(VirtualHolds, Answer(false));
    const auto press = [&](u32 event) {
        using Entry = bool PS4_SYSV_ABI (*)(void*, void*, void*, u32, u32);
        const u64 before = Now().takes;
        CHECK(reinterpret_cast<Entry>(image + TakeEntry)(&thing, image, &component, 3, event));
        return Now().takes - before;
    };
    CHECK(press(0) == 1);
    CHECK(press(1) == 0); // let go
    component.Put(VirtualHolds, Answer(true));
    CHECK(press(0) == 0);
    component.Put(VirtualHolds, Answer(false));
    component.Put(VirtualOwnerIsLocal, Answer(false));
    CHECK(press(0) == 0);
    CHECK(used == 4);
}

} // namespace

int main() {
    MakeImage();
    image[TickAt + 1] ^= 0x55;
    CHECK(!Apply({image, ImageSize}) && !Now().known);
    image[TickAt + 1] ^= 0x55;
    // Both fit beside each other and beside what the full VR mode writes.
    CHECK(Apply({image, ImageSize}));
    CHECK(MatchStart::Apply({image, ImageSize}));
    CHECK(std::all_of(image + OthersFrom, image + OthersTo, [](u8 b) { return b == 0xaa; }));
    ActsForTheCharacterPlayedHere();
    WhatAPressTookIsCounted();
    if (failures == 0) {
        std::printf("action button checks passed\n");
    }
    return failures != 0;
}
