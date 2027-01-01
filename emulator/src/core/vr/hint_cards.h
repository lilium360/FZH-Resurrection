// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string_view>
#include <utility>

#include "core/vr/vr_runtime.h"

namespace Core::Vr::HintCards {

/// The small cards of the full VR mode: the next gesture of a reload by hand, beside the gun, the
/// first times a gun of its kind is reloaded; and in the tutorial what only its voices said. Pure:
/// which card, and where; HintQuad shows it.

/// Kinds of reload, each learnt on its own.
enum class Kind { Rifle, Pistol, Pump, Revolver, Above, Aside, Count };

struct Card {
    /// The picture and the words, by their names in resources/hint-cards.bin.
    std::string_view picture;
    std::string_view words;
    bool operator==(const Card&) const = default;
};

struct Reload {
    Kind kind{Kind::Rifle};
    int rounds{};
    int reserve{};
    /// The magazine is out of the gun (in the hand or gone), or a revolver's cylinder is open.
    bool out{};
    /// It waits for its handle, slide or pump.
    bool rack{};
    /// The gun hangs, fires or is aimed along, the player is down, or a menu is open.
    bool away{};
};

/// The next gesture; nothing for a gun that is still loaded.
inline std::optional<Card> NextStep(const Reload& r) {
    if (r.away) {
        return std::nullopt;
    }
    if (r.rack) {
        switch (r.kind) {
        case Kind::Pump:
            return Card{"pump", "ReloadPump"};
        case Kind::Pistol:
            return Card{"slide", "ReloadSlide"};
        case Kind::Revolver:
            return std::nullopt;
        default:
            return Card{"lever", "ReloadLever"};
        }
    }
    if (r.reserve <= 0 || (!r.out && r.rounds > 0)) {
        return std::nullopt;
    }
    if (r.kind == Kind::Pump) {
        return Card{"shell", "ReloadShell"};
    }
    if (!r.out) {
        return r.kind == Kind::Revolver ? Card{"cylinder", "ReloadCylinder"}
                                        : Card{"release", "ReloadRelease"};
    }
    switch (r.kind) {
    case Kind::Revolver:
        return Card{"round", "ReloadRound"};
    case Kind::Above:
        return Card{"above", "ReloadAbove"};
    case Kind::Aside:
        return Card{"aside", "ReloadAside"};
    default:
        return Card{"magazine", "NewMagazine"};
    }
}

/// How many reloads of each kind the player has done by hand. The cards of a kind are for the first
/// `Taught` of them.
class Learnt {
public:
    static constexpr int Taught = 5;

    bool Knows(Kind kind) const {
        return done[Index(kind)] >= Taught;
    }
    /// Once a frame: true when a reload has just been finished, the gun ready to fire with more
    /// rounds than before (a cylinder swung out and in again, a magazine put back, are none).
    bool Update(const Reload& r) {
        if (r.kind != kind) {
            kind = r.kind;
            going = false;
            before = r.rounds;
        }
        if (r.out || r.rack || r.rounds == 0) {
            going = true;
            return false;
        }
        const int had = std::exchange(before, r.rounds);
        if (!going) {
            return false;
        }
        going = false;
        if (r.rounds <= had || Knows(kind)) {
            return false;
        }
        ++done[Index(kind)];
        return true;
    }

    std::array<int, static_cast<size_t>(Kind::Count)> done{};

private:
    static size_t Index(Kind kind) {
        return static_cast<size_t>(kind);
    }
    Kind kind{Kind::Rifle};
    bool going{};
    int before{};
};

/// The tutorial: after which of its phrases the level itself shows no sign, and the card that says
/// what the phrase did. `on_door`: the charge held out is where it is wanted, and the level's own
/// sign (let go) is the one to follow.
inline std::optional<Card> AfterPhrase(int phrase, bool on_door = false) {
    switch (phrase) {
    case 1:
    case 2:
        return Card{"walk", "TutorialCircle"};
    case 5:
    case 12:
        return Card{"marker", "TutorialMarker"};
    case 14:
    case 15:
        return Card{"window", "TutorialWindow"};
    case 18:
    case 19: // until it is placed
        return on_door ? std::nullopt : std::optional{Card{"mark", "TutorialMark"}};
    case 21:
        return Card{"exit", "TutorialFinish"};
    default:
        return std::nullopt;
    }
}

/// Whether the player looks along the barrel: the eyes near its line, the gaze its way.
inline bool Aims(const Vec3& eyes, const Vec3& gaze, const Vec3& grip, const Vec3& barrel) {
    constexpr float Near = 0.09f;
    constexpr float Along = 0.94f; // 20 degrees
    const Vec3 d{eyes.x - grip.x, eyes.y - grip.y, eyes.z - grip.z};
    const float t = d.x * barrel.x + d.y * barrel.y + d.z * barrel.z;
    const Vec3 off{d.x - barrel.x * t, d.y - barrel.y * t, d.z - barrel.z * t};
    return t < 0.0f && std::sqrt(off.x * off.x + off.y * off.y + off.z * off.z) <= Near &&
           gaze.x * barrel.x + gaze.y * barrel.y + gaze.z * barrel.z >= Along;
}

/// The tutorial's door, which only a charge on it opens (its leaf in the level, centimetres).
inline bool OnTutorialDoor(const Vec3& at) {
    return std::abs(at.x - 2105.0f) <= 25.0f && at.y >= -2202.0f && at.y <= -2102.0f &&
           at.z >= 105.0f && at.z <= 325.0f;
}

/// Beside the gun: `at` the piece the gesture is for, on the line of the barrel; to the free hand's
/// side of it (`aside`, a unit way), a little below, and never nearer the eyes than one can read.
inline Vec3 Beside(const Vec3& at, const Vec3& aside, const Vec3& eyes) {
    constexpr float Off = 0.14f;
    constexpr float Below = 0.05f;
    constexpr float Read = 0.34f;
    Vec3 p{at.x + aside.x * Off, at.y + aside.y * Off - Below, at.z + aside.z * Off};
    const Vec3 d{p.x - eyes.x, p.y - eyes.y, p.z - eyes.z};
    const float far_off = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (far_off < Read && far_off > 1e-3f) {
        const float k = Read / far_off;
        p = {eyes.x + d.x * k, eyes.y + d.y * k, eyes.z + d.z * k};
    }
    return p;
}

} // namespace Core::Vr::HintCards
