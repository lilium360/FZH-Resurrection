// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>

#include "core/vr/vr_runtime.h"

namespace Core::Vr {

/// How the player's gun sits in the hand: six values, in the units and within the limits of the
/// launcher's Controller screen, which owns them. SHADPS4_XR_PAD_OFFSET and SHADPS4_XR_PAD_ROTATION
/// give them at the start; the file SHADPS4_XR_GRIP_FILE names holds them during the game, written
/// anew whenever they change on either side. Only these six numbers go back and forth, rounded as
/// the launcher shows them, never what is worked out from them: so they cannot drift.
struct PadGrip {
    float right{}, up{}, forward{}; ///< metres
    float pitch{}, yaw{}, roll{};   ///< degrees: muzzle up, muzzle right, clockwise from behind

    bool operator==(const PadGrip&) const = default;

    /// Where the gamepad is from the controller: to the right, up and towards the player.
    Vec3 Offset() const {
        return {right, up, -forward};
    }

    Quat Rotation() const {
        const auto about = [](float x, float y, float z, float degrees) {
            const float half = degrees * 3.14159265f / 360.0f;
            const float s = std::sin(half);
            return Quat{x * s, y * s, z * s, std::cos(half)};
        };
        return Normalize(Then(Then(about(0.0f, 1.0f, 0.0f, -yaw), about(1.0f, 0.0f, 0.0f, pitch)),
                              about(0.0f, 0.0f, 1.0f, -roll)));
    }

    /// The gamepad in the controller's own directions.
    Pose InHand() const {
        const Quat turn = Rotation();
        return {Rotate(turn, Offset()), turn};
    }

    /// What takes a point of the gun as it is held with this grip to where it would be with the
    /// other one, in the controller's own directions.
    Pose To(const PadGrip& other) const {
        const Pose from = InHand(), to = other.InHand();
        const Quat back{-from.orientation.x, -from.orientation.y, -from.orientation.z,
                        from.orientation.w};
        const Quat turn = Normalize(Then(to.orientation, back));
        const Vec3 shift = Rotate(turn, from.position);
        return {{to.position.x - shift.x, to.position.y - shift.y, to.position.z - shift.z}, turn};
    }

    /// To the launcher's steps (a millimetre, a tenth of a degree) and limits.
    PadGrip Rounded() const {
        const auto to = [](float value, float steps, float low, float high) {
            return std::clamp(std::round(value * steps) / steps, low, high) + 0.0f;
        };
        return {to(right, 1000.0f, -0.5f, 0.5f),   to(up, 1000.0f, -0.5f, 0.5f),
                to(forward, 1000.0f, -0.2f, 0.8f), to(pitch, 10.0f, -90.0f, 90.0f),
                to(yaw, 10.0f, -90.0f, 90.0f),     to(roll, 10.0f, -90.0f, 90.0f)};
    }

    /// The file's one line. Nothing for a line that is not whole (a file being written) or that
    /// holds what the launcher would not accept.
    static std::optional<PadGrip> Parse(const std::string& line) {
        PadGrip g;
        char end = 0;
        if (std::sscanf(line.c_str(), "%f %f %f %f %f %f%c", &g.right, &g.up, &g.forward, &g.pitch,
                        &g.yaw, &g.roll, &end) != 7 ||
            end != '\n') {
            return std::nullopt;
        }
        for (const float v : {g.right, g.up, g.forward, g.pitch, g.yaw, g.roll}) {
            if (!std::isfinite(v)) {
                return std::nullopt;
            }
        }
        const PadGrip rounded = g.Rounded();
        const auto same = [](float a, float b) { return std::abs(a - b) < 0.051f; };
        if (!same(g.right, rounded.right) || !same(g.up, rounded.up) ||
            !same(g.forward, rounded.forward) || !same(g.pitch, rounded.pitch) ||
            !same(g.yaw, rounded.yaw) || !same(g.roll, rounded.roll)) {
            return std::nullopt;
        }
        return rounded;
    }

    std::string Line() const {
        char text[96];
        std::snprintf(text, sizeof(text), "%.3f %.3f %.3f %.1f %.1f %.1f\n", right, up, forward,
                      pitch, yaw, roll);
        return text;
    }

private:
    static Quat Then(const Quat& a, const Quat& b) {
        return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    }
};

/// The launcher's own values.
inline constexpr PadGrip StandardGrip{0.0f, 0.07f, 0.3f, 0.0f, 0.0f, 0.0f};

} // namespace Core::Vr
