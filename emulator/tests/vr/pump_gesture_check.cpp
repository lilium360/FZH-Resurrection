// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of Core::Vr::PumpGesture, run by vr_checks.

#include <cmath>
#include <cstdio>

#include "core/vr/pump_gesture.h"

using Core::Vr::PumpGesture;
using Core::Vr::PumpRail;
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

/// The pump is well below the gun hand, as on the bench: pulled back, the gun's own axes turn with
/// the hands, and the pump has to stay where the hand has it.
void HeldBackItStaysBack(float below, float ahead, float most_turned) {
    PumpRail rail;
    PumpGesture pump;
    double now = 0.0;
    int pulled = 0;
    int closed = 0;
    float pull = 0.0f;
    const auto frame = [&](float back, float turned) {
        now += 1.0 / 90.0;
        const float y = -below, z = -ahead + back;
        const float c = std::cos(turned), s = std::sin(turned);
        const auto r = pump.Update(now, rail.Along({0.0f, y, z}, {0.0f, s, c}), false);
        pulled += r.event == PumpGesture::Event::Pulled;
        closed += r.event == PumpGesture::Event::Closed;
        pull = r.pull;
    };
    for (int i = 0; i < 90; ++i) {
        frame(0.0f, 0.0f);
    }
    for (int i = 1; i <= 10; ++i) {
        frame(0.011f * i, 0.0f);
    }
    for (int i = 0; i < 400; ++i) {
        frame(0.11f, std::min(most_turned, 0.05f * i));
    }
    CHECK(pulled == 1 && closed == 0);
    // (Its rest came a little after the hand before it had racked.)
    CHECK(pull > 0.09f && pull <= 0.11f);
    for (int i = 9; i >= 0; --i) {
        frame(0.011f * i, 0.0f);
    }
    CHECK(pulled == 1 && closed == 1);
}

} // namespace

int PumpGestureChecks() {
    AStrokeRacksOnce();
    AShortStrokeRacksOnlyWhenWanted();
    LoweringTheGunRacksNothing();
    OneWrongFrameRacksNothing();
    LettingGoClosesIt();
    HeldBackItStaysBack(0.19f, 0.15f, 0.45f);
    // A pump so near that the hand comes past the other.
    HeldBackItStaysBack(0.28f, 0.064f, 0.02f);
    HeldBackItStaysBack(0.05f, 0.30f, 0.45f);
    std::printf(failures == 0 ? "pump gesture: all checks passed\n"
                              : "pump gesture: %d checks failed\n",
                failures);
    return failures == 0 ? 0 : 1;
}
