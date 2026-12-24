// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include <fmt/format.h>

#include "common/logging/log.h"
#include "core/vr/grip_tuner.h"
#include "imgui/invitation_prompt_layer.h"

namespace Core::Vr {

namespace {

constexpr const char* OpeningText = "Opening aim calibration...";
constexpr const char* SavedText = "Calibration saved.";
constexpr const char* NotSavedText =
    "Applied, but it could not be saved to disk. It will reset when the game closes.";
constexpr const char* TitleText = "Aim calibration";
constexpr const char* HintText =
    "Left stick picks a line and changes it. A to choose, B to go back.";
constexpr std::array<const char*, GripPanel::Lines> Labels{"Right",   "Up",         "Forward",
                                                           "Tilt up", "Turn right", "Roll"};

} // namespace

void GripTuner::Start(const PadGrip& now) {
    grip = now;
    const char* name = std::getenv("SHADPS4_XR_GRIP_FILE");
    file = name != nullptr ? name : "";
}

void GripTuner::Follow(double now) {
    if (panel || file.empty() || now - looked < 0.5) {
        return;
    }
    looked = now;
    std::FILE* in = std::fopen(file.c_str(), "rb");
    if (in == nullptr) {
        return;
    }
    char text[128]{};
    const size_t size = std::fread(text, 1, sizeof(text) - 1, in);
    std::fclose(in);
    const auto read = PadGrip::Parse(std::string{text, size});
    // (The launcher's variables may hold more decimals than the file.)
    if (read && !(*read == grip.Rounded())) {
        grip = *read;
        LOG_INFO(Core_Vr, "The gun sits in the hand anew: {}",
                 std::string_view{text, size - 1});
    }
}

bool GripTuner::WriteFile() const {
    if (file.empty()) {
        return false;
    }
    // In place: the launcher may have it open.
    std::FILE* out = std::fopen(file.c_str(), "wb");
    if (out == nullptr) {
        return false;
    }
    const std::string line = grip.Line();
    const bool written = std::fwrite(line.data(), 1, line.size(), out) == line.size();
    return std::fclose(out) == 0 && written;
}

GripTuner::Output GripTuner::Update(double now, const Controls& in) {
    namespace Prompt = ImGui::InvitationPrompt;
    Output out;
    const bool chosen = in.a || in.b || in.menu;
    letting_go = letting_go && chosen;
    if (!panel) {
        switch (sticks.Update(now, in.left_click, in.right_click)) {
        case StickPress::Event::Reset:
            out.reset_view = true;
            break;
        case StickPress::Event::Open:
            panel.emplace(grip);
            LOG_INFO(Core_Vr, "Both sticks held in: the calibration of the gun opens");
            break;
        case StickPress::Event::None:
            break;
        }
    } else {
        sticks.Update(now, in.left_click, in.right_click);
        auto outcome = GripPanel::Outcome::Open;
        if (sticks.Taken() || !Prompt::CalibrationOnShow()) {
            // The clicks that opened it are still held, or a message of the game is over it.
            panel->Ignore();
        } else {
            const bool left = std::hypot(in.left_x, in.left_y) >= std::hypot(in.right_x, in.right_y);
            outcome = panel->Update(now, {left ? in.left_x : in.right_x,
                                          left ? in.left_y : in.right_y, in.a, in.b || in.menu});
        }
        if (outcome != GripPanel::Outcome::Open) {
            const bool saved = outcome == GripPanel::Outcome::Saved;
            grip = panel->Grip();
            panel.reset();
            letting_go = true;
            if (saved) {
                const bool written = WriteFile();
                LOG_INFO(Core_Vr, "The gun sits in the hand anew, from the headset ({}): {}",
                         written ? "saved" : "not saved", grip.Line());
                Prompt::ShowNotice(written ? SavedText : NotSavedText, written ? 2.5 : 8.0);
            } else {
                LOG_INFO(Core_Vr, "The calibration of the gun closes as it was");
            }
        }
    }
    out.takes_clicks = sticks.Taken();
    out.takes_controls = panel.has_value() || letting_go;

    if (panel) {
        Show();
        shown = true;
    } else if (const auto progress = sticks.Progress(now)) {
        Prompt::PresentCalibration({.opening_text = OpeningText, .opening = *progress});
        shown = true;
    } else if (shown) {
        Prompt::EndCalibration();
        shown = false;
    }
    return out;
}

void GripTuner::LetGo() {
    sticks.Reset();
    letting_go = false;
    if (panel) {
        panel->Ignore();
    } else if (shown) {
        ImGui::InvitationPrompt::EndCalibration();
        shown = false;
    }
}

void GripTuner::Cancel() {
    panel.reset();
    LetGo();
}

void GripTuner::Show() const {
    ImGui::InviteBanner::Calibration view;
    view.title = TitleText;
    view.hint = HintText;
    view.choices = {"Save", "Default", "Back"};
    view.highlight = panel->Place();
    const PadGrip& now = panel->Grip();
    for (std::size_t i = 0; i < GripPanel::Lines; ++i) {
        const float value = now.*GripPanel::Values[i].value;
        view.lines.push_back({.label = Labels[i],
                              .value = i < 3 ? fmt::format("{:.0f} mm", value * 1000.0f + 0.0f)
                                             : fmt::format("{:.1f} \xc2\xb0", value),
                              .at = GripPanel::Along(now, i),
                              .standard = GripPanel::Along(GripPanel::Standard, i)});
    }
    ImGui::InvitationPrompt::PresentCalibration({.panel = std::move(view)});
}

} // namespace Core::Vr
