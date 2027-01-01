// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of Core::Vr::FrontPull, run by vr_checks.

#include <cmath>
#include <cstdio>

#include "core/vr/front_pull.h"

using Core::Vr::FrontPull;
using Core::Vr::Pose;
using Core::Vr::Vec3;

namespace {

int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                    \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

/// A gun that looks along -Z, held by its handguard, at 90 updates a second.
struct Hands {
    FrontPull front;
    Pose gun{{0.1f, 1.2f, -0.3f}, {0.0f, 0.0f, 0.0f, 1.0f}};
    Vec3 hand{0.1f, 1.2f, -0.55f};
    double now{};
    int pulled{};
    int closed{};

    void Move(const Vec3& by, const Vec3& gun_by, double seconds, float turn = 0.0f) {
        const int frames = std::max(1, static_cast<int>(seconds * 90.0));
        const float k = 1.0f / static_cast<float>(frames);
        for (int i = 0; i < frames; ++i) {
            now += 1.0 / 90.0;
            hand = {hand.x + by.x * k, hand.y + by.y * k, hand.z + by.z * k};
            gun.position = {gun.position.x + gun_by.x * k, gun.position.y + gun_by.y * k,
                            gun.position.z + gun_by.z * k};
            angle += turn * k;
            gun.orientation = {0.0f, std::sin(angle / 2), 0.0f, std::cos(angle / 2)};
            const auto event = front.Update(now, gun, hand, {0.0f, 0.0f, 1.0f}).event;
            pulled += event == FrontPull::Event::Pulled;
            closed += event == FrontPull::Event::Closed;
        }
    }
    float angle{};
};

void ACleanPullRacksOnce() {
    Hands h;
    h.Move({}, {}, 0.3);
    h.Move({0.0f, 0.01f, 0.09f}, {}, 0.2);
    CHECK(h.pulled == 1 && h.closed == 0 && h.front.Open());
    h.Move({0.0f, -0.01f, -0.09f}, {}, 0.2);
    CHECK(h.pulled == 1 && h.closed == 1);
    // The same squeeze racks no more: the hand holds the gun again.
    h.Move({0.0f, 0.0f, 0.09f}, {}, 0.2);
    CHECK(h.pulled == 1);
}

void WhatIsNoPull() {
    Hands shorter;
    shorter.Move({0.0f, 0.0f, 0.06f}, {}, 0.2);
    CHECK(shorter.pulled == 0);
    Hands down;
    down.Move({0.0f, -0.08f, 0.09f}, {}, 0.2);
    CHECK(down.pulled == 0);
    // The whole gun is brought in to the chest, or turned.
    Hands in;
    in.Move({0.0f, 0.0f, 0.12f}, {0.0f, 0.0f, 0.12f}, 0.3);
    CHECK(in.pulled == 0);
    Hands turned;
    turned.Move({0.0f, 0.0f, 0.09f}, {}, 0.3, 0.6f);
    CHECK(turned.pulled == 0);
    // Long after the squeeze.
    Hands late;
    late.Move({}, {}, 3.0);
    late.Move({0.0f, 0.0f, 0.09f}, {}, 0.2);
    CHECK(late.pulled == 0);
    // One frame of tracking gone wrong.
    Hands jump;
    jump.Move({}, {}, 0.2);
    jump.Move({0.0f, 0.0f, 0.2f}, {}, 0.0);
    jump.Move({0.0f, 0.0f, -0.2f}, {}, 0.0);
    jump.Move({}, {}, 0.2);
    CHECK(jump.pulled == 0);
}

void LettingGoClosesItAndStartsAgain() {
    Hands h;
    h.Move({0.0f, 0.0f, 0.09f}, {}, 0.2);
    CHECK(h.front.Open());
    CHECK(h.front.Update(h.now, h.gun, std::nullopt, {0.0f, 0.0f, 1.0f}).event ==
          FrontPull::Event::Closed);
    h.Move({0.0f, 0.0f, 0.09f}, {}, 0.2);
    CHECK(h.pulled == 2);
}

} // namespace

int FrontPullChecks() {
    ACleanPullRacksOnce();
    WhatIsNoPull();
    LettingGoClosesItAndStartsAgain();
    std::printf(failures == 0 ? "front pull: all checks passed\n"
                              : "front pull: %d checks failed\n",
                failures);
    return failures == 0 ? 0 : 1;
}
