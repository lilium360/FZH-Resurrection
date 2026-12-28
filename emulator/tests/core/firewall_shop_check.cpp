// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of the "NETWORK ERROR" after a purchase, run through the changed code itself in an image
// that holds nothing else of the title. A plain program, as the other checks built with the
// emulator: it prints each failed check and exits with 1 if there was one.

#include <cstdio>
#include <initializer_list>
#include <vector>

#include <windows.h>

#include "core/firewall_shop_list.h"

using namespace Core::KnownTitle::FirewallShop;

namespace {

int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                    \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

constexpr size_t ImageSize = 0x5300000;
constexpr u32 Guard = 0x52a0fa0; ///< what the refusal loads in r13
constexpr u32 ScreenEntry = 0x38e6000;

u8* image;

void Put(u32 at, std::initializer_list<u8> code) {
    std::ranges::copy(code, image + at);
}

void MakeImage() {
    image = static_cast<u8*>(
        VirtualAlloc(nullptr, ImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    for (const Screen& s : Screens) {
        std::ranges::copy(Lea(s), image + s.at);
        // What follows the message's first instruction, and the way out: mov eax, 1 or 0; then back
        Put(s.at + LeaSize, {0xb8, 1, 0, 0, 0, 0x41, 0x5f, 0x41, 0x5d, 0x5f, 0xc3});
        Put(s.quiet, {0xb8, 0, 0, 0, 0, 0x41, 0x5f, 0x41, 0x5d, 0x5f, 0xc3});
    }
    // push r13; push r14; then the refusal, which tells: mov eax, 1; or goes out with r13 in rax.
    Put(RefusalAt - 4, {0x41, 0x55, 0x41, 0x56});
    std::ranges::copy(RefusalCode, image + RefusalAt);
    Put(RefusalAt + 14, {0xb8, 1, 0, 0, 0, 0x41, 0x5e, 0x41, 0x5d, 0xc3});
    Put(RefusalOut, {0x4c, 0x89, 0xe8, 0x41, 0x5e, 0x41, 0x5d, 0xc3});
    const u64 guard = 0x1234567890;
    std::memcpy(image + Guard, &guard, sizeof(guard));
}

u64 Refuse() {
    return reinterpret_cast<u64 (*)()>(image + RefusalAt - 4)();
}

/// Whether a page with these flags shows the message.
bool Shows(const Screen& s, bool wanted, bool asked) {
    std::vector<u8> page(0x700);
    page[0x63a] = wanted;
    page[0x63b] = asked;
    // push rdi (which the message uses); push r13; push r15; mov r13 or r15, rcx (the page); jmp
    const u8 to = s.screen == 0xbd ? 0xcd : 0xcf;
    Put(ScreenEntry, {0x57, 0x41, 0x55, 0x41, 0x57, 0x49, 0x89, to, 0xe9});
    const s32 distance = static_cast<s32>(s.at - (ScreenEntry + 13));
    std::memcpy(image + ScreenEntry + 9, &distance, sizeof(distance));
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    return reinterpret_cast<int (*)(void*)>(image + ScreenEntry)(page.data()) != 0;
}

} // namespace

int main() {
    MakeImage();
    CHECK(Refuse() == 1);
    for (const Screen& s : Screens) {
        CHECK(Shows(s, true, false));
    }
    // Another build is left alone, whole.
    for (const u32 at : {RefusalAt + 9, Screens[0].at, Screens[1].spare}) {
        image[at] ^= 0x55;
        const std::vector<u8> before(image + 0x38df000, image + 0x392e000);
        CHECK(!Apply({image, ImageSize}));
        CHECK(std::equal(before.begin(), before.end(), image + 0x38df000));
        image[at] ^= 0x55;
    }
    CHECK(Apply({image, ImageSize}));
    // A reward for a higher rank: nobody is told, and the way out has what it looks at.
    CHECK(Refuse() == 0x1234567890);
    for (const Screen& s : Screens) {
        CHECK(!Shows(s, true, false) && !Shows(s, false, true) && !Shows(s, true, true));
        CHECK(Shows(s, false, false));
    }
    if (failures == 0) {
        std::printf("shop checks passed\n");
    }
    return failures != 0;
}
