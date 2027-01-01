// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of Core::Vr::FullVr::FindTouch and the table of the guns, run by vr_checks.

#include <cstdio>
#include <initializer_list>
#include <random>
#include <string>
#include <string_view>

#include "core/vr/gun_shapes.h"

using namespace Core::Vr::FullVr;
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

const GunShape& Gun(std::u16string_view name) {
    const std::u16string full = u"BP_Weapon_" + std::u16string{name} + u"_C";
    for (const GunShape& gun : GunShapes) {
        if (full == gun.name) {
            return gun;
        }
    }
    std::printf("no such gun\n");
    ++failures;
    return GunShapes[0];
}

/// A place on a gun held in the right hand, or its mirror image for the left one.
Piece Take(const GunShape& gun, Vec3 palm, Rack rack = Rack::No, bool left = false) {
    if (left && gun.left_model) {
        palm.y = -palm.y;
    }
    return FindTouch(gun, left, palm, std::nullopt, true, rack).piece;
}

/// The places measured on the models, one a line, that go to the wrong piece on some gun today.
void TheMeasuredPlaces() {
    struct Case {
        const char16_t* gun;
        Vec3 palm;
        Piece piece;
    };
    static constexpr Case Cases[]{
        {u"GlockMicroRoni", {18.0f, 0.0f, -0.2f}, Piece::Front},
        {u"BerettaM12", {15.0f, 0.0f, 5.6f}, Piece::Front},
        {u"BerettaM12", {8.8f, -2.9f, 7.3f}, Piece::Handle},
        {u"SCAR", {20.0f, 0.0f, 7.4f}, Piece::Front},
        {u"SCAR", {13.3f, 0.0f, -5.4f}, Piece::Magazine},
        {u"KSG12", {23.7f, 0.0f, -6.0f}, Piece::Front},
        {u"Steyr", {15.7f, -3.9f, 6.7f}, Piece::Handle},
        {u"MP9", {2.4f, -3.4f, 5.3f}, Piece::Handle},
        {u"M1A", {17.8f, 0.0f, -5.2f}, Piece::Magazine},
        {u"Scorpion", {17.0f, 0.0f, 4.8f}, Piece::Front},
        {u"Scorpion", {12.0f, 0.0f, -5.3f}, Piece::Magazine},
        {u"G36k_Custom", {13.0f, 0.0f, -7.1f}, Piece::Magazine},
        {u"AK47", {22.0f, 0.0f, 2.9f}, Piece::Front},
        {u"AK47", {17.7f, 0.0f, -11.4f}, Piece::Magazine},
        {u"Glock17", {-2.0f, 0.0f, -5.0f}, Piece::Front},
    };
    for (const Case& c : Cases) {
        for (const bool left : {false, true}) {
            const Rack rack = c.piece == Piece::Handle ? Rack::Wanted : Rack::No;
            CHECK(Take(Gun(c.gun), c.palm, rack, left) == c.piece);
        }
    }
}

/// On every gun, a hand a couple of centimetres off what it reaches for still takes it.
void EveryGunByTouch() {
    std::mt19937 random{7};
    std::normal_distribution<float> off{0.0f, 1.5f};
    constexpr int Tries = 400;
    for (const GunShape& gun : GunShapes) {
        const auto share = [&](Piece piece, Rack rack, auto&& place) {
            int right = 0;
            for (int i = 0; i < Tries; ++i) {
                const Vec3 p = place(static_cast<float>(i) / (Tries - 1));
                right += Take(gun, {p.x + off(random), p.y + off(random), p.z + off(random)},
                              rack) == piece;
            }
            return 100 * right / Tries;
        };
        const auto report = [&](const char* what, int percent, int least) {
            if (percent < least) {
                std::string name;
                for (const char16_t* c = gun.name; *c != 0; ++c) {
                    name += static_cast<char>(*c);
                }
                std::printf("%s: %s right %d times in 100\n", name.c_str(), what, percent);
                ++failures;
            }
        };
        const Box& f = gun.front;
        report("front",
               share(Piece::Front, Rack::No,
                     [&](float t) {
                         // Along it, from past its rear end.
                         const float from = f.low.x + 2.0f,
                                     to = std::min(f.high.x, f.low.x + 18.0f);
                         return Vec3{from + (to - from) * t, 0.0f, (f.low.z + f.high.z) / 2};
                     }),
               90);
        if (gun.has_magazine) {
            const Box& m = gun.magazine;
            report("magazine",
                   share(Piece::Magazine, Rack::No,
                         [&](float) {
                             return Vec3{(m.low.x + m.high.x) / 2, (m.low.y + m.high.y) / 2,
                                         m.low.z + (m.high.z - m.low.z) / 3};
                         }),
                   85);
        }
        if (gun.pump) {
            report("pump", share(Piece::Front, Rack::Wanted, [&](float) { return gun.mark; }), 95);
        } else if (gun.has_handle) {
            report("handle", share(Piece::Handle, Rack::Wanted, [&](float) { return gun.mark; }),
                   95);
        }
    }
}

void NothingBeyondTheMuzzle() {
    for (const GunShape& gun : GunShapes) {
        CHECK(Take(gun, {gun.front.high.x + 10.0f, 0.0f, gun.front.high.z}) == Piece::None);
        CHECK(Take(gun, {20.0f, 0.0f, -40.0f}, Rack::Wanted) == Piece::None);
    }
}

void PistolsKeepTheirMagazine() {
    for (const char16_t* name : {u"Glock17", u"Colt1911", u"DesertEagle", u"USP", u"Python"}) {
        const GunShape& gun = Gun(name);
        CHECK(!gun.long_gun && !gun.has_magazine);
        CHECK(Take(gun, {-1.0f, 0.0f, -8.0f}) == Piece::Front);
    }
    // The Roni says it is a pistol and is held as a long gun.
    CHECK(Gun(u"GlockMicroRoni").long_gun && Gun(u"GlockMicroRoni").has_magazine);
}

void TheHandleNobodyWaitsFor() {
    const GunShape& m15 = Gun(u"M15");
    CHECK(Take(m15, m15.mark, Rack::No) != Piece::Handle);
    CHECK(Take(m15, m15.mark, Rack::Idle) == Piece::Handle);
    CHECK(Take(m15, {m15.mark.x - 6.0f, m15.mark.y, m15.mark.z}, Rack::Idle) != Piece::Handle);
    // Inside the handguard's reach the hand holds the gun.
    const GunShape& p90 = Gun(u"FNP90");
    CHECK(Take(p90, p90.mark, Rack::Idle) == Piece::Front);
    CHECK(Take(p90, p90.mark, Rack::Wanted) == Piece::Handle);
    // A pump is held, not taken.
    const GunShape& ksg = Gun(u"KSG12");
    CHECK(Take(ksg, ksg.mark, Rack::Idle) == Piece::Front);
    CHECK(Take(ksg, ksg.mark, Rack::Wanted) == Piece::Front);
}

void TheGunsWithTheHandleInFront() {
    std::string found;
    for (const GunShape& gun : GunShapes) {
        if (gun.handle_in_front) {
            CHECK(Take(gun, gun.mark, Rack::Idle) == Piece::Front);
            CHECK(Take(gun, gun.mark, Rack::Wanted) == Piece::Handle);
            for (const char16_t* c = gun.name + 10; *c != 0; ++c) {
                found += static_cast<char>(*c);
            }
            found += ' ';
        }
    }
    if (found != "FNP90_C SCAR_C SE_FNP90_C ") {
        std::printf("the handle is in front on: %s\n", found.c_str());
        ++failures;
    }
}

void ThePartFollowsTheHand() {
    for (const GunShape& gun : GunShapes) {
        CHECK(ShownPull(gun, 0.0f) == 0.0f && ShownPull(gun, -0.1f) == 0.0f);
        CHECK(ShownPull(gun, 0.005f) == 0.0f);
        CHECK(ShownPull(gun, 0.045f) > 3.0f && ShownPull(gun, 0.045f) < 4.5f);
        CHECK(ShownPull(gun, 0.30f) <= 8.0f);
    }
}

void WithNoMagazineThereIsNoneToTake() {
    const GunShape& ak = Gun(u"AK47");
    const Vec3 at{14.0f, 0.0f, -15.0f};
    CHECK(FindTouch(ak, false, at, std::nullopt, true, Rack::No).piece == Piece::Magazine);
    const Touch out = FindTouch(ak, false, at, std::nullopt, false, Rack::No);
    CHECK(out.piece != Piece::Magazine);
    CHECK(out.OnTheGun());
}

void AGripUnderTheBarrel() {
    const GunShape& ak = Gun(u"AK47");
    const Vec3 at{31.0f, 0.0f, -10.0f};
    CHECK(FindTouch(ak, false, at, std::nullopt, true, Rack::No).piece != Piece::Front);
    CHECK(FindTouch(ak, false, at, Vec3{31.0f, 0.0f, -6.0f}, true, Rack::No).piece == Piece::Front);
}

void TheRoniIsNoPistol() {
    const GunShape* const roni = &Gun(u"GlockMicroRoni");
    const GunShape* const python = &Gun(u"Python");
    const GunShape* const glock = &Gun(u"Glock17");
    const GunShape* const m15 = &Gun(u"M15");
    const auto of = [](std::initializer_list<const GunShape*> guns) {
        return PistolOf({guns.begin(), guns.size()});
    };
    CHECK(of({roni, python}) == 1 && of({python, roni}) == 0);
    CHECK(of({roni, glock}) == 1 && of({m15, glock}) == 1);
    // The revive pistol is none of the guns.
    CHECK(of({roni, nullptr}) == 1 && of({m15, nullptr}) == 1);
    CHECK(of({nullptr, nullptr}) == 1 && of({m15}) == -1 && of({}) == -1);
}

void TheChestAgainstTheGun() {
    const GunShape& m15 = Gun(u"M15");
    const Touch away = FindTouch(m15, false, {10.0f, -40.0f, 0.0f}, std::nullopt, true, Rack::Idle);
    CHECK(ChestWins(5.0f, 30.0f, away) && ChestWins(30.0f, 17.0f, away));
    CHECK(!ChestWins(19.0f, 19.0f, away));
    // On the handle, a place 12 cm off does not take the hand; right in the place it does.
    const Touch handle = FindTouch(m15, false, m15.mark, std::nullopt, true, Rack::Wanted);
    CHECK(handle.piece == Piece::Handle && !ChestWins(12.0f, 3.0f, handle));
    const Touch near = FindTouch(m15, false, {m15.mark.x - 7.0f, m15.mark.y, m15.mark.z},
                                 std::nullopt, true, Rack::No);
    CHECK(near.piece == Piece::None);
    CHECK(ChestWins(6.0f, 6.0f, near) && !ChestWins(12.0f, 6.0f, near));
    // On the handguard only a place about as near does.
    const Touch front = FindTouch(m15, false, {30.0f, 0.0f, 3.0f}, std::nullopt, true, Rack::No);
    CHECK(front.piece == Piece::Front && ChestWins(7.0f, 7.0f, front));
    CHECK(!ChestWins(10.0f, 10.0f, front));
}

} // namespace

void TheHandStaysWhereItClosed() {
    int slide = 0;
    for (const GunShape& gun : GunShapes) {
        const Vec3 hold{20.0f, -1.0f, 1.0f};
        if (gun.slide_high <= gun.slide_low) {
            CHECK(SlideOf(gun, {30.0f, 0.0f, 0.0f}, hold) == 0.0f);
            continue;
        }
        ++slide;
        const float middle = (gun.slide_low + gun.slide_high) / 2;
        CHECK(std::abs(SlideOf(gun, {middle, 0.0f, 0.0f}, hold) - (middle - 20.0f)) < 1e-4f);
        CHECK(std::abs(SlideOf(gun, {90.0f, 0.0f, 0.0f}, hold) - (gun.slide_high - 20.0f)) < 1e-4f);
        CHECK(std::abs(SlideOf(gun, {-9.0f, 0.0f, 0.0f}, hold) - (gun.slide_low - 20.0f)) < 1e-4f);
    }
    CHECK(slide > 15);
}

void TheOpenCylinderIsOnTheFreeHandsSide() {
    CHECK(ToCylinder({7.2f, -2.9f, 1.9f}, false) < 0.1f && ToCylinder({7.2f, 2.9f, 1.9f}, true) < 0.1f);
    CHECK(ToCylinder({7.2f, -12.0f, 1.9f}, false) < 12.0f);
    CHECK(ToCylinder({-20.0f, -30.0f, -40.0f}, false) > 40.0f); // at the hip
}

void TwoHandsRoundOnePistol() {
    const auto of = [](const char16_t* name) {
        return *std::ranges::find_if(GunShapes, [&](const GunShape& g) {
            return std::u16string_view{g.name} == name;
        });
    };
    const GunShape usp = of(u"BP_Weapon_USP_C"), m15 = of(u"BP_Weapon_M15_C");
    const auto piece = [](const GunShape& gun, float apart, bool in, Rack rack, Piece had) {
        Touch touch{.piece = had};
        HoldPistolToo(gun, apart, in, rack, touch);
        return touch.piece;
    };
    CHECK(piece(usp, 6.0f, true, Rack::No, Piece::None) == Piece::Front);
    CHECK(piece(usp, 17.0f, true, Rack::No, Piece::None) == Piece::Front);
    CHECK(piece(usp, 18.0f, true, Rack::No, Piece::None) == Piece::None);
    CHECK(piece(usp, 6.0f, true, Rack::Wanted, Piece::None) == Piece::None); // for the slide
    CHECK(piece(usp, 6.0f, false, Rack::No, Piece::None) == Piece::None);    // the magazine is out
    CHECK(piece(usp, 6.0f, true, Rack::No, Piece::Handle) == Piece::Handle);
    CHECK(piece(m15, 6.0f, true, Rack::No, Piece::None) == Piece::None);
}

int GunTouchChecks() {
    TwoHandsRoundOnePistol();
    TheOpenCylinderIsOnTheFreeHandsSide();
    TheHandStaysWhereItClosed();
    TheMeasuredPlaces();
    EveryGunByTouch();
    NothingBeyondTheMuzzle();
    PistolsKeepTheirMagazine();
    TheHandleNobodyWaitsFor();
    TheGunsWithTheHandleInFront();
    ThePartFollowsTheHand();
    WithNoMagazineThereIsNoneToTake();
    AGripUnderTheBarrel();
    TheRoniIsNoPistol();
    TheChestAgainstTheGun();
    std::printf(failures == 0 ? "gun touch: all checks passed\n" : "gun touch: %d checks failed\n",
                failures);
    return failures == 0 ? 0 : 1;
}
