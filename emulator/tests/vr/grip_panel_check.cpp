// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cmath>
#include <cstdio>

#include "core/vr/grip_panel.h"

using namespace Core::Vr;

namespace {
int failed = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        failed = 1;
    }
}

constexpr double Frame = 1.0 / 90.0;

/// A player at the panel, frame by frame.
struct Player {
    GripPanel panel;
    double now = 0.0;
    GripPanel::Outcome last = GripPanel::Outcome::Open;

    explicit Player(const PadGrip& grip) : panel{grip} {
        Do({}, 0.1);
    }
    void Do(const GripPanel::Controls& in, double seconds) {
        for (double t = 0.0; t < seconds && last == GripPanel::Outcome::Open; t += Frame) {
            last = panel.Update(now, in);
            now += Frame;
        }
    }
    void Push(float x, float y, double seconds = 0.1) {
        Do({x, y}, seconds);
        Do({}, 0.1);
    }
    void Press(bool choose, bool leave) {
        Do({0.0f, 0.0f, choose, leave}, 0.1);
        Do({}, 0.1);
    }
};

bool Near(float a, float b) {
    return std::abs(a - b) < 1e-4f;
}

void Sticks() {
    using Event = StickPress::Event;
    const auto hold = [](double seconds, bool one_first) {
        StickPress sticks;
        int resets = 0, opens = 0;
        double now = 5.0;
        const auto run = [&](double length, bool left, bool right) {
            for (double t = 0.0; t < length; t += Frame, now += Frame) {
                const Event e = sticks.Update(now, left, right);
                resets += e == Event::Reset;
                opens += e == Event::Open;
            }
        };
        run(0.1, true, false);
        run(seconds, true, true);
        if (one_first) {
            run(0.2, false, true);
            Check(sticks.Taken(), "the click that is still in is not the game's");
        }
        run(0.2, false, false);
        Check(!sticks.Taken(), "both out: the clicks are the game's again");
        return std::pair{resets, opens};
    };
    Check(hold(0.1, false) == std::pair{1, 0}, "a short press resets the view, once");
    Check(hold(0.8, true) == std::pair{1, 0}, "let go before the second is up: a reset");
    Check(hold(1.2, false) == std::pair{0, 1}, "held for a second: opens, and no reset");
    Check(hold(4.0, true) == std::pair{0, 1}, "held on: opens once, and no reset when let go");

    StickPress sticks;
    sticks.Update(0.0, true, true);
    Check(!sticks.Progress(0.1), "a short press says nothing");
    sticks.Update(0.5, true, true);
    Check(sticks.Progress(0.5) && Near(*sticks.Progress(0.5), 0.5f), "half way");
    StickPress one;
    Check(one.Update(0.0, true, false) == Event::None && one.Update(9.0, true, false) == Event::None &&
              one.Update(9.1, false, false) == Event::None && !one.Taken(),
          "one stick alone is the game's");
    StickPress away;
    away.Update(0.0, true, true);
    away.Reset();
    Check(away.Update(60.0, false, false) == Event::None, "forgotten while nobody reads it");
}

void Panel() {
    const PadGrip start{0.012f, 0.064f, 0.287f, -3.5f, 0.0f, 0.0f};
    {
        Player p{start};
        Check(p.panel.Place() == 0 && p.panel.Grip() == start, "opens on the first line, unchanged");
        p.Push(1.0f, 0.1f);
        Check(Near(p.panel.Grip().right, 0.013f), "to the right: a millimetre more");
        p.Push(-1.0f, 0.0f);
        p.Push(-1.0f, 0.0f);
        Check(Near(p.panel.Grip().right, 0.011f), "to the left: less");
        for (int i = 0; i < 3; ++i) {
            p.Push(0.1f, -1.0f);
        }
        Check(p.panel.Place() == 3, "pushed towards the player: a line down each time");
        p.Push(1.0f, 0.0f);
        Check(Near(p.panel.Grip().pitch, -3.0f), "half a degree");
        p.Press(true, false);
        Check(p.panel.Place() == GripPanel::Save && p.last == GripPanel::Outcome::Open,
              "A on a line goes to Save, and saves nothing yet");
        p.Press(true, false);
        Check(p.last == GripPanel::Outcome::Saved, "A on Save saves");
        Check(Near(p.panel.Grip().right, 0.011f) && Near(p.panel.Grip().pitch, -3.0f),
              "what was tuned is what is saved");
    }
    {
        Player p{start};
        p.Push(1.0f, 0.0f, 3.0);
        const float far = p.panel.Grip().right - start.right;
        Check(far > 0.08f && far < 0.2f, "held: goes on, and faster after a while");
        p.Push(1.0f, 0.0f, 20.0);
        Check(Near(p.panel.Grip().right, 0.5f), "stops at the launcher's limit");
        p.Push(0.0f, 1.0f);
        for (int i = 0; i < 3; ++i) {
            p.Push(0.0f, -1.0f);
        }
        const float level = p.panel.Grip().pitch;
        p.Push(1.0f, 0.0f, 2.2);
        const float turned = p.panel.Grip().pitch - level;
        Check(turned > 6.0f && turned < 16.0f, "an angle can be followed by eye");
        p.Press(false, true);
        Check(p.last == GripPanel::Outcome::Left && p.panel.Grip() == start, "B: as it was");
    }
    {
        Player p{start};
        p.Push(0.0f, -1.0f, 4.0);
        Check(p.panel.Place() == GripPanel::Save, "down past the values: on Save, and no further");
        p.Push(-1.0f, 0.0f);
        Check(p.panel.Place() == GripPanel::Save, "nothing to the left of Save");
        p.Push(1.0f, 0.0f);
        Check(p.panel.Place() == GripPanel::Default, "Default next to it");
        p.Press(true, false);
        Check(p.panel.Grip() == GripPanel::Standard && p.last == GripPanel::Outcome::Open,
              "Default: the launcher's values, and the panel stays");
        p.Push(0.0f, 1.0f);
        Check(p.panel.Place() == GripPanel::Lines - 1, "up again: the last value");
        p.Push(0.0f, -1.0f);
        p.Push(1.0f, 0.0f);
        p.Push(1.0f, 0.0f);
        p.Push(1.0f, 0.0f);
        Check(p.panel.Place() == GripPanel::Back, "Back is the last");
        p.Press(true, false);
        Check(p.last == GripPanel::Outcome::Left && p.panel.Grip() == start, "Back: as it was");
    }
    {
        GripPanel panel{start};
        Check(panel.Update(0.0, {0.0f, 0.0f, true, true}) == GripPanel::Outcome::Open,
              "what is held as it opens is no answer");
        panel.Update(0.1, {});
        panel.Ignore();
        Check(panel.Update(0.2, {0.0f, 0.0f, false, true}) == GripPanel::Outcome::Open,
              "nor what was pressed while something else had the controllers");
        panel.Update(0.3, {0.5f, 0.5f});
        Check(panel.Place() == 0 && panel.Grip() == start, "a stick that leans does nothing");
    }
}
} // namespace

int GripPanelChecks() {
    Sticks();
    Panel();
    std::printf("grip panel: %s\n", failed ? "FAILED" : "all checks passed");
    return failed;
}
