// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of Core::Vr::FullVr, run by vr_checks.

#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

#include "core/vr/full_vr_controls.h"

using namespace Core::Vr::FullVr;
using Core::Vr::Pose;
using Core::Vr::Quat;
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

bool Has(const Output& out, std::uint32_t button) {
    return (out.buttons & button) != 0;
}

Game Alive() {
    Game game;
    game.in_match = true;
    return game;
}

void ButtonsAreFixed() {
    Mapper m;
    Controls in;
    in.gun_lower = true;
    in.gun_upper = true;
    in.other_lower = true;
    in.other_upper = true;
    in.left_stick_click = true;
    in.right_stick_click = true;
    in.menu = true;
    in.gun_trigger = 0.8f;
    in.gun_grip = 1.0f;
    in.other_grip = 1.0f;
    const Output out = m.Update(0.0, in, Alive(), {});
    // A gives nothing: the Cross here is the free hand's grip.
    CHECK(out.buttons == (Cross | Square | R1 | Triangle | L3 | R3 | Options));
    in.other_grip = 0.0f;
    CHECK(m.Update(0.1, in, Alive(), {}).buttons == (Square | R1 | Triangle | L3 | R3 | Options));
    CHECK(out.r2 == 0.8f);
    // Grips alone never press L1 or R1.
    CHECK(!Has(out, L1) && !Has(out, L2));
}

void StickDownCrouchesOnce() {
    Mapper m;
    Controls in;
    in.stick_y = -0.9f;
    const Output first = m.Update(0.0, in, Alive(), {});
    CHECK(Has(first, Circle));
    CHECK(first.stick_y == 0.0f && first.stick_x == 0.0f);
    CHECK(!Has(m.Update(0.2, in, Alive(), {}), Circle));
    CHECK(!Has(m.Update(5.0, in, Alive(), {}), Circle));
    // Back only part of the way: still the same push.
    in.stick_y = -0.4f;
    CHECK(!Has(m.Update(5.1, in, Alive(), {}), Circle));
    in.stick_y = -0.9f;
    CHECK(!Has(m.Update(5.2, in, Alive(), {}), Circle));
    // Back to the middle, then down again: a second press.
    in.stick_y = 0.0f;
    m.Update(5.3, in, Alive(), {});
    in.stick_y = -0.9f;
    CHECK(Has(m.Update(5.4, in, Alive(), {}), Circle));
}

void StickUpTogglesTheAttachment() {
    Mapper m;
    Controls in;
    Game game = Alive();
    game.utility = Dir::Left;
    in.stick_y = 0.9f;
    const Output out = m.Update(0.0, in, game, {});
    CHECK(Has(out, Left) && !Has(out, Up));
    CHECK(out.stick_y == 0.0f);
}

void StickSidewaysTurns() {
    Mapper m;
    Controls in;
    in.stick_x = 0.9f;
    in.stick_y = 0.2f;
    const Output out = m.Update(0.0, in, Alive(), {});
    CHECK(out.buttons == 0);
    CHECK(out.stick_x == 0.9f && out.stick_y == 0.0f);
}

void MenusKeepTheStick() {
    Mapper m;
    Controls in;
    in.stick_y = -0.9f;
    in.stick_x = 0.3f;
    const Output out = m.Update(0.0, in, Game{}, {});
    CHECK(!Has(out, Circle));
    CHECK(out.stick_y == -0.9f && out.stick_x == 0.3f);
}

void CamerasUseTheStick() {
    for (const bool eagle : {false, true}) {
        Mapper m;
        Controls in;
        Game game;
        game.in_match = eagle;
        game.eagle_eye = eagle;
        game.death_cam = !eagle;
        in.stick_x = -0.9f;
        Output out = m.Update(0.0, in, game, {});
        CHECK(Has(out, Left) && out.stick_x == 0.0f);
        in.stick_x = 0.0f;
        m.Update(0.5, in, game, {});
        in.stick_x = 0.9f;
        CHECK(Has(m.Update(1.0, in, game, {}), Right));
        in.stick_x = 0.0f;
        m.Update(1.5, in, game, {});
        in.stick_y = 0.9f;
        CHECK(Has(m.Update(2.0, in, game, {}), Up));
        in.stick_y = 0.0f;
        m.Update(2.5, in, game, {});
        in.stick_y = -0.9f;
        CHECK(Has(m.Update(3.0, in, game, {}), Circle));
        in.stick_y = 0.0f;
        in.gun_lower = true;
        out = m.Update(3.5, in, game, {});
        CHECK(Has(out, Down) && !Has(out, Cross));
    }
}

void AHeldIntoTheCamerasWaits() {
    Mapper m;
    Controls in;
    in.gun_lower = true;
    CHECK(!Has(m.Update(0.0, in, Alive(), {}), Cross));
    Game eagle = Alive();
    eagle.eagle_eye = true;
    CHECK(!Has(m.Update(0.1, in, eagle, {}), Down));
    in.gun_lower = false;
    m.Update(0.2, in, eagle, {});
    in.gun_lower = true;
    CHECK(Has(m.Update(0.3, in, eagle, {}), Down));
}

void KnockedDownStillTurns() {
    Mapper m;
    Controls in;
    in.stick_x = -0.8f;
    const Output out = m.Update(0.0, in, Alive(), {});
    CHECK(out.stick_x == -0.8f);
}

void EquipmentHeldThrownOrCancelled() {
    Mapper m;
    Controls in;
    Game game = Alive();
    Hands hands;
    hands.other_slot = 1;
    in.other_grip = 1.0f;
    Output out = m.Update(0.0, in, game, hands);
    CHECK(Has(out, L2) && !Has(out, L1) && out.other_grip_owned);
    // Out of the place it stays held; let go there it is thrown.
    hands.other_slot = -1;
    game.previewing = true;
    CHECK(Has(m.Update(1.0, in, game, hands), L2));
    in.other_grip = 0.0f;
    out = m.Update(1.1, in, game, hands);
    CHECK(!Has(out, L2) && !Has(out, Triangle));

    // Let go back in its place while the arc shows: triangle with the button still down, then
    // the button let go.
    in.other_grip = 1.0f;
    hands.other_slot = 0;
    hands.other_cancel_slot = 0;
    game.previewing = false;
    CHECK(Has(m.Update(2.0, in, game, hands), L1));
    game.previewing = true;
    in.other_grip = 0.0f;
    out = m.Update(3.0, in, game, hands);
    CHECK(Has(out, L1) && Has(out, Triangle));
    out = m.Update(3.2, in, game, hands);
    CHECK(Has(out, L1) && !Has(out, Triangle));
    out = m.Update(3.5, in, game, hands);
    CHECK(!Has(out, L1) && !Has(out, Triangle));

    // Let go in its place without an arc (a tap): just let go.
    in.other_grip = 1.0f;
    game.previewing = false;
    m.Update(4.0, in, game, hands);
    in.other_grip = 0.0f;
    out = m.Update(4.05, in, game, hands);
    CHECK(!Has(out, L1) && !Has(out, Triangle));
}

void UnderbarrelTakesSlotZero() {
    Mapper m;
    Controls in;
    Game game = Alive();
    game.underbarrel = true;
    Hands hands;
    hands.other_slot = 0;
    in.other_grip = 1.0f;
    Output out = m.Update(0.0, in, game, hands);
    CHECK(!Has(out, L1) && out.other_grip_owned);
    in.other_grip = 0.0f;
    m.Update(0.5, in, game, hands);
    // Slot 1 still works.
    hands.other_slot = 1;
    in.other_grip = 1.0f;
    CHECK(Has(m.Update(1.0, in, game, hands), L2));
    in.other_grip = 0.0f;
    m.Update(1.5, in, game, hands);
    // On the front grip, the free trigger fires it.
    hands.other_slot = -1;
    hands.other_on_gun = true;
    in.other_grip = 1.0f;
    out = m.Update(2.0, in, game, hands);
    CHECK(!Has(out, L1) && !out.other_grip_owned);
    in.other_trigger = 1.0f;
    CHECK(Has(m.Update(2.1, in, game, hands), L1));
    in.other_trigger = 0.0f;
    CHECK(!Has(m.Update(2.2, in, game, hands), L1));
    // Without an underbarrel the trigger does nothing.
    game.underbarrel = false;
    in.other_trigger = 1.0f;
    CHECK(!Has(m.Update(2.3, in, game, hands), L1));
}

void DetonatorByTrigger() {
    Mapper m;
    Controls in;
    Game game = Alive();
    game.detonator_slot = 1;
    Hands hands;
    hands.other_slot = 1;
    in.other_grip = 1.0f;
    Output out = m.Update(0.0, in, game, hands);
    CHECK(!Has(out, L2) && m.OtherHold() == Mapper::Hold::Detonator);
    in.other_trigger = 1.0f;
    CHECK(Has(m.Update(1.0, in, game, hands), L2));
    CHECK(Has(m.Update(1.25, in, game, hands), L2));
    CHECK(!Has(m.Update(1.35, in, game, hands), L2));
    // Held on, it does not press again.
    CHECK(!Has(m.Update(2.0, in, game, hands), L2));
}

void AfterlifeHoldsL1() {
    Mapper m;
    Controls in;
    Game game;
    game.death_cam = true;
    in.other_grip = 1.0f;
    CHECK(Has(m.Update(0.0, in, game, {}), L1));
    in.other_grip = 0.0f;
    CHECK(!Has(m.Update(0.5, in, game, {}), L1));
}

/// The game as it uses a thing: it looks for one as Cross goes down, and Cross is held for `needs`
/// seconds with it still there. It sees the buttons `lag` frames late.
struct Door {
    double needs = 0.25;
    std::uint64_t takes = 0;
    int used = 0;
    double since = -1.0;
    bool cross_was = false;

    void Update(double now, bool cross, bool there) {
        if (cross && !cross_was && there) {
            ++takes;
            since = now;
        } else if (!cross || !there) {
            since = -1.0;
        }
        if (since >= 0.0 && now - since >= needs) {
            ++used;
            since = -1.0;
        }
        cross_was = cross;
    }
};

/// One squeeze of `held` seconds; `there` says when the thing can be used.
template <typename There>
int UsedBy(double held, There&& there, double needs = 0.25, int rate = 90, int lag = 2) {
    Mapper m;
    Door door{.needs = needs};
    Controls in;
    Game game = Alive();
    game.interact_told = true;
    m.Update(0.0, in, game, {});
    in.other_grip = 1.0f;
    std::vector<bool> sent(static_cast<size_t>(lag), false);
    for (int frame = 1; frame <= static_cast<int>(held * rate); ++frame) {
        const double now = static_cast<double>(frame) / rate;
        sent.push_back(Has(m.Update(now, in, game, {}), Cross));
        door.Update(now, sent[sent.size() - 1 - static_cast<size_t>(lag)], there(now));
        game.interact_takes = door.takes;
    }
    return door.used;
}

void ASqueezeTakesWhatComes() {
    for (const int rate : {45, 60, 90, 120}) {
        for (const int lag : {0, 1, 2}) {
            CHECK(UsedBy(1.0, [](double) { return true; }, 0.25, rate, lag) == 1);
            // Squeezed up to 0.8 s before the thing is there.
            for (int late = 1; late <= 80; ++late) {
                CHECK(UsedBy(
                          2.0, [&](double now) { return now >= late / 100.0; }, 0.25, rate, lag) ==
                      1);
            }
            // A fist kept closed for longer opens nothing it comes to.
            for (int late = 110; late < 200; ++late) {
                CHECK(UsedBy(
                          3.0, [&](double now) { return now >= late / 100.0; }, 0.25, rate, lag) ==
                      0);
            }
            // A door opened and seen again is not shut by the same squeeze.
            CHECK(UsedBy(
                      3.0, [](double now) { return now < 0.6 || now >= 0.9; }, 0.25, rate, lag) ==
                  1);
            // What takes long is not disturbed.
            CHECK(UsedBy(11.5, [](double now) { return now >= 0.4; }, 10.0, rate, lag) == 1);
            CHECK(UsedBy(3.0, [](double) { return false; }, 0.25, rate, lag) == 0);
        }
    }
    // The game a hitch late: what it takes meanwhile was let go before it was done, and is taken
    // again, once.
    for (const int lag : {8, 10, 12, 14, 17, 20}) {
        CHECK(UsedBy(3.0, [](double) { return true; }, 0.25, 90, lag) == 1);
    }
    // Where it cannot be told what a press took, Cross stays down as before.
    Mapper m;
    Controls in;
    in.other_grip = 1.0f;
    for (int frame = 0; frame < 200; ++frame) {
        CHECK(Has(m.Update(frame / 90.0, in, Alive(), {}), Cross));
    }
}

void InteractByGrip() {
    Mapper m;
    Controls in;
    Game game = Alive();
    game.interact_focus = true;
    Hands hands;
    in.other_grip = 1.0f;
    CHECK(Has(m.Update(0.0, in, game, hands), Cross));
    // Held on after the focus goes: still held until let go.
    game.interact_focus = false;
    CHECK(Has(m.Update(0.5, in, game, hands), Cross));
    in.other_grip = 0.0f;
    CHECK(!Has(m.Update(0.6, in, game, hands), Cross));
    // Not on the gun, not mid-reload.
    game.interact_focus = true;
    hands.other_on_gun = true;
    in.other_grip = 1.0f;
    CHECK(!Has(m.Update(1.0, in, game, hands), Cross));
    in.other_grip = 0.0f;
    m.Update(1.1, in, game, hands);
    hands.other_on_gun = false;
    hands.other_busy = true;
    in.other_grip = 1.0f;
    const Output out = m.Update(1.2, in, game, hands);
    CHECK(!Has(out, Cross) && !out.other_grip_owned);
    // Mid-reload with nothing in the hand, a place on the body still gives its equipment; with a
    // magazine in the hand it does not.
    in.other_grip = 0.0f;
    m.Update(1.3, in, game, hands);
    hands.other_slot = 1;
    in.other_grip = 1.0f;
    CHECK(Has(m.Update(1.4, in, game, hands), L2));
    in.other_grip = 0.0f;
    m.Update(1.5, in, game, hands);
    m.Update(3.0, in, game, hands);
    hands.other_committed = true;
    in.other_grip = 1.0f;
    CHECK(!Has(m.Update(3.1, in, game, hands), L2));
    hands.other_committed = false;
    hands.other_slot = -1;
    in.other_grip = 0.0f;
    m.Update(3.2, in, game, hands);
    // The gun hand's grip too, with the gun hanging.
    Mapper g;
    Controls gun;
    gun.gun_grip = 1.0f;
    Hands slung;
    slung.gun_held = false;
    CHECK(Has(g.Update(0.0, gun, game, slung), Cross));
    CHECK(g.GunHandWhy() == Why::Interact);
}

/// With the magazine out, or shells missing, ammunition is taken nearly anywhere before the body:
/// a hand held out uses what the game has there, and gets the ammunition when there is nothing.
void AHandHeldOutUsesThingsMidReload() {
    Controls in;
    Game game = Alive();
    game.interact_told = true;
    Hands hands;
    hands.other_busy = true;
    hands.other_asks_first = true;
    const auto squeeze = [&](Mapper& m) {
        in.other_grip = 0.0f;
        m.Update(0.0, in, game, hands);
        in.other_grip = 1.0f;
        return m.Update(0.01, in, game, hands);
    };
    {
        // Something there: used, for as long as it takes, and never the reload's.
        Mapper m;
        CHECK(Has(squeeze(m), Cross));
        ++game.interact_takes;
        for (int frame = 1; frame < 300; ++frame) {
            const Output out = m.Update(0.01 + frame / 90.0, in, game, hands);
            CHECK(Has(out, Cross) && out.other_grip_owned);
        }
    }
    {
        // Nothing there: the reload has the squeeze a moment later, and Cross is not pressed again.
        Mapper m;
        CHECK(squeeze(m).other_grip_owned);
        const Output out = m.Update(0.12, in, game, hands);
        CHECK(!Has(out, Cross) && !out.other_grip_owned);
        ++game.interact_takes;
        for (int frame = 0; frame < 200; ++frame) {
            const Output later = m.Update(0.13 + frame / 90.0, in, game, hands);
            CHECK(!Has(later, Cross) && !later.other_grip_owned);
        }
    }
    // By the gun, close to the body, or where nothing can be told: the reload's at once.
    for (int how = 0; how < 4; ++how) {
        Mapper m;
        const Hands hands_was = hands;
        hands.other_on_gun = how == 0;
        hands.other_front_distance = how == 1 ? 0.1f : 1e9f;
        hands.other_asks_first = how != 2;
        game.interact_told = how != 3;
        const Output out = squeeze(m);
        CHECK(!Has(out, Cross) && !out.other_grip_owned && m.OtherWhy() == Why::Reload);
        hands = hands_was;
        game.interact_told = true;
    }
    // Eyes at 1.70 m, looking ahead and down at the hand: a door's handle, the chest, the pouch at
    // the hip and a hand beside it.
    for (const float down : {0.0f, 0.6f, 1.2f}) {
        // (The head turns about the neck: the neck stays, the eyes go forward and down.)
        const Quat head{-std::sin(down * 0.5f), 0.0f, 0.0f, std::cos(down * 0.5f)};
        const Vec3 rest{0.0f, 1.521f, 0.111f};
        const Vec3 eyes = Minus(rest, Rotate(head, BodyPlaces::EyesToNeck));
        const Body body = BodyPlaces::From(eyes, head, 0.0f, true);
        const Vec3 pouch = body.At(BodyPlaces::Magazines);
        CHECK(ReachesOut({-0.10f, 1.00f, -0.45f}, body.neck, pouch));
        CHECK(!ReachesOut({-0.10f, 1.30f, -0.15f}, body.neck, pouch));
        CHECK(!ReachesOut(pouch, body.neck, pouch));
        CHECK(!ReachesOut(Plus(pouch, {-0.13f, 0.0f, 0.0f}), body.neck, pouch));
    }
}

/// Down, a squeeze gets up wherever the hand is, and is the reload's only if nothing answers.
void KnockedDownASqueezeGetsUp() {
    Controls in;
    in.other_grip = 1.0f;
    Game game = Alive();
    game.interact_told = true;
    game.knocked = true;
    for (int where = 0; where < 4; ++where) {
        Mapper m;
        Hands hands;
        hands.other_slot = where == 0 ? 1 : -1;
        hands.other_front_distance = where == 1 ? 0.05f : 1e9f;
        hands.other_on_gun = where == 1 || where == 2;
        hands.other_busy = where == 3;
        const Output out = m.Update(0.0, in, game, hands);
        CHECK(Has(out, Cross) && !Has(out, L2) && !out.front_grip && out.other_grip_owned);
        CHECK(m.Update(0.12, in, game, hands).other_grip_owned == (where != 3));
    }
    // A magazine in the hand stays the reload's.
    Mapper m;
    Hands hands;
    hands.other_busy = hands.other_committed = true;
    CHECK(!Has(m.Update(0.0, in, game, hands), Cross));
}

void OneHandActsAtATime() {
    Controls in;
    Game game = Alive();
    game.interact_told = true;
    Hands hands;
    hands.gun_held = false;
    Mapper m;
    in.gun_grip = 1.0f;
    CHECK(Has(m.Update(0.0, in, game, hands), Cross));
    ++game.interact_takes;
    m.Update(0.05, in, game, hands);
    // The gun hand uses something: the free one does nothing, wherever it is.
    in.other_grip = 1.0f;
    m.Update(0.1, in, game, hands);
    CHECK(m.OtherHold() == Mapper::Hold::None && m.OtherWhy() == Why::OtherHandActs);
    in.other_grip = 0.0f;
    m.Update(0.2, in, game, hands);
    hands.other_slot = 1;
    in.other_grip = 1.0f;
    CHECK(!Has(m.Update(0.3, in, game, hands), L2));
    // A fist closed on nothing keeps nobody: Cross is up again for the other hand's press.
    Mapper fist;
    hands.other_slot = -1;
    in.other_grip = 0.0f;
    for (int frame = 0; frame < 180; ++frame) {
        fist.Update(frame / 90.0, in, game, hands);
    }
    CHECK(!Has(fist.Update(2.0, in, game, hands), Cross));
    in.other_grip = 1.0f;
    CHECK(Has(fist.Update(2.1, in, game, hands), Cross));
    CHECK(fist.OtherHold() == Mapper::Hold::Interact);
}

void NothingOutsideAMatch() {
    Mapper m;
    Controls in;
    Hands hands;
    hands.other_slot = 0;
    in.other_grip = 1.0f;
    in.other_trigger = 1.0f;
    const Output out = m.Update(0.0, in, Game{}, hands);
    CHECK(!Has(out, L1) && !Has(out, L2) && !out.other_grip_owned);
}

bool Near(float a, float b, float within = 1e-3f) {
    return std::abs(a - b) <= within;
}

bool Near(const Vec3& a, const Vec3& b, float within = 1e-3f) {
    return Distance(a, b) <= within;
}

// Standing, eyes at 1.70 m, looking ahead (-Z).
const Vec3 Eyes{0.0f, 1.70f, 0.0f};

Body Upright(bool gun_right, float facing = 0.0f) {
    return BodyPlaces::From(Eyes, {}, facing, gun_right);
}

void PlacesAreMirrored() {
    const Body right = Upright(true);
    const Body left = Upright(false);
    // The neck's base, from the operator's eyes.
    CHECK(Near(right.neck, {0.0f, 1.521f, 0.111f}));
    const Vec3 left_chest{-0.15f, 1.40f, -0.02f};
    const Vec3 right_chest{0.15f, 1.40f, -0.02f};
    CHECK(BodyPlaces::SlotAt(left_chest, right) == 0);
    CHECK(BodyPlaces::SlotAt(right_chest, right) == 1);
    CHECK(BodyPlaces::SlotAt(left_chest, left) == 1);
    CHECK(BodyPlaces::SlotAt(right_chest, left) == 0);
    // The middle of the chest is neither.
    CHECK(BodyPlaces::SlotAt({0.0f, 1.40f, -0.02f}, right) == -1);
    // They turn with the body: facing +X (a quarter turn to the right), slot 0 is to the north.
    const Body east = Upright(true, -1.5707963f);
    CHECK(Near(east.forward, {1.0f, 0.0f, 0.0f}));
    CHECK(BodyPlaces::SlotAt(east.At(BodyPlaces::Slots[0]), east) == 0);
    CHECK(east.At(BodyPlaces::Slots[0]).z - east.neck.z < -0.1f);
    // The pistol at the gun hand's hip, the magazines at the other.
    CHECK(right.At(BodyPlaces::Holster).x > 0.2f && left.At(BodyPlaces::Holster).x < -0.2f);
    CHECK(right.At(BodyPlaces::Magazines).x < -0.2f && left.At(BodyPlaces::Magazines).x > 0.2f);
}

// The owner's rule: equipment slots never overlap the slung rifle, with either gun hand. Measured
// in the room on each mirrored body, from each slot's ball to the rifle's rod and its magazine.
void SlotsClearTheSlungRifle() {
    for (const bool gun_right : {true, false}) {
        const Body body = Upright(gun_right, 0.3f);
        const Vec3 stock = body.At(BodyPlaces::RifleAt(BodyPlaces::RifleStock));
        const Vec3 muzzle = body.At(BodyPlaces::RifleAt(BodyPlaces::RifleMuzzle));
        const Vec3 well = body.At(BodyPlaces::RifleAt(BodyPlaces::RifleWell));
        const Vec3 magazine = body.At(BodyPlaces::RifleMagazineEnd());
        for (int slot = 0; slot < 2; ++slot) {
            const Vec3 at = body.At(BodyPlaces::Slots[slot]);
            const float rod = SegmentDistance(at, stock, muzzle) - BodyPlaces::RifleRadius;
            const float mag = SegmentDistance(at, well, magazine) - BodyPlaces::RifleMagazineRadius;
            const float gap = std::min(rod, mag) - BodyPlaces::SlotRadius;
            CHECK(gap > 0.02f);
            CHECK(Near(gap, BodyPlaces::RifleClearance(BodyPlaces::Slots[slot],
                                                       BodyPlaces::SlotRadius)));
        }
        // 19.2 and 4.9 cm (phase 2's smaller places: 17.1 and 4.7 cm).
        CHECK(Near(BodyPlaces::RifleClearance(BodyPlaces::Slots[0], BodyPlaces::SlotRadius), 0.192f,
                   0.002f));
        CHECK(Near(BodyPlaces::RifleClearance(BodyPlaces::Slots[1], BodyPlaces::SlotRadius), 0.049f,
                   0.002f));
        // Nor the gun hand's grabs of the slung rifle and the pistol, nor the magazines: a hand is
        // never in an equipment place and at a weapon at once, whichever hand holds the gun.
        for (int slot = 0; slot < 2; ++slot) {
            const Vec3 at = body.At(BodyPlaces::Slots[slot]);
            CHECK(Distance(at, body.At(BodyPlaces::RifleAt(0.0f))) >
                  BodyPlaces::SlotRadius + BodyPlaces::RifleGrab);
            CHECK(Distance(at, body.At(BodyPlaces::Holster)) >
                  BodyPlaces::SlotRadius + BodyPlaces::HolsterGrab);
            CHECK(Distance(at, body.At(BodyPlaces::Magazines)) >
                  BodyPlaces::SlotRadius + BodyPlaces::MagazinesRadius);
            // (The free hand's wider reach into a slot never meets its reach for shells.)
            CHECK(Distance(at, body.At(BodyPlaces::Magazines)) >
                  BodyPlaces::FreeHandSlotRadius + BodyPlaces::SlotKeep + BodyPlaces::ShellsReach);
            CHECK(!BodyPlaces::GrabAt(at, body));
        }
        // The two grabs of the gun hand, the slots and the magazines are apart.
        CHECK(Distance(BodyPlaces::RifleAt(0.0f), BodyPlaces::Holster) > 0.25f);
        CHECK(Distance(BodyPlaces::Slots[0], BodyPlaces::Slots[1]) >
              2.0f * BodyPlaces::SlotRadius);
        CHECK(Distance(BodyPlaces::Magazines, BodyPlaces::Holster) > 0.4f);
    }
}

void SlungPoses() {
    // A turn made from three axes gives them back.
    const Vec3 x{0.0f, 0.0f, -1.0f}, y{0.0f, 1.0f, 0.0f}, z{1.0f, 0.0f, 0.0f};
    const Quat q = FromAxes(x, y, z);
    CHECK(Near(Rotate(q, {1.0f, 0.0f, 0.0f}), x) && Near(Rotate(q, {0.0f, 1.0f, 0.0f}), y) &&
          Near(Rotate(q, {0.0f, 0.0f, 1.0f}), z));
    for (const bool gun_right : {true, false}) {
        const Body body = Upright(gun_right);
        const float free_side = gun_right ? -1.0f : 1.0f;
        const Pose rifle = BodyPlaces::Slung(BodyPlaces::Weapon::Rifle, body);
        const Vec3 muzzle = Rotate(rifle.orientation, {0.0f, 0.0f, -1.0f});
        CHECK(Near(rifle.position, body.At(BodyPlaces::RifleAt(0.0f))));
        CHECK(muzzle.y < -0.4f && muzzle.x * free_side > 0.8f);
        CHECK(Rotate(rifle.orientation, {0.0f, 1.0f, 0.0f}).y > 0.8f);
        const Pose pistol = BodyPlaces::Slung(BodyPlaces::Weapon::Pistol, body);
        CHECK(Near(pistol.position, body.At(BodyPlaces::Holster)));
        CHECK(Rotate(pistol.orientation, {0.0f, 0.0f, -1.0f}).y < -0.95f);
        CHECK(Rotate(pistol.orientation, {0.0f, 1.0f, 0.0f}).z < -0.95f);
        // The rifle hangs in front of the belly, its grip on the gun hand's side.
        CHECK(rifle.position.x * free_side < -0.05f && rifle.position.z < 0.0f);
    }
    // Looking down at the hip moves the eyes, not the neck the places hang from.
    const Quat down{-0.5f, 0.0f, 0.0f, 0.8660254f};
    const Vec3 eyes_down = Plus(Upright(true).neck, Rotate(down, Times(BodyPlaces::EyesToNeck, -1.0f)));
    CHECK(Near(BodyPlaces::From(eyes_down, down, 0.0f, true).neck, Upright(true).neck));
}

void FacingFollowsTheHead() {
    const auto yawed = [](float yaw) {
        return Quat{0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
    };
    Facing facing;
    CHECK(Near(facing.Update(0.0, {}), 0.0f));
    CHECK(Near(HeadYaw(yawed(1.0f)), 1.0f));
    // A glance aside does not turn the body at once...
    CHECK(Near(facing.Update(0.01, yawed(0.4f)), 0.0f, 0.01f));
    // ...a turn further than the lag drags it along...
    CHECK(Near(facing.Update(0.02, yawed(1.5f)), 1.5f - Facing::Lag, 0.02f));
    // ...and it settles on the head's way while the head stays level.
    double t = 0.02;
    for (int i = 0; i < 1200; ++i) {
        t += 1.0 / 60.0;
        facing.Update(t, yawed(1.5f));
    }
    CHECK(Near(facing.Update(t + 0.01, yawed(1.5f)), 1.5f, 0.01f));
    // Looking far down at the body, a little aside, does not turn it.
    const Quat look_down = Product(yawed(1.2f), Quat{-0.6427876f, 0.0f, 0.0f, 0.7660444f});
    CHECK(Near(HeadYaw(look_down), 1.2f));
    for (int i = 0; i < 300; ++i) {
        t += 1.0 / 60.0;
        facing.Update(t, look_down);
    }
    CHECK(Near(facing.Update(t + 0.01, look_down), 1.5f, 0.02f));
}

Game Armed(int weapon) {
    Game game = Alive();
    game.weapons = 2;
    game.weapon = weapon;
    game.pistol = 1;
    return game;
}

void GunStartsSlungAndIsTakenAtItsPlace() {
    for (const bool gun_right : {true, false}) {
        GunHold hold;
        const Body body = Upright(gun_right);
        const Vec3 rifle_grip = body.At(BodyPlaces::RifleAt(0.0f));
        const Vec3 away = body.At({0.5f, 0.0f, 0.4f});
        Game game = Armed(0);
        auto r = hold.Update(0.0, 0.0f, away, body, game);
        CHECK(!r.held && r.blend == 0.0f && r.gun_free && r.hangs == GunHold::Weapon::Rifle);
        // A squeeze away from it holds nothing (and leaves the hand free to interact).
        r = hold.Update(0.1, 1.0f, away, body, game);
        CHECK(!r.held && r.gun_free);
        hold.Update(0.2, 0.0f, away, body, game);
        // At the rifle's grip, before the squeeze: a tick, and no interacting there.
        r = hold.Update(0.3, 0.0f, rifle_grip, body, game);
        CHECK(r.place_entered && !r.gun_free && !r.held);
        // 12 cm off the grip still takes it.
        r = hold.Update(0.4, 1.0f, Plus(rifle_grip, {0.0f, 0.12f, 0.0f}), body, game);
        CHECK(r.held && r.grabbed && !r.gun_free && !r.triangle);
        r = hold.Update(0.6, 1.0f, away, body, game);
        CHECK(r.held && r.blend == 1.0f);
        // The grip eases off to half, or slips for a moment with the hand out of sight: held.
        r = hold.Update(0.65, 0.45f, away, body, game);
        CHECK(r.held);
        r = hold.Update(0.7, 0.0f, std::nullopt, body, game);
        CHECK(r.held);
        r = hold.Update(0.8, 1.0f, away, body, game);
        CHECK(r.held && r.blend == 1.0f);
        // Let go for good: back where it hangs, over a quarter of a second.
        hold.Update(1.0, 0.1f, away, body, game);
        r = hold.Update(1.3, 0.1f, away, body, game);
        CHECK(!r.held && r.let_go && r.blend > 0.0f);
        r = hold.Update(1.4, 0.1f, away, body, game);
        r = hold.Update(1.5, 0.1f, away, body, game);
        r = hold.Update(1.6, 0.1f, away, body, game);
        CHECK(r.blend == 0.0f);
        // A squeeze already held when the hand comes to the gun is not a grab.
        hold.Update(2.0, 1.0f, away, body, game);
        CHECK(!hold.Update(2.1, 1.0f, rifle_grip, body, game).held);
        hold.Update(2.2, 0.0f, rifle_grip, body, game);
        CHECK(hold.Update(2.3, 1.0f, rifle_grip, body, game).held);
        // A new character: slung again.
        game.life = 1;
        r = hold.Update(2.4, 1.0f, rifle_grip, body, game);
        CHECK(!r.held && r.blend == 0.0f);
        // Outside a match nothing is taken.
        hold.Update(2.5, 0.0f, rifle_grip, body, Game{});
        CHECK(!hold.Update(2.6, 1.0f, rifle_grip, body, Game{}).held);
    }
}

void WeaponsAreSwappedAtTheirPlaces() {
    for (const bool gun_right : {true, false}) {
        GunHold hold;
        const Body body = Upright(gun_right);
        const Vec3 holster = body.At(BodyPlaces::Holster);
        const Vec3 rifle_grip = body.At(BodyPlaces::RifleAt(0.0f));
        Game game = Armed(0);
        hold.Update(0.0, 0.0f, holster, body, game);
        // The rifle is equipped: a squeeze at the holster asks the game for the next weapon once.
        auto r = hold.Update(0.1, 1.0f, holster, body, game);
        CHECK(r.triangle && !r.held && hold.Swapping());
        r = hold.Update(0.2, 1.0f, holster, body, game);
        CHECK(!r.held);
        int presses = 0;
        double t = 0.2;
        bool was = r.triangle;
        // A guest waits for the server: no second press meanwhile.
        for (int i = 0; i < 60; ++i) {
            t += 1.0 / 60.0;
            r = hold.Update(t, 1.0f, holster, body, game);
            presses += r.triangle && !was ? 1 : 0;
            was = r.triangle;
        }
        CHECK(presses == 0 && !r.held);
        game.weapon = 1;
        r = hold.Update(t + 0.02, 1.0f, holster, body, game);
        CHECK(r.held && r.grabbed && r.hangs == GunHold::Weapon::Pistol && !hold.Swapping());
        // Let go, the pistol hangs at the holster; the rifle is taken at the chest the same way.
        for (int i = 1; i <= 30; ++i) {
            r = hold.Update(t + 0.02 + i * 0.02, 0.0f, holster, body, game);
        }
        CHECK(!r.held);
        t += 1.0;
        hold.Update(t, 0.0f, rifle_grip, body, game);
        r = hold.Update(t + 0.02, 1.0f, rifle_grip, body, game);
        CHECK(r.triangle && !r.held);
        // Let go before the game swaps: the swap still goes through, the gun stays slung.
        r = hold.Update(t + 0.1, 0.0f, rifle_grip, body, game);
        game.weapon = 0;
        r = hold.Update(t + 0.2, 0.0f, rifle_grip, body, game);
        CHECK(!r.held && !hold.Swapping() && r.hangs == GunHold::Weapon::Rifle);
        // A swap the game never makes is given up, and only one press was made.
        t += 1.0;
        hold.Update(t, 0.0f, holster, body, game);
        r = hold.Update(t + 0.02, 1.0f, holster, body, game);
        CHECK(r.triangle);
        r = hold.Update(t + 0.02 + GunHold::SwapWait + 0.1, 1.0f, holster, body, game);
        CHECK(!r.held && !r.triangle && !hold.Swapping());
        // Never while equipment shows its arc or ghost (Triangle would cancel it).
        hold.Update(t + 3.0, 0.0f, holster, body, game);
        game.previewing = true;
        r = hold.Update(t + 3.1, 1.0f, holster, body, game);
        CHECK(!r.triangle && !hold.Swapping());
        // Nor without a known pistol.
        game.previewing = false;
        game.pistol = -1;
        hold.Update(t + 3.2, 0.0f, holster, body, game);
        CHECK(!hold.Update(t + 3.3, 1.0f, holster, body, game).triangle);
    }
}

void TriggerOnlyWithTheGunHeld() {
    Mapper m;
    Controls in;
    in.gun_trigger = 1.0f;
    Hands hands;
    hands.gun_held = false;
    CHECK(m.Update(0.0, in, Alive(), hands).r2 == 0.0f);
    hands.gun_held = true;
    CHECK(m.Update(0.1, in, Alive(), hands).r2 == 1.0f);
    // The gun hand at its gun does not interact with its squeeze.
    Game game = Alive();
    game.interact_focus = true;
    hands.gun_free = false;
    in.gun_grip = 1.0f;
    CHECK(!Has(m.Update(0.2, in, game, hands), Cross));
}

void SlotsHoldTheHandALittleFurther() {
    const Body body = Upright(true);
    const Vec3 centre = body.At(BodyPlaces::Slots[0]);
    const Vec3 out{0.0f, 0.0f, -1.0f};
    const Vec3 edge = Plus(centre, Times(out, BodyPlaces::SlotRadius + 0.02f));
    CHECK(BodyPlaces::SlotAt(edge, body) == -1);
    CHECK(BodyPlaces::SlotAt(edge, body, 0) == 0);
    CHECK(BodyPlaces::SlotAt(Plus(centre, Times(out, BodyPlaces::SlotRadius + 0.05f)), body, 0) ==
          -1);
    const auto [slot, distance] = BodyPlaces::NearestSlot(edge, body);
    CHECK(slot == 0 && Near(distance, BodyPlaces::SlotRadius + 0.02f));
}

// The owner's case (21 Dec): the rifle stays in the gun hand, the free hand takes and throws
// equipment from both places, with something to interact with in focus all the while.
void FreeHandTakesEquipmentWithTheRifleHeld() {
    Mapper m;
    Controls in;
    Game game = Alive();
    game.interact_focus = true;
    Hands hands;
    hands.gun_held = true;
    in.gun_grip = 1.0f;
    in.gun_trigger = 1.0f;
    for (int slot = 0; slot < 2; ++slot) {
        const double t = slot * 10.0;
        hands.other_slot = slot;
        in.other_grip = 1.0f;
        Output out = m.Update(t, in, game, hands);
        CHECK(Has(out, slot == 0 ? L1 : L2) && !Has(out, Cross) && out.other_grip_owned);
        CHECK(m.OtherWhy() == Why::Place && out.r2 == 1.0f && !out.equipment_in_gun_hand);
        hands.other_slot = -1;
        game.previewing = true;
        CHECK(Has(m.Update(t + 1.0, in, game, hands), slot == 0 ? L1 : L2));
        in.other_grip = 0.0f;
        out = m.Update(t + 1.1, in, game, hands);
        CHECK(!Has(out, L1) && !Has(out, L2) && !Has(out, Triangle) && out.r2 == 1.0f);
        game.previewing = false;
    }
    // A detonator in slot 1 with the rifle held: grabbed, set off by the free hand's trigger.
    game.detonator_slot = 1;
    hands.other_slot = 1;
    in.other_grip = 1.0f;
    m.Update(30.0, in, game, hands);
    CHECK(m.OtherHold() == Mapper::Hold::Detonator && m.OtherWhy() == Why::Detonator);
    in.other_trigger = 1.0f;
    const Output out = m.Update(30.1, in, game, hands);
    CHECK(Has(out, L2) && out.r2 == 1.0f);
}

void FrontGripBeforeInteract() {
    Mapper m;
    Controls in;
    Game game = Alive();
    game.interact_focus = true;
    Hands hands;
    hands.other_front_distance = 0.08f;
    in.other_grip = 1.0f;
    Output out = m.Update(0.0, in, game, hands);
    CHECK(out.front_grip && out.front_taken && !Has(out, Cross) && out.other_grip_owned);
    CHECK(m.OtherWhy() == Why::FrontGrip);
    // Kept while squeezed as the hand slides along, let go past FrontKeep or when let go.
    hands.other_front_distance = 0.25f;
    out = m.Update(0.1, in, game, hands);
    CHECK(out.front_grip && !out.front_taken);
    hands.other_front_distance = 0.35f;
    out = m.Update(0.2, in, game, hands);
    CHECK(!out.front_grip && out.front_let_go);
    in.other_grip = 0.0f;
    m.Update(0.3, in, game, hands);
    hands.other_front_distance = 0.05f;
    in.other_grip = 1.0f;
    CHECK(m.Update(0.4, in, game, hands).front_grip);
    in.other_grip = 0.0f;
    out = m.Update(0.5, in, game, hands);
    CHECK(!out.front_grip && out.front_let_go);
    // Letting the gun go lets go of its front grip.
    in.other_grip = 1.0f;
    CHECK(m.Update(0.6, in, game, hands).front_grip);
    hands.gun_held = false;
    CHECK(!m.Update(0.7, in, game, hands).front_grip);
    // By the magazine it is the reload's; in a place, the place's.
    in.other_grip = 0.0f;
    hands.gun_held = true;
    m.Update(0.8, in, game, hands);
    hands.other_magazine_distance = 0.03f;
    hands.other_on_gun = true;
    in.other_grip = 1.0f;
    out = m.Update(0.9, in, game, hands);
    CHECK(!out.front_grip && !Has(out, Cross) && m.OtherWhy() == Why::Magazine);
    in.other_grip = 0.0f;
    m.Update(1.0, in, game, hands);
    hands.other_magazine_distance = 1e9f;
    hands.other_slot = 0;
    in.other_grip = 1.0f;
    out = m.Update(1.1, in, game, hands);
    CHECK(!out.front_grip && Has(out, L1));
    // The underbarrel fires from the front grip.
    in.other_grip = 0.0f;
    m.Update(1.2, in, game, hands);
    hands.other_slot = -1;
    game.underbarrel = true;
    in.other_grip = 1.0f;
    m.Update(1.3, in, game, hands);
    in.other_trigger = 1.0f;
    CHECK(Has(m.Update(1.4, in, game, hands), L1));
}

// With the gun's shape known, what the palm touches says what a squeeze takes, not the distances.
void ThePieceUnderThePalm() {
    const auto squeeze = [](const Hands& hands, Game game = Alive()) {
        Mapper m;
        Controls in;
        in.other_grip = 1.0f;
        game.interact_told = true;
        const Output out = m.Update(0.0, in, game, hands);
        return std::pair{out, m.OtherWhy()};
    };
    Hands hands;
    hands.other_front_distance = 0.2f;
    hands.other_magazine_distance = 0.05f;
    hands.other_on_gun = true;
    hands.other_piece = Piece::Front;
    CHECK(squeeze(hands).first.front_grip);
    hands.other_front_distance = 0.02f;
    hands.other_piece = Piece::Magazine;
    CHECK(!squeeze(hands).first.front_grip && squeeze(hands).second == Why::Magazine);
    // On the gun with nothing to do there: nothing at all.
    hands.other_piece = Piece::None;
    CHECK(squeeze(hands).first.buttons == 0 && squeeze(hands).second == Why::OnTheGun);
    hands.other_on_gun = false;
    CHECK(Has(squeeze(hands).first, Cross));
    // Ammunition is wanted: a hand on the handguard still holds the gun, one near it does not.
    hands.other_busy = true;
    hands.other_on_gun = true;
    hands.other_piece = Piece::Front;
    CHECK(squeeze(hands).second == Why::Reload);
    hands.other_front_sure = true;
    CHECK(squeeze(hands).first.front_grip);
    hands.other_committed = true;
    CHECK(squeeze(hands).second == Why::Reload);
}

void ThePlaceUnderEitherHand() {
    Body body;
    body.neck = {0.0f, 1.5f, 0.0f};
    const Vec3 place = body.At(BodyPlaces::Slots[1]);
    const auto off = [&](float away) { return Plus(place, Vec3{0.0f, away, 0.0f}); };
    const auto slot = [&](float drawn, float real, bool ammunition = false, int was = -1) {
        return BodyPlaces::FreeHandSlot(off(drawn), off(real), body, was, std::nullopt, ammunition);
    };
    // Not looking, the hand itself is at the place and the drawn one behind it; looking, the other
    // way round.
    CHECK(slot(0.25f, 0.05f) == 1 && slot(0.05f, 0.25f) == 1);
    CHECK(slot(0.20f, 0.20f) == -1 && slot(0.20f, 0.20f, false, 1) == 1);
    // With the magazine out, a hand on its way to a fresh one takes no grenade.
    CHECK(slot(0.15f, 0.15f, true) == -1 && slot(0.05f, 0.15f, true) == 1);
}

void WhatIsLetGoWhereItWasTakenGoesBack() {
    Body body;
    body.neck = {0.2f, 1.5f, -0.1f};
    body.forward = {0.6f, 0.0f, -0.8f};
    body.side = {0.8f, 0.0f, 0.6f};
    const Vec3 local{0.1f, -0.2f, 0.3f};
    CHECK(Distance(body.Local(body.At(local)), local) < 1e-5f);
    const Vec3 slot = BodyPlaces::Slots[0];
    // Taken 17 cm from the place: let go there it goes back, though the place is further than that.
    const Vec3 taken{slot.x, slot.y - 0.17f, slot.z};
    const auto back = [&](const Vec3& at, bool known) {
        return BodyPlaces::PutsBack(body.At(at), body, 0,
                                    known ? std::optional<Vec3>{taken} : std::nullopt);
    };
    CHECK(back(taken, true) && !back(taken, false) && back(slot, true));
    CHECK(!back({slot.x, slot.y, slot.z + 0.35f}, true));
    // The player has turned meanwhile: it is still by the body.
    const Vec3 before = body.At(taken);
    body.forward = {0.0f, 0.0f, -1.0f};
    body.side = {1.0f, 0.0f, 0.0f};
    CHECK(BodyPlaces::PutsBack(body.At(taken), body, 0, taken));
    CHECK(!BodyPlaces::PutsBack(before, body, 0, taken) || Distance(before, body.At(taken)) <= 0.12f);
}

void GunHandTakesEquipmentWhileSlung() {
    Mapper m;
    Controls in;
    Game game = Alive();
    Hands hands;
    hands.gun_held = false;
    hands.gun_free = false;
    hands.gun_slot = 1;
    Output out = m.Update(0.0, in, game, hands);
    CHECK(out.gun_place_entered && !out.place_entered);
    in.gun_grip = 1.0f;
    out = m.Update(0.1, in, game, hands);
    CHECK(Has(out, L2) && out.equipment_in_gun_hand && m.GunHandWhy() == Why::Place);
    CHECK(m.HeldSlot() == 1 && out.r2 == 0.0f);
    // The free hand cannot take one meanwhile.
    hands.other_slot = 0;
    in.other_grip = 1.0f;
    out = m.Update(0.2, in, game, hands);
    CHECK(!Has(out, L1) && m.OtherWhy() == Why::OtherHandHasEquipment);
    // Let go away from the place: thrown.
    hands.gun_slot = -1;
    in.gun_grip = 0.0f;
    out = m.Update(0.3, in, game, hands);
    CHECK(!Has(out, L2) && !out.equipment_in_gun_hand);
    // With the gun in the hand, its grip takes nothing.
    in.other_grip = 0.0f;
    hands.other_slot = -1;
    m.Update(0.4, in, game, hands);
    hands.gun_held = true;
    hands.gun_slot = 1;
    in.gun_grip = 1.0f;
    out = m.Update(0.5, in, game, hands);
    CHECK(!Has(out, L2) && m.GunHandWhy() == Why::GunInHand && !out.gun_place_entered);
    // Each hand in turn, with the gun hanging.
    in.gun_grip = 0.0f;
    hands.gun_held = false;
    hands.gun_slot = -1;
    m.Update(0.6, in, game, hands);
    hands.other_slot = 1;
    in.other_grip = 1.0f;
    CHECK(Has(m.Update(0.7, in, game, hands), L2));
}

void WhyANothingSqueeze() {
    Mapper m;
    Controls in;
    in.other_grip = 1.0f;
    // Nothing in focus: the grip interacts all the same.
    CHECK(Has(m.Update(0.0, in, Alive(), {}), Cross));
    CHECK(m.OtherWhy() == Why::NothingToInteract);
    Hands busy;
    busy.other_busy = true;
    in.other_grip = 0.0f;
    m.Update(0.1, in, Alive(), busy);
    in.other_grip = 1.0f;
    m.Update(0.2, in, Alive(), busy);
    CHECK(m.OtherWhy() == Why::Reload);
}

void FrontGripStretch() {
    const Vec3 hand{0.0f, 1.2f, 0.0f};
    const Vec3 barrel{0.0f, 0.0f, -1.0f};
    CHECK(Near(FrontGrip::Distance({0.0f, 1.2f, -0.30f}, hand, barrel, false), 0.0f));
    CHECK(Near(FrontGrip::Distance({0.0f, 1.1f, -0.30f}, hand, barrel, false), 0.1f));
    // Not at the gun hand itself on a rifle; there on a pistol.
    CHECK(FrontGrip::Distance(hand, hand, barrel, false) > Mapper::FrontTake);
    CHECK(FrontGrip::Distance({0.0f, 1.13f, -0.02f}, hand, barrel, true) <= Mapper::FrontTake);
}

// A left gun hand is the right one's mirror image: each input of the other controller takes the
// role its twin had, the sticks swap (the free hand's walks), and the mode then presses the same
// buttons for the same roles.
void HandsSwapForALeftGunHand() {
    Headset right_handed;
    right_handed.a = true;
    right_handed.y = true;
    right_handed.right_grip = 0.9f;
    right_handed.left_grip = 0.2f;
    right_handed.right_trigger = 0.7f;
    right_handed.left_trigger = 0.1f;
    right_handed.left_stick_click = true;
    right_handed.menu = true;
    right_handed.left_x = 0.3f;
    right_handed.left_y = 0.6f;
    right_handed.right_x = -0.8f;
    right_handed.right_y = 0.0f;
    // The same hands in a mirror: A and X, B and Y, left and right swapped.
    Headset left_handed;
    left_handed.x = true;
    left_handed.b = true;
    left_handed.left_grip = 0.9f;
    left_handed.right_grip = 0.2f;
    left_handed.left_trigger = 0.7f;
    left_handed.right_trigger = 0.1f;
    left_handed.right_stick_click = true;
    left_handed.menu = true;
    left_handed.right_x = 0.3f;
    left_handed.right_y = 0.6f;
    left_handed.left_x = -0.8f;
    left_handed.left_y = 0.0f;
    const ByHand r = ToHands(right_handed, true, true);
    const ByHand l = ToHands(left_handed, false, false);
    for (const ByHand* h : {&r, &l}) {
        const Controls& c = h->controls;
        CHECK(c.gun_lower && !c.gun_upper && !c.other_lower && c.other_upper);
        CHECK(c.gun_grip == 0.9f && c.other_grip == 0.2f);
        CHECK(c.gun_trigger == 0.7f && c.other_trigger == 0.1f);
        CHECK(c.left_stick_click && !c.right_stick_click && h->walk_click && c.menu);
        CHECK(h->walk_x == 0.3f && h->walk_y == 0.6f);
        CHECK(c.stick_x == -0.8f && c.stick_y == 0.0f);
    }
    // So the mode presses the same: Triangle (Y, or B), L3, fire, and nothing for A, or X.
    for (const ByHand* h : {&r, &l}) {
        Mapper m;
        const Output out = m.Update(0.0, h->controls, Alive(), {});
        CHECK(out.buttons == (Triangle | L3 | Options));
        CHECK(out.r2 == 0.7f && out.stick_x == -0.8f);
    }
    // A left gun hand's X is never R1.
    Headset only_a;
    only_a.a = true;
    CHECK(ToHands(only_a, false, false).controls.other_lower);
    CHECK(!ToHands(only_a, false, false).controls.gun_lower);
    // The turning stick's directions are not mirrored: pushed left it turns left with either hand.
    Headset left_push;
    left_push.left_x = -0.9f;
    CHECK(ToHands(left_push, false, false).controls.stick_x == -0.9f);
    CHECK(ToHands(left_push, false, false).walk_x == 0.0f);
    // Each hand's drawn grip follows its own controller: the gun hand's grip is the left one.
    Squeeze gun_hand, free_hand;
    const ByHand squeezed = ToHands(left_handed, false, false);
    CHECK(gun_hand.Update(squeezed.controls.gun_grip) && !free_hand.Update(squeezed.controls.other_grip));
}

// Which stick walks does not depend on the gun hand (issue 62): with the gun in either hand the
// chosen stick walks and its click runs, the other one turns and its click strikes, and nothing
// but the sticks changes places.
void TheWalkingStickIsItsOwnChoice() {
    Headset h;
    h.x = h.b = true;
    h.left_grip = 0.9f;
    h.right_trigger = 0.7f;
    h.left_x = 0.3f;
    h.left_y = 0.6f;
    h.right_x = -0.8f;
    h.right_y = 0.1f;
    h.left_stick_click = true;
    for (const bool right_gun : {true, false}) {
        const ByHand left = ToHands(h, right_gun, true);
        CHECK(left.walk_x == 0.3f && left.walk_y == 0.6f && left.walk_click);
        CHECK(left.controls.stick_x == -0.8f && left.controls.stick_y == 0.1f);
        CHECK(left.controls.left_stick_click && !left.controls.right_stick_click);
        const ByHand right = ToHands(h, right_gun, false);
        CHECK(right.walk_x == -0.8f && right.walk_y == 0.1f && !right.walk_click);
        CHECK(right.controls.stick_x == 0.3f && right.controls.stick_y == 0.6f);
        CHECK(!right.controls.left_stick_click && right.controls.right_stick_click);
        for (const ByHand* by : {&left, &right}) {
            CHECK(by->controls.gun_lower == !right_gun && by->controls.gun_upper == right_gun);
            CHECK(by->controls.gun_grip == (right_gun ? 0.0f : 0.9f));
            CHECK(by->controls.gun_trigger == (right_gun ? 0.7f : 0.0f));
        }
    }
}

// Every place of a left gun hand is where the right gun hand's is, seen in a mirror (left and right
// swapped), and a weapon hangs there turned as the mirrored hand would hold it: its muzzle and its
// top mirrored, its turn a proper turn (no mirrored gun model is asked of the game).
void LeftPlacesAreTheMirrorImage() {
    const auto mirrored = [](const Vec3& v) { return Vec3{-v.x, v.y, v.z}; };
    const Body right = Upright(true);
    const Body left = Upright(false);
    for (const Vec3& place :
         {BodyPlaces::Slots[0], BodyPlaces::Slots[1], BodyPlaces::Holster, BodyPlaces::Magazines,
          BodyPlaces::RifleAt(0.0f), BodyPlaces::RifleAt(BodyPlaces::RifleMuzzle),
          BodyPlaces::RifleMagazineEnd()}) {
        CHECK(Near(left.At(place), mirrored(right.At(place))));
    }
    for (const auto weapon : {BodyPlaces::Weapon::Rifle, BodyPlaces::Weapon::Pistol}) {
        const Pose r = BodyPlaces::Slung(weapon, right);
        const Pose l = BodyPlaces::Slung(weapon, left);
        CHECK(Near(l.position, mirrored(r.position)));
        CHECK(Near(Rotate(l.orientation, {0.0f, 0.0f, -1.0f}),
                   mirrored(Rotate(r.orientation, {0.0f, 0.0f, -1.0f}))));
        CHECK(Near(Rotate(l.orientation, {0.0f, 1.0f, 0.0f}),
                   mirrored(Rotate(r.orientation, {0.0f, 1.0f, 0.0f}))));
        // A proper turn: its own side follows from its top and muzzle.
        const Vec3 side = Rotate(l.orientation, {1.0f, 0.0f, 0.0f});
        CHECK(Near(side, CrossProduct(Rotate(l.orientation, {0.0f, 1.0f, 0.0f}),
                                      Rotate(l.orientation, {0.0f, 0.0f, 1.0f}))));
    }
    // The slot nearer each hand is the same slot number on the mirrored body.
    const Vec3 hand{0.17f, 1.44f, -0.05f};
    CHECK(BodyPlaces::SlotAt(hand, right) == BodyPlaces::SlotAt(mirrored(hand), left));
    CHECK(BodyPlaces::GrabAt(right.At(BodyPlaces::Holster), right) ==
          BodyPlaces::GrabAt(mirrored(right.At(BodyPlaces::Holster)), left));
}

void SchemeOnlyInAMatch() {
    CHECK(!SchemeApplies(Game{}));
    CHECK(SchemeApplies(Alive()));
    Game dead;
    dead.death_cam = true;
    CHECK(SchemeApplies(dead));
    // Reset forgets a held item: nothing stays pressed when the scheme comes back.
    Mapper m;
    Controls in;
    Hands hands;
    hands.other_slot = 0;
    in.other_grip = 1.0f;
    CHECK(Has(m.Update(0.0, in, Alive(), hands), L1));
    m.Reset();
    in.other_grip = 0.0f;
    hands.other_slot = -1;
    CHECK(!Has(m.Update(1.0, in, Alive(), hands), L1) && m.OtherHold() == Mapper::Hold::None);
}

void EnteringAPlaceTicks() {
    Mapper m;
    Controls in;
    Hands hands;
    CHECK(!m.Update(0.0, in, Alive(), hands).place_entered);
    hands.other_slot = 0;
    CHECK(m.Update(0.1, in, Alive(), hands).place_entered);
    CHECK(!m.Update(0.2, in, Alive(), hands).place_entered);
    Game underbarrel = Alive();
    underbarrel.underbarrel = true;
    hands.other_slot = -1;
    m.Update(0.3, in, underbarrel, hands);
    hands.other_slot = 0;
    CHECK(!m.Update(0.4, in, underbarrel, hands).place_entered);
}

void AlignTurnTakesForwardAndUp() {
    const auto unit = [](Vec3 v) { return Times(v, 1.0f / std::sqrt(Dot(v, v))); };
    const auto near = [](Vec3 a, Vec3 b) { return Distance(a, b) < 1e-4f; };
    const Vec3 own_forward{2.0f, 0.0f, 0.3f}, own_up{0.1f, 0.0f, 1.0f};
    const Vec3 forward{0.0f, -3.0f, 0.0f}, up{1.0f, 0.4f, 0.2f};
    const Quat q = AlignTurn(own_forward, own_up, forward, up);
    CHECK(near(Core::Vr::Rotate(q, unit(own_forward)), unit(forward)));
    const Vec3 own_top = unit(Minus(own_up, Times(unit(own_forward), Dot(own_up, unit(own_forward)))));
    const Vec3 top = unit(Minus(up, Times(unit(forward), Dot(up, unit(forward)))));
    CHECK(near(Core::Vr::Rotate(q, own_top), top));
    const Quat same = AlignTurn(own_forward, own_up, own_forward, own_up);
    CHECK(std::abs(same.w) > 0.99999f);
}

void SqueezeClosesAndOpensWithGive() {
    Squeeze s;
    CHECK(!s.Update(0.0f));
    CHECK(!s.Update(0.5f));
    CHECK(s.Update(0.6f));
    CHECK(s.Update(0.4f));
    CHECK(!s.Update(0.3f));
    CHECK(!s.Update(0.5f));
    CHECK(s.Update(1.0f));
}

// A free arm reaches as far on the female body (DefaultMeshArmLength 56) as on the male one (58,
// left as it is); a longer arm is never shortened, and nothing sensible is not a body's length.
void ArmsReachAsFarOnEveryBody() {
    CHECK(Near(ArmReach(58.0f), 1.0f));
    CHECK(Near(ArmReach(56.0f), 58.0f / 56.0f));
    CHECK(Near(ArmReach(56.0f) * 57.9f, 60.0f, 0.1f));
    CHECK(Near(ArmReach(70.0f), 1.0f));
    CHECK(Near(ArmReach(40.0f), 1.1f));
    CHECK(Near(ArmReach(0.0f), 1.0f));
    CHECK(Near(ArmReach(-56.0f), 1.0f));
    CHECK(Near(ArmReach(std::nanf("")), 1.0f));
}

} // namespace

int FullVrControlsChecks() {
    AlignTurnTakesForwardAndUp();
    SqueezeClosesAndOpensWithGive();
    ArmsReachAsFarOnEveryBody();
    ButtonsAreFixed();
    StickDownCrouchesOnce();
    StickUpTogglesTheAttachment();
    StickSidewaysTurns();
    MenusKeepTheStick();
    CamerasUseTheStick();
    AHeldIntoTheCamerasWaits();
    KnockedDownStillTurns();
    EquipmentHeldThrownOrCancelled();
    UnderbarrelTakesSlotZero();
    DetonatorByTrigger();
    AfterlifeHoldsL1();
    InteractByGrip();
    AHandHeldOutUsesThingsMidReload();
    KnockedDownASqueezeGetsUp();
    OneHandActsAtATime();
    ASqueezeTakesWhatComes();
    NothingOutsideAMatch();
    PlacesAreMirrored();
    EnteringAPlaceTicks();
    SlotsClearTheSlungRifle();
    SlungPoses();
    FacingFollowsTheHead();
    GunStartsSlungAndIsTakenAtItsPlace();
    WeaponsAreSwappedAtTheirPlaces();
    TriggerOnlyWithTheGunHeld();
    SchemeOnlyInAMatch();
    SlotsHoldTheHandALittleFurther();
    FreeHandTakesEquipmentWithTheRifleHeld();
    FrontGripBeforeInteract();
    ThePieceUnderThePalm();
    ThePlaceUnderEitherHand();
    WhatIsLetGoWhereItWasTakenGoesBack();
    GunHandTakesEquipmentWhileSlung();
    WhyANothingSqueeze();
    FrontGripStretch();
    HandsSwapForALeftGunHand();
    TheWalkingStickIsItsOwnChoice();
    LeftPlacesAreTheMirrorImage();
    if (failures != 0) {
        std::printf("full VR controls: %d checks failed\n", failures);
        return 1;
    }
    std::printf("full VR controls: all checks passed\n");
    return 0;
}
