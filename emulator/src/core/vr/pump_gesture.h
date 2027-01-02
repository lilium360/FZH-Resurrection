// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include "core/vr/full_vr_controls.h"

namespace Core::Vr {

/// Where the hand on a pump is along the gun, told by how far apart the two hands are: the gun
/// turns as the hands move, and what is measured in its axes comes home with the hand still back.
class PumpRail {
public:
    /// `hand`: from the gun hand, metres; `back`: the way the pump is pulled, in the same axes.
    /// Metres towards the gun's back.
    float Along(const Vec3& hand, const Vec3& back) {
        const float square = FullVr::Dot(hand, hand);
        const float seen = FullVr::Dot(hand, back);
        if (!aside) {
            aside = std::max(square - seen * seen, 0.0f);
        }
        // (The distance says how far, not on which side of the gun hand.)
        return std::copysign(std::sqrt(std::max(square - *aside, 0.0f)), seen);
    }
    void Reset() {
        aside.reset();
    }

private:
    std::optional<float> aside; // squared, as the hand took hold
};

/// Working a pump with the hand that holds the gun by it: back along the barrel and home again.
/// Two hands on a gun come nearer each other all the time, slowly, as when it is lowered, so what
/// counts is a pull from where the hand has just been: its rest follows it, slowly back and quickly
/// forward. No single frame decides.
class PumpGesture {
public:
    struct Settings {
        /// Pulled this far back it has racked: less when the gun waits for it.
        float wanted{0.045f};
        float idle{0.065f};
        /// How long the rest takes to come after a hand that has gone back.
        double wanted_follow{2.0};
        double idle_follow{0.25};
        double forward_follow{0.05};
        /// The hand back within this of its rest closes the pump.
        float home{0.02f};
        /// Updates in a row the pull has to be far enough on.
        int updates{2};
    };

    enum class Event { None, Pulled, Closed };

    struct Result {
        Event event{Event::None};
        /// How far back the pump is, metres.
        float pull{};
    };

    PumpGesture() = default;
    explicit PumpGesture(const Settings& settings_) : settings{settings_} {}

    /// `along`: where the hand is along the gun, metres towards its back; nothing when it does not
    /// hold the pump. `wanted`: the gun waits for it.
    Result Update(double now, std::optional<float> along, bool wanted) {
        Result out;
        const double dt = std::clamp(now - last, 0.0, 0.1);
        last = now;
        if (!along) {
            // Let go, an open pump closes.
            out.event = open ? Event::Closed : Event::None;
            open = false;
            rest.reset();
            far_updates = 0;
            return out;
        }
        if (!rest) {
            rest = *along;
        }
        const float pull = *along - *rest;
        if (open) {
            if (pull <= settings.home) {
                open = false;
                far_updates = 0;
                rest = *along;
                out.event = Event::Closed;
            }
        } else {
            far_updates = pull >= (wanted ? settings.wanted : settings.idle) ? far_updates + 1 : 0;
            if (far_updates >= settings.updates) {
                open = true;
                out.event = Event::Pulled;
            } else if (far_updates == 0) {
                const double follow = pull < 0.0f ? settings.forward_follow
                                      : wanted    ? settings.wanted_follow
                                                  : settings.idle_follow;
                *rest += pull * static_cast<float>(1.0 - std::exp(-dt / follow));
            }
        }
        out.pull = std::max(*along - *rest, 0.0f);
        return out;
    }

    bool Open() const {
        return open;
    }
    void Reset() {
        *this = PumpGesture{settings};
    }

private:
    Settings settings;
    std::optional<float> rest;
    bool open{};
    int far_updates{};
    double last{};
};

} // namespace Core::Vr
