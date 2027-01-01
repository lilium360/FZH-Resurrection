// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

#include "core/vr/hint_cards.h"
#include "core/vr/vr_runtime.h"

namespace Core::Vr::FullVr {

/// What the free hand takes of the gun in the other one: the piece its palm touches. Everything
/// here is in centimetres in the gun's own axes: from its grip, X to the muzzle, Y to the right,
/// Z up. Pure: the shapes are in gun_shapes.h, where the palm is comes from the game.

struct Box {
    Vec3 low;
    Vec3 high;

    /// How far `p` is from the box, 0 inside.
    float From(const Vec3& p) const {
        const float x = std::max({low.x - p.x, p.x - high.x, 0.0f});
        const float y = std::max({low.y - p.y, p.y - high.y, 0.0f});
        const float z = std::max({low.z - p.z, p.z - high.z, 0.0f});
        return std::sqrt(x * x + y * y + z * z);
    }
};

struct GunShape {
    /// The class of the gun in the game.
    const char16_t* name{};
    /// Held along its handguard; else a pistol, held round its grip.
    bool long_gun{};
    /// Its moving part is a pump: where the hand holds the gun, and so never taken as a handle
    /// (see PumpGesture).
    bool pump{};
    /// For a left gun hand the game has a model of its own, the mirror image of this one.
    bool left_model{};
    /// Its handle is where the hand holds the gun: with the round still in it, a squeeze there
    /// always holds (see FrontPull).
    bool handle_in_front{};
    /// Where the free hand holds it, with nothing fitted under the barrel.
    Box front;
    /// What a hand can close on of the magazine. Never a pistol's, which is inside the grip.
    bool has_magazine{};
    Box magazine;
    /// The handle, slide or pump: all that moves with it, and the point it is pulled by.
    bool has_handle{};
    Box handle;
    Vec3 mark;
    /// Between where the palm may stay along the gun when it closes on it, and how much higher than
    /// in the game's own hold. Both 0: it always goes to that one (a grip of its own, no room).
    float slide_low{};
    float slide_high{};
    float rise{};
};

/// How far along the gun (cm) the drawn hand moves from the game's own hold, to stay where the palm
/// closed.
inline float SlideOf(const GunShape& gun, const Vec3& palm, const Vec3& hold) {
    return gun.slide_high > gun.slide_low
               ? std::clamp(palm.x, gun.slide_low, gun.slide_high) - hold.x
               : 0.0f;
}

enum class Piece { None, Front, Magazine, Handle };

/// Whether the gun waits for its handle to be pulled, or can only be racked for the sake of it.
enum class Rack { No, Idle, Wanted };

struct Touch {
    /// A piece is taken within this of the palm.
    static constexpr float Reach = 9.0f;
    /// Two pieces this near each other's distance count as equally near.
    static constexpr float Same = 1.5f;
    /// What moves with the handle is taken as this much wider.
    static constexpr float HandleMargin = 2.0f;
    /// A handle nobody waits for is taken this near its mark, and only if nearer than the others
    /// by `IdleLead`.
    static constexpr float IdleReach = 4.0f;
    static constexpr float IdleLead = 1.0f;
    /// A hand this near the magazine or the handle is on the gun, even with nothing to do there.
    static constexpr float OnGun = 3.0f;

    static constexpr float Never = 1e9f;

    Piece piece{Piece::None};
    /// How far the palm is from the piece taken.
    float distance{Never};
    /// How far it is from each, whether it can be taken or not.
    float front{Never};
    float magazine{Never};
    float handle{Never};
    /// How far it is from the handle's mark.
    float mark{Never};

    bool OnTheGun() const {
        return piece != Piece::None || std::min(magazine, handle) <= OnGun;
    }
};

/// The middle of the palm from the wrist's bone, along the fingers and out of the palm (unit ways).
inline Vec3 Palm(const Vec3& wrist, const Vec3& fingers, const Vec3& out) {
    constexpr float Along = 6.5f;
    constexpr float Out = 1.5f;
    return {wrist.x + fingers.x * Along + out.x * Out, wrist.y + fingers.y * Along + out.y * Out,
            wrist.z + fingers.z * Along + out.z * Out};
}

/// `support`: where the game would have the palm of the hand that holds the gun, if known (a grip
/// fitted under the barrel puts it lower). `magazine_in`: there is a magazine to pull out.
inline Touch FindTouch(const GunShape& gun, bool left_gun, Vec3 palm, std::optional<Vec3> support,
                       bool magazine_in, Rack rack) {
    if (left_gun && gun.left_model) {
        palm.y = -palm.y;
    }
    Touch out;
    Box front = gun.front;
    if (support && gun.long_gun) {
        front.low.x = std::min(front.low.x, support->x - 6.0f);
        front.low.z = std::min(front.low.z, support->z);
    }
    out.front = front.From(palm);
    if (gun.has_magazine) {
        out.magazine = gun.magazine.From(palm);
    }
    if (gun.has_handle && !gun.pump) {
        out.handle = std::max(gun.handle.From(palm) - Touch::HandleMargin, 0.0f);
        const Vec3 d{palm.x - gun.mark.x, palm.y - gun.mark.y, palm.z - gun.mark.z};
        out.mark = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    }
    const auto offer = [&out](Piece piece, float distance) {
        if (distance <= Touch::Reach && distance < out.distance - Touch::Same) {
            out.piece = piece;
            out.distance = distance;
        }
    };
    const float magazine = magazine_in ? out.magazine : Touch::Never;
    if (!gun.pump && (rack == Rack::Wanted ||
                      (rack == Rack::Idle && !gun.handle_in_front && out.mark <= Touch::IdleReach &&
                       out.handle + Touch::IdleLead <= std::min(out.front, magazine)))) {
        offer(Piece::Handle, out.handle);
    }
    offer(Piece::Front, out.front);
    offer(Piece::Magazine, magazine);
    return out;
}

/// How far back the moving part is drawn, cm, with the hand `pull` metres back from where it took
/// hold: no further than such a part goes, and still for the little a hand always moves.
inline float ShownPull(const GunShape& gun, float pull) {
    constexpr float Still = 0.8f;
    const float most = gun.pump ? 8.0f : gun.long_gun ? 6.0f : 4.0f;
    return std::clamp(pull * 100.0f - Still, 0.0f, most);
}

/// Two real hands round one pistol meet before the drawn ones do: with nothing else under the palm,
/// this near each other (cm) the free hand holds the pistol too. Not while it is reloaded or waits
/// for its slide.
inline void HoldPistolToo(const GunShape& gun, float hands_apart, bool magazine_in, Rack rack,
                          Touch& touch) {
    constexpr float Together = 17.0f;
    if (!gun.long_gun && !gun.pump && touch.piece == Piece::None && magazine_in &&
        rack != Rack::Wanted && hands_apart <= Together) {
        touch.piece = Piece::Front;
        touch.front = 0.0f;
        touch.distance = 0.0f;
    }
}

/// A revolver's cylinder swung out, towards the free hand: how far the palm is from it, cm. (Measured
/// on the model: the cylinder a quarter turn round its crane.)
inline float ToCylinder(const Vec3& palm, bool left_gun) {
    const Vec3 d{palm.x - 7.2f, palm.y - (left_gun ? 2.9f : -2.9f), palm.z - 1.9f};
    return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
}

/// Whose reload it is, for the hint cards.
inline HintCards::Kind KindOf(const GunShape& gun) {
    const std::u16string_view name{gun.name};
    const auto has = [&](std::u16string_view part) {
        return name.find(part) != std::u16string_view::npos;
    };
    return gun.pump            ? HintCards::Kind::Pump
           : has(u"Python")    ? HintCards::Kind::Revolver
           : has(u"FNP90")     ? HintCards::Kind::Above
           : has(u"Sten")      ? HintCards::Kind::Aside
           : !gun.long_gun     ? HintCards::Kind::Pistol
                               : HintCards::Kind::Rifle;
}

/// Which of the character's guns is the pistol, the one at the hip: the only one that is not held
/// as a long gun (`guns`: the shape of each, null for a gun that is none of ours, like the revive
/// pistol). Else the second of the loadout. (The gun with a slide it is not: the Roni has one.)
inline int PistolOf(std::span<const GunShape* const> guns) {
    int pistol = -1, found = 0;
    for (std::size_t i = 0; i < guns.size(); ++i) {
        if (guns[i] == nullptr || !guns[i]->long_gun) {
            pistol = static_cast<int>(i);
            ++found;
        }
    }
    return found == 1 ? pistol : guns.size() >= 2 ? 1 : -1;
}

/// Whether a squeeze is the chest's and not the gun's. `drawn` and `real`: how far the palm of the
/// hand the player sees and the hand itself are from the place on the chest. Near the handle,
/// wanted or not, only the drawn hand counts and the place has to be nearer than the handle;
/// against the other pieces a tie is the chest's.
inline bool ChestWins(float drawn, float real, const Touch& touch) {
    constexpr float Within = 18.0f;
    /// A place is as big as this.
    constexpr float Size = 6.5f;
    constexpr float Lead = 1.5f;
    const float nearest = std::min(drawn, real);
    if (nearest > Within) {
        return false;
    }
    const float handle = std::min(touch.piece == Piece::Handle ? touch.distance : Touch::Never,
                                  std::max(touch.mark - Touch::HandleMargin, 0.0f));
    if (handle <= Touch::Reach && std::max(drawn - Size, 0.0f) + Lead > handle) {
        return false;
    }
    const bool other = touch.piece == Piece::Front || touch.piece == Piece::Magazine;
    return !other || std::max(nearest - Size, 0.0f) <= touch.distance + Lead;
}

} // namespace Core::Vr::FullVr
