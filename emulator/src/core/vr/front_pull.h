// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include "core/vr/vr_runtime.h"

namespace Core::Vr {

/// Racking a gun whose handle is within the handguard (the XM-R 90, the H5 Hornet) with the round
/// still in it. A squeeze there always holds the gun; the handle comes back only with a clean pull:
/// far, straight along the barrel, begun soon after the squeeze and with the gun hand still. A hand
/// that settles on the gun, or a gun that is moved, throws no round out.
class FrontPull {
public:
    struct Settings {
        float full{0.075f};
        /// The pull has begun once the hand is this far back.
        float begun{0.015f};
        double within{2.5};
        /// How far off the line of the barrel, as a share of the pull.
        float astray{0.5f};
        /// How far the gun hand may move and turn meanwhile.
        float still{0.04f};
        float turned{0.2617994f};
        /// The hand back within this of where it began closes the handle.
        float home{0.02f};
        int updates{2};
    };

    enum class Event { None, Pulled, Closed };

    struct Result {
        Event event{Event::None};
        float pull{};
    };

    /// `gun`: the gun hand's controller; `hand`: the free hand in the same space, while it holds
    /// the front grip and the gun may be racked, nothing else; `back`: the way the handle is
    /// pulled, in the gun hand's own axes.
    Result Update(double now, const std::optional<Pose>& gun, const std::optional<Vec3>& hand,
                  const Vec3& back) {
        Result out;
        if (!gun || !hand) {
            out.event = open ? Event::Closed : Event::None;
            *this = FrontPull{};
            return out;
        }
        if (!from) {
            from = *hand;
            gun_from = *gun;
            axis = Rotate(gun->orientation, back);
            squeezed_at = now;
        }
        const Vec3 d{hand->x - from->x, hand->y - from->y, hand->z - from->z};
        const float pull = d.x * axis.x + d.y * axis.y + d.z * axis.z;
        const Vec3 off{d.x - axis.x * pull, d.y - axis.y * pull, d.z - axis.z * pull};
        if (open) {
            if (pull <= settings.home) {
                open = false;
                spent = true;
                out.event = Event::Closed;
            }
            out.pull = std::max(pull, 0.0f);
            return out;
        }
        if (spent) {
            return out;
        }
        if (pull >= settings.begun) {
            begun = true;
        } else if (!begun && now - squeezed_at > settings.within) {
            spent = true;
            return out;
        }
        if (Moved(*gun)) {
            spent = true;
            return out;
        }
        const bool straight =
            std::sqrt(off.x * off.x + off.y * off.y + off.z * off.z) <= settings.astray * pull;
        enough = pull >= settings.full && straight ? enough + 1 : 0;
        if (enough >= settings.updates) {
            open = true;
            out.event = Event::Pulled;
            out.pull = pull;
        }
        return out;
    }

    bool Open() const {
        return open;
    }

private:
    bool Moved(const Pose& gun) const {
        const float x = gun.position.x - gun_from.position.x;
        const float y = gun.position.y - gun_from.position.y;
        const float z = gun.position.z - gun_from.position.z;
        const Quat& a = gun.orientation;
        const Quat& b = gun_from.orientation;
        const float dot = std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
        return std::sqrt(x * x + y * y + z * z) > settings.still ||
               2.0f * std::acos(std::min(dot, 1.0f)) > settings.turned;
    }

    Settings settings;
    std::optional<Vec3> from;
    Pose gun_from{};
    Vec3 axis{};
    double squeezed_at{};
    bool begun{};
    bool open{};
    bool spent{};
    int enough{};
};

} // namespace Core::Vr
