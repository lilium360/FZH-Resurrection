// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <vector>

#include "common/types.h"
#include "imgui/invite_gesture.h"

namespace ImGui::InviteBanner {

// The small panel that announces an incoming invitation: drawn on the desktop window through
// ImGui, and for the headset into a pixel buffer that the OpenXR host shows as a quad layer of
// its own. It only shows; InvitationPrompt decides what is shown and handles the answers.

enum class Answer { None, Accept, Decline };
// Invitation: `online_id` invited the player. Offer: `online_id` is offered to the player as the
// friend to invite (Accept invites, Decline moves on to the next). Message: a message dialog of
// the game (ShowMessage). Picker: the friends to invite, several at once (ShowPicker).
// Calibration: how the gun sits in the hand (ShowCalibration).
enum class Kind { Invitation, Offer, Message, Picker, Calibration };

// Shows the invitation `key` from `online_id`. `announce`: a new invitation, with the chime (not
// one the player brought back).
void Show(const std::string& key, const std::string& online_id, bool announce,
          Kind kind = Kind::Invitation);

struct Message {
    // Wrapped on the panel, and shortened when even the smallest size cannot hold it.
    std::string text;
    // The choice of Accept (A, Cross) and of Decline (B, Circle); empty where there is none.
    std::string accept_label;
    std::string decline_label;
    // 0..1 along the line at the bottom; below zero, no line.
    float progress = -1.0f;
    // News that nobody has to answer: at the top of the window, not in its middle.
    bool passing = false;
    // The window's picture names Enter and Esc, for who sits at the PC. The headset's names the
    // buttons of what the player holds.
    bool keys_on_window = false;
    bool operator==(const Message&) const = default;
};
// Shows the message `key`: it has no countdown and stays until Leave() or another Show.
void ShowMessage(const std::string& key, const Message& message);
// New text, choices or progress for the message on show.
void UpdateMessage(const Message& message);
// Replaces the hints with the outcome of the answer for a moment, then leaves.
void ShowResult(Answer answer);
void Leave();
void SetFocused(bool focused);
// The hints name the headset controllers' buttons rather than the gamepad's; `opener` is the one
// that opens an invitation (InviteXrInput::Opener).
void SetXrHints(bool xr, InviteXrInput::Button opener = InviteXrInput::A);
// The invitation whose answer hints are on show; empty while there is none.
std::string OfferedKey();
bool IsActive();

// The game's invitation dialog in the headset: a list of the player's friends, each with a
// check mark, a highlighted row that moves up and down, and a Send row pinned below the list.
struct Picker {
    struct Friend {
        std::string online_id;
        bool online = false;
        bool checked = false;
        bool operator==(const Friend&) const = default;
    };
    std::vector<Friend> friends;
    // 0..friends.size()-1 a friend, friends.size() the Send row.
    std::size_t highlight = 0;
    // The first friend in view.
    std::size_t top = 0;
    // How many may be checked (the game's limit for this dialog).
    std::size_t limit = 1;
    bool operator==(const Picker&) const = default;
};
// Friends in view at once; the list scrolls past them.
constexpr std::size_t PickerRows = 5;
// Shows the picker `key`, focused, with no countdown, until Leave() or another Show.
void ShowPicker(const std::string& key, const Picker& picker);
void UpdatePicker(const Picker& picker);

// The calibration of the gun in the headset: lines with a value each and where it stands between its
// limits, and choices below them. It only shows; Core::Vr::GripPanel is what it shows.
struct Calibration {
    struct Line {
        std::string label;
        std::string value;
        float at = 0.0f;       // 0..1
        float standard = 0.0f; // the mark on the line
        bool operator==(const Line&) const = default;
    };
    std::string title;
    std::string hint;
    std::vector<Line> lines;
    std::vector<std::string> choices;
    // A line, or lines.size() and up a choice.
    std::size_t highlight = 0;
    bool operator==(const Calibration&) const = default;
};
// Shows the calibration `key`, focused, with no countdown, until Leave() or another Show.
void ShowCalibration(const std::string& key, const Calibration& calibration);
void UpdateCalibration(const Calibration& calibration);

// For the ImGui thread: draws on the desktop window, and reports a click on an answer hint.
// On the picker, a click on a row is reported in `row` instead (the friend's index, or the
// number of friends for the Send row; -1 for none).
Answer DrawDesktop(int* row = nullptr);

// For the headset's frame thread. The picture is QuadWidth wide and as tall as the panel on show,
// at most QuadHeight (the picker's tallest).
constexpr u32 QuadWidth = 960;
constexpr u32 QuadHeight = 504;
// False while nothing is shown. Otherwise `lift` is how far the panel is above its place, in
// panel heights, `rows` how many of the picture's rows the panel fills, from the top, and when
// the state differs from `key` the banner is written to `pixels` (QuadWidth x QuadHeight, sRGB,
// alpha premultiplied in linear light, RGBA or BGRA) and `key` is updated. `fresh`: `pixels`
// holds nothing written before. `kind`: what is on show, which decides where it is placed.
bool ComposeQuad(u8* pixels, bool bgra, bool fresh, u64& key, float& lift, u32& rows, Kind& kind);

} // namespace ImGui::InviteBanner
