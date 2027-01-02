// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of the intro that can be skipped, run through the changed code itself in an image that
// holds nothing else of the title. A plain program, as the other checks built with the emulator:
// it prints each failed check and exits with 1 if there was one.

#include <cstdio>
#include <initializer_list>

#include <windows.h>

#include "core/firewall_intro.h"

using namespace Core::KnownTitle::FirewallIntro;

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

int begun = 0, over = 0, skips = 0;
u8* image{};
std::array<u8, 0xe00> instance{};

struct Delay {
    alignas(8) std::array<u8, 0x28> bytes{};
    Delay(u32 link, u64 of, u64 to, float seconds = 5.0f) {
        std::memcpy(&bytes[DelaySeconds], &seconds, sizeof(seconds));
        std::memcpy(&bytes[DelayFunction], &of, sizeof(of));
        std::memcpy(&bytes[DelayLink], &link, sizeof(link));
        std::memcpy(&bytes[DelayTarget], &to, sizeof(to));
    }
    /// The title's update of it, which here hands back its second argument.
    void Update() {
        using Function = u64 PS4_SYSV_ABI (*)(u8*, u64);
        CHECK(reinterpret_cast<Function>(image + UpdateAt)(bytes.data(), 1234) == 1234);
    }
    float Seconds() const {
        return Read<float>(bytes.data(), DelaySeconds);
    }
    u32 Link() const {
        return Read<u32>(bytes.data(), DelayLink);
    }
};

bool Ask(bool plays) {
    instance[InstancePlays] = plays;
    return reinterpret_cast<bool PS4_SYSV_ABI (*)(const u8*)>(image + AskAt)(instance.data());
}

} // namespace

int main() {
    image = static_cast<u8*>(
        VirtualAlloc(nullptr, ImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    std::ranges::copy(AskCode, image + AskAt);
    std::ranges::copy(UpdateCode, image + UpdateAt);
    // In the place of the rest: mov rax, rsi; pop r15; pop rbp; ret
    std::ranges::copy(std::initializer_list<u8>{0x48, 0x89, 0xf0, 0x41, 0x5f, 0x5d, 0xc3},
                      image + UpdateAt + 6);
    const Events told{.begins = [] { ++begun; },
                      .ends =
                          [](bool skipped) {
                              ++over;
                              skips += skipped;
                          }};
    image[AskAt] ^= 1;
    CHECK(!Apply({image, ImageSize}, told) && image[Spare] == 0 && image[UpdateAt] == 0x55);
    image[AskAt] ^= 1;
    CHECK(Apply({image, ImageSize}, told));
    CHECK(!Apply({image, ImageSize}, told)); // not twice

    // The game is not to play them: nothing begins.
    CHECK(!Ask(false) && begun == 0 && !playing);

    // Left alone, it goes as it always did.
    Press press;
    CHECK(Ask(true) && begun == 1 && playing);
    for (const u32 link : {144u, 289u, 485u}) {
        Delay delay(link, 7, 9);
        CHECK(!press.Takes(false));
        delay.Update();
        CHECK(delay.Seconds() == 5.0f && delay.Link() == link && over == 0);
    }
    Delay last(AfterAll, 7, 9);
    last.Update();
    CHECK(last.Seconds() == 5.0f && last.Link() == AfterAll && over == 1 && skips == 0 && !playing);
    CHECK(!press.Takes(true)); // the title's own

    // Skipped, at each of its parts; another blueprint's delays are never touched.
    for (const u32 at : {144u, 289u, 485u}) {
        press.Takes(false);
        over = skips = 0;
        Ask(true);
        Delay first(144, 7, 9);
        first.Update();
        press.Takes(false);
        CHECK(press.Takes(true));
        Delay other_function(144, 8, 9), other_target(144, 7, 10), delay(at, 7, 9);
        other_function.Update();
        other_target.Update();
        CHECK(other_function.Link() == 144 && other_target.Seconds() == 5.0f && over == 0);
        delay.Update();
        CHECK(delay.Seconds() == 0.0f && delay.Link() == StraightToTitle);
        CHECK(over == 1 && skips == 1 && !playing);
        // Held on, the press stays away from the title; the next one is the title's.
        CHECK(press.Takes(true) && !press.Takes(false) && !press.Takes(true));
        Delay later(144, 7, 9);
        later.Update();
        CHECK(later.Seconds() == 5.0f);
    }

    // Held since before the intro: that press does not skip it, a new one does.
    press.Takes(false);
    press.Takes(true);
    Ask(true);
    CHECK(!press.Takes(true) && !wanted);
    press.Takes(false);
    CHECK(press.Takes(true) && wanted);

    if (failures == 0) {
        std::printf("intro checks passed\n");
    }
    return failures != 0;
}
