// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of Core::Vr::PumpGesture, run by vr_checks.

#include <cmath>
#include <cstdio>

#include "core/vr/pump_gesture.h"

using Core::Vr::PumpGesture;

namespace {

int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                    \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

/// A hand on the pump at 90 updates a second.
struct Hand {
    PumpGesture pump;
    bool wanted{};
    double now{};
    float at{};
    int pulled{};
    int closed{};

    void Frame() {
        now += 1.0 / 90.0;
        const auto event = pump.Update(now, at, wanted).event;
        pulled += event == PumpGesture::Event::Pulled;
        closed += event == PumpGesture::Event::Closed;
    }
    void Move(float by, double seconds) {
        const int frames = std::max(1, static_cast<int>(seconds * 90.0));
        for (int i = 0; i < frames; ++i) {
            at += by / static_cast<float>(frames);
            Frame();
        }
    }
    void Stay(double seconds) {
        Move(0.0f, seconds);
    }
};

void AStrokeRacksOnce() {
    for (const bool wanted : {true, false}) {
        Hand hand;
        hand.wanted = wanted;
        hand.Stay(1.0);
        for (int stroke = 1; stroke <= 5; ++stroke) {
            hand.Move(0.10f, 0.12);
            CHECK(hand.pulled == stroke && hand.closed == stroke - 1);
            hand.Stay(0.1);
            hand.Move(-0.10f, 0.12);
            hand.Stay(0.2);
            CHECK(hand.pulled == stroke && hand.closed == stroke);
        }
    }
}

void AShortStrokeRacksOnlyWhenWanted() {
    for (const bool wanted : {true, false}) {
        Hand hand;
        hand.wanted = wanted;
        hand.Stay(0.5);
        hand.Move(0.055f, 0.08);
        hand.Stay(0.05);
        CHECK(hand.pulled == (wanted ? 1 : 0));
    }
}

void LoweringTheGunRacksNothing() {
    // Fifty steps, the hands ten centimetres nearer and apart again in most of a second each.
    Hand hand;
    hand.Stay(1.0);
    for (int step = 0; step < 50; ++step) {
        hand.Move(0.10f, 0.85);
        hand.Move(-0.10f, 0.85);
    }
    CHECK(hand.pulled == 0);
}

void OneWrongFrameRacksNothing() {
    for (const float jump : {0.12f, -0.12f}) {
        for (const bool wanted : {true, false}) {
            Hand hand;
            hand.wanted = wanted;
            hand.Stay(1.0);
            hand.at += jump;
            hand.Frame();
            hand.at -= jump;
            hand.Stay(1.0);
            CHECK(hand.pulled == 0);
        }
    }
}

void LettingGoClosesIt() {
    Hand hand;
    hand.Stay(0.5);
    hand.Move(0.10f, 0.12);
    CHECK(hand.pump.Open());
    CHECK(hand.pump.Update(hand.now + 0.01, std::nullopt, false).event ==
          PumpGesture::Event::Closed);
    CHECK(!hand.pump.Open());
    CHECK(hand.pump.Update(hand.now + 0.02, std::nullopt, false).event == PumpGesture::Event::None);
    // Taken again elsewhere along it, that is its rest.
    CHECK(hand.pump.Update(hand.now + 0.03, 0.5f, false).pull == 0.0f);
}

} // namespace

int PumpGestureChecks() {
    AStrokeRacksOnce();
    AShortStrokeRacksOnlyWhenWanted();
    LoweringTheGunRacksNothing();
    OneWrongFrameRacksNothing();
    LettingGoClosesIt();
    std::printf(failures == 0 ? "pump gesture: all checks passed\n"
                              : "pump gesture: %d checks failed\n",
                failures);
    return failures == 0 ? 0 : 1;
}
