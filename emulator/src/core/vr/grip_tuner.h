// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>

#include "core/vr/grip_panel.h"

namespace Core::Vr {

/// How the gun sits in the player's hand during the game: as the launcher saved it, which the file
/// named by SHADPS4_XR_GRIP_FILE tells, or as the player tunes it on the panel that both sticks
/// held in open (GripPanel), which goes back to the launcher through the same file. For one thread,
/// the one that reads the controllers.
class GripTuner {
public:
    struct Controls {
        bool left_click{}, right_click{};
        float left_x{}, left_y{}, right_x{}, right_y{};
        bool a{}, b{}, menu{};
    };
    struct Output {
        /// Both sticks were pressed in and let go: the view is to be reset.
        bool reset_view{};
        /// The sticks' clicks are not the game's.
        bool takes_clicks{};
        /// The panel has the controllers: neither sticks, triggers nor buttons are the game's.
        bool takes_controls{};
    };

    /// At the start, before anything else.
    void Start(const PadGrip& now);
    /// Takes over what the launcher saved meanwhile, twice a second; not while the panel is open.
    void Follow(double now);
    Output Update(double now, const Controls& in);
    /// The controllers are not read for a while. An open panel stays, with what it holds.
    void LetGo();
    /// Something else plays: the panel closes with what was before it.
    void Cancel();

    const PadGrip& Grip() const {
        return panel ? panel->Grip() : grip;
    }

private:
    bool WriteFile() const;
    void Show() const;

    std::string file;
    double looked{-1.0};
    PadGrip grip{};
    StickPress sticks;
    std::optional<GripPanel> panel;
    // From the panel's closing until what closed it is let go.
    bool letting_go{};
    bool shown{};
};

} // namespace Core::Vr
