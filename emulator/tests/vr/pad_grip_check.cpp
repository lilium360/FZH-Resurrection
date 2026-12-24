// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cmath>
#include <cstdio>

#include "core/vr/pad_grip.h"

using namespace Core::Vr;

namespace {
int failed = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        failed = 1;
    }
}
bool Near(float a, float b) {
    return std::abs(a - b) < 1e-5f;
}
} // namespace

int PadGripChecks() {
    // What the launcher sends and what comes back are the same six numbers, however often.
    PadGrip grip{0.013f, 0.07f, 0.3f, -12.3f, 4.5f, 0.1f};
    for (int i = 0; i < 1000; ++i) {
        const auto back = PadGrip::Parse(grip.Line());
        Check(back.has_value(), "a written line is read");
        grip = back.value_or(PadGrip{});
    }
    Check(grip.Line() == "0.013 0.070 0.300 -12.3 4.5 0.1\n",
          "a thousand round trips do not drift");
    Check(PadGrip{-0.0001f}.Rounded().Line() == "0.000 0.000 0.000 0.0 0.0 0.0\n", "no minus zero");

    Check(!PadGrip::Parse(""), "an empty file");
    Check(!PadGrip::Parse("0.013 0.070 0.300 -12.3 4.5"), "half a line");
    Check(!PadGrip::Parse("0.013 0.070 0.300 -12.3 4.5 0.1"), "a line without its end");
    Check(!PadGrip::Parse("0 0 0 0 0 nan\n"), "not a number");
    Check(!PadGrip::Parse("0.9 0 0 0 0 0\n"), "too far to the right");
    Check(!PadGrip::Parse("0 0 0 120 0 0\n"), "turned too far");

    const Vec3 offset = PadGrip{0.1f, 0.2f, 0.3f}.Offset();
    Check(Near(offset.x, 0.1f) && Near(offset.y, 0.2f) && Near(offset.z, -0.3f),
          "forward is away from the player");
    // Muzzle up, right and clockwise, one at a time: where the muzzle (-Z) and the top (+Y) go.
    const Vec3 up = Rotate(PadGrip{.pitch = 90.0f}.Rotation(), {0.0f, 0.0f, -1.0f});
    Check(Near(up.y, 1.0f), "pitch lifts the muzzle");
    const Vec3 right = Rotate(PadGrip{.yaw = 90.0f}.Rotation(), {0.0f, 0.0f, -1.0f});
    Check(Near(right.x, 1.0f), "yaw turns the muzzle right");
    const Vec3 top = Rotate(PadGrip{.roll = 90.0f}.Rotation(), {0.0f, 1.0f, 0.0f});
    Check(Near(top.x, 1.0f), "roll is clockwise from behind");
    std::printf("pad grip: %s\n", failed ? "FAILED" : "all checks passed");
    return failed;
}
