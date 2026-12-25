// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

#include "core/vr/pad_grip.h"

namespace Core::Vr {

/// Both sticks pressed in. Let go within a second, the view is reset; held that long, the
/// calibration of the gun opens instead, and the view stays as it is.
class StickPress {
public:
    static constexpr double Hold = 1.0;
    /// A press this short does not say yet that something is about to open.
    static constexpr double Unsaid = 0.25;

    enum class Event { None, Reset, Open };

    Event Update(double now, bool left, bool right) {
        const bool both = left && right;
        taken = both || (taken && (left || right));
        if (both && !since && !opened) {
            since = now;
        }
        if (since && !both) {
            since.reset();
            return Event::Reset;
        }
        if (since && now - *since >= Hold) {
            since.reset();
            opened = true;
            return Event::Open;
        }
        opened = opened && taken;
        return Event::None;
    }

    /// 0..1 while the two are held, once there is something to say; nothing otherwise.
    std::optional<float> Progress(double now) const {
        if (!since || now - *since < Unsaid) {
            return std::nullopt;
        }
        return static_cast<float>(std::clamp((now - *since) / Hold, 0.0, 1.0));
    }

    /// The clicks are not the game's: from both being in until neither is.
    bool Taken() const {
        return taken;
    }

    void Reset() {
        *this = {};
    }

private:
    std::optional<double> since;
    bool opened{};
    bool taken{};
};

/// The panel on which the player tunes how the gun sits in the hand while looking at it: six values
/// and below them Save, Default and Back. A stick picks a line and changes it, A chooses, B leaves.
/// Pure: what the controllers say in, the six values out, which hold from the moment they change.
class GripPanel {
public:
    static constexpr std::size_t Lines = 6;
    enum Choice : std::size_t { Save = Lines, Default, Back, Places };

    struct Line {
        float PadGrip::* value;
        float low, high; ///< the launcher's limits
        float step;      ///< a millimetre, half a degree
        int fast;        ///< steps at a time once the stick has been held for a while
    };
    static constexpr std::array<Line, Lines> Values{{
        {&PadGrip::right, -0.5f, 0.5f, 0.001f, 5},
        {&PadGrip::up, -0.5f, 0.5f, 0.001f, 5},
        {&PadGrip::forward, -0.2f, 0.8f, 0.001f, 5},
        {&PadGrip::pitch, -90.0f, 90.0f, 0.5f, 2},
        {&PadGrip::yaw, -90.0f, 90.0f, 0.5f, 2},
        {&PadGrip::roll, -90.0f, 90.0f, 0.5f, 2},
    }};
    static constexpr PadGrip Standard = StandardGrip;

    struct Controls {
        float x{}, y{}; ///< the stick: 1 to the right, 1 pushed away
        bool choose{};
        bool leave{};
    };
    enum class Outcome { Open, Saved, Left };

    explicit GripPanel(const PadGrip& now) : before{now}, grip{now.Rounded()} {}

    Outcome Update(double now, const Controls& in) {
        const bool choose = in.choose && !choose_held;
        const bool leave = in.leave && !leave_held;
        choose_held = in.choose;
        leave_held = in.leave;

        const Way way = Pushed(in);
        if (way != held) {
            held = way;
            held_since = now;
            Step(way, 1);
            next = now + FirstAgain;
        } else if (way != Way::None && now >= next) {
            const bool changes = (way == Way::Left || way == Way::Right) && place < Lines;
            Step(way, changes && now - held_since >= FastAfter ? Values[place].fast : 1);
            const bool angle = changes && place >= 3;
            next = now + (angle ? AngleAgain : changes ? ChangeAgain : MoveAgain);
        }

        if (leave || (choose && place == Back)) {
            grip = before;
            return Outcome::Left;
        }
        if (choose && place == Save) {
            return Outcome::Saved;
        }
        if (choose && place == Default) {
            grip = Standard;
        } else if (choose) {
            place = Save;
        }
        return Outcome::Open;
    }

    /// While the controllers answer something else: what is held meanwhile is no answer here.
    void Ignore() {
        choose_held = leave_held = true;
        held = Way::None;
    }

    /// 0..5 a value, then Choice.
    std::size_t Place() const {
        return place;
    }
    const PadGrip& Grip() const {
        return grip;
    }
    /// Where a value is between its limits, 0..1.
    static float Along(const PadGrip& of, std::size_t line) {
        const Line& l = Values[line];
        return std::clamp((of.*l.value - l.low) / (l.high - l.low), 0.0f, 1.0f);
    }

private:
    enum class Way { None, Up, Down, Left, Right };

    static constexpr double FirstAgain = 0.4;
    static constexpr double MoveAgain = 0.15;
    static constexpr double ChangeAgain = 0.06;
    static constexpr double AngleAgain = 0.1;
    static constexpr double FastAfter = 1.5;

    /// Which way the stick is pushed: only clearly one way, and until it is well back.
    Way Pushed(const Controls& in) const {
        const float across = std::abs(in.x), along = std::abs(in.y);
        const bool sideways = held == Way::Left || held == Way::Right;
        const bool upright = held == Way::Up || held == Way::Down;
        if (across >= (sideways ? 0.35f : 0.6f) && (sideways || across > along)) {
            return in.x < 0.0f ? Way::Left : Way::Right;
        }
        if (along >= (upright ? 0.35f : 0.6f) && (upright || along > across)) {
            return in.y < 0.0f ? Way::Down : Way::Up;
        }
        return Way::None;
    }

    void Step(Way way, int times) {
        switch (way) {
        case Way::Up:
            place = place >= Lines ? Lines - 1 : place > 0 ? place - 1 : 0;
            break;
        case Way::Down:
            place = std::min<std::size_t>(place >= Lines ? place : place + 1, Places - 1);
            break;
        case Way::Left:
        case Way::Right: {
            const int sign = way == Way::Left ? -1 : 1;
            if (place >= Lines) {
                place = std::clamp<std::size_t>(place + sign, Save, Back);
                break;
            }
            const Line& l = Values[place];
            grip.*l.value += static_cast<float>(sign * times) * l.step;
            grip = grip.Rounded();
            break;
        }
        case Way::None:
            break;
        }
    }

    PadGrip before;
    PadGrip grip;
    std::size_t place{};
    // What was down as the panel opened is not an answer to it.
    bool choose_held{true};
    bool leave_held{true};
    Way held{Way::None};
    double held_since{};
    double next{};
};

} // namespace Core::Vr
