// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of Core::Vr::HintCards, run by vr_checks.

#include <cmath>
#include <cstdio>
#include <string>

#include "core/vr/hint_cards.h"

using namespace Core::Vr::HintCards;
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

std::string Picture(const Reload& r) {
    const auto card = NextStep(r);
    return card ? std::string{card->picture} : "";
}

void OneGestureAtATime() {
    Reload r{.kind = Kind::Rifle, .rounds = 30, .reserve = 90};
    CHECK(Picture(r).empty());
    r.rounds = 0;
    CHECK(Picture(r) == "release");
    r.out = true;
    CHECK(Picture(r) == "magazine");
    r.kind = Kind::Above;
    CHECK(Picture(r) == "above");
    r.kind = Kind::Aside;
    CHECK(Picture(r) == "aside");
    r.out = false;
    r.rack = true;
    CHECK(Picture(r) == "lever");
    r.kind = Kind::Pistol;
    CHECK(Picture(r) == "slide");
    // A magazine taken out with rounds in it: the reload has begun.
    CHECK(Picture({.kind = Kind::Rifle, .rounds = 12, .reserve = 90, .out = true}) == "magazine");
    CHECK(Picture({.kind = Kind::Pump, .rounds = 0, .reserve = 8}) == "shell");
    CHECK(Picture({.kind = Kind::Pump, .rounds = 3, .reserve = 8}).empty());
    CHECK(Picture({.kind = Kind::Pump, .rounds = 1, .reserve = 8, .rack = true}) == "pump");
    CHECK(Picture({.kind = Kind::Revolver, .rounds = 0, .reserve = 6}) == "cylinder");
    CHECK(Picture({.kind = Kind::Revolver, .rounds = 0, .reserve = 6, .out = true}) == "round");
}

void NotWhenItIsNoUse() {
    CHECK(Picture({.kind = Kind::Rifle, .rounds = 0, .reserve = 0}).empty());
    CHECK(Picture({.kind = Kind::Rifle, .rounds = 0, .reserve = 30, .away = true}).empty());
    CHECK(Picture({.kind = Kind::Pump, .rack = true, .away = true}).empty());
}

void FiveOfEachKind() {
    Learnt learnt;
    const auto reload = [&](Kind kind) {
        learnt.Update({.kind = kind, .rounds = 0, .reserve = 90});
        learnt.Update({.kind = kind, .rounds = 0, .reserve = 90, .out = true});
        learnt.Update({.kind = kind, .rounds = 0, .reserve = 60, .rack = true});
        return learnt.Update({.kind = kind, .rounds = 30, .reserve = 60});
    };
    for (int i = 0; i < 5; ++i) {
        CHECK(!learnt.Knows(Kind::Rifle));
        CHECK(reload(Kind::Rifle));
        // Firing on counts nothing.
        CHECK(!learnt.Update({.kind = Kind::Rifle, .rounds = 29, .reserve = 60}));
    }
    CHECK(learnt.Knows(Kind::Rifle) && !learnt.Knows(Kind::Pistol) && !learnt.Knows(Kind::Above));
    CHECK(!reload(Kind::Rifle));
    // Another gun taken in the middle of a reload finishes none.
    learnt.Update({.kind = Kind::Pistol, .rounds = 0, .reserve = 10});
    CHECK(!learnt.Update({.kind = Kind::Pump, .rounds = 8, .reserve = 10}));
    CHECK(learnt.done[static_cast<size_t>(Kind::Pistol)] == 0);
    // Out and in again with the same rounds is no reload; with more it is.
    learnt.Update({.kind = Kind::Revolver, .rounds = 4, .reserve = 40});
    learnt.Update({.kind = Kind::Revolver, .rounds = 4, .reserve = 40, .out = true});
    CHECK(!learnt.Update({.kind = Kind::Revolver, .rounds = 4, .reserve = 40}));
    learnt.Update({.kind = Kind::Revolver, .rounds = 4, .reserve = 40, .out = true});
    CHECK(learnt.Update({.kind = Kind::Revolver, .rounds = 6, .reserve = 40}));
}

void WhereItIs() {
    const Vec3 eyes{0.0f, 1.6f, 0.0f};
    const Vec3 near = Beside({0.05f, 1.5f, -0.15f}, {-1.0f, 0.0f, 0.0f}, eyes);
    const float d = std::sqrt(near.x * near.x + (near.y - 1.6f) * (near.y - 1.6f) + near.z * near.z);
    CHECK(d > 0.339f && d < 0.341f);
    const Vec3 clear = Beside({0.1f, 1.3f, -0.5f}, {-1.0f, 0.0f, 0.0f}, eyes);
    CHECK(std::abs(clear.x + 0.04f) < 1e-5f && std::abs(clear.y - 1.25f) < 1e-5f);
    const Vec3 ahead{0.0f, 0.0f, -1.0f};
    CHECK(Aims(eyes, ahead, {0.02f, 1.54f, -0.4f}, ahead));
    CHECK(!Aims(eyes, ahead, {0.1f, 1.3f, -0.4f}, ahead));
    CHECK(!Aims(eyes, {0.7f, 0.0f, -0.7f}, {0.02f, 1.54f, -0.4f}, ahead));
}

void WhatTheVoicesSaid() {
    const auto words = [](int phrase) {
        const auto card = AfterPhrase(phrase);
        return card ? std::string{card->words} : "";
    };
    CHECK(words(1) == "TutorialCircle" && words(2) == "TutorialCircle");
    CHECK(words(5) == "TutorialMarker" && words(12) == "TutorialMarker");
    CHECK(words(14) == "TutorialWindow" && words(15) == "TutorialWindow");
    CHECK(words(18) == "TutorialMark" && words(21) == "TutorialFinish");
    CHECK(words(0).empty() && words(9).empty() && words(20).empty());
    CHECK(words(19) == "TutorialMark" && !AfterPhrase(18, true) && !AfterPhrase(19, true));
    CHECK(OnTutorialDoor({2112.0f, -2152.0f, 215.0f}));   // the mark
    CHECK(!OnTutorialDoor({2100.0f, -2060.0f, 215.0f}));  // the wall beside it
    CHECK(!OnTutorialDoor({2180.0f, -2152.0f, 101.0f}));  // the floor before it
}

} // namespace

int HintCardsChecks() {
    WhatTheVoicesSaid();
    OneGestureAtATime();
    NotWhenItIsNoUse();
    FiveOfEachKind();
    WhereItIs();
    std::printf(failures == 0 ? "hint cards: all checks passed\n" : "hint cards: %d checks failed\n",
                failures);
    return failures == 0 ? 0 : 1;
}
