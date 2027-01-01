// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <deque>
#include <mutex>

#include "common/logging/log.h"
#include "imgui/invite_xr_input.h"

namespace ImGui::InviteXrInput {

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto ActiveFor = std::chrono::seconds{1};

std::mutex g_mutex;
Gesture g_gesture;
bool g_answerable = false;
bool g_recallable = false;
Button g_opener = A;
Clock::time_point g_last_update{};
std::deque<Event> g_events;

const char* Name(Event event) {
    switch (event) {
    case Event::Accept:
        return "accepted";
    case Event::Decline:
        return "declined";
    case Event::Recall:
        return "the newest unanswered one is brought back";
    default:
        return "";
    }
}

} // namespace

Gesture::Out Update(Gesture::In in) {
    std::scoped_lock lock{g_mutex};
    const auto now = Clock::now();
    g_last_update = now;
    g_opener = in.menu_opens ? Menu : in.left_gun ? X : A;
    const bool was = g_gesture.Focused();
    in.answerable = g_answerable;
    in.recallable = g_recallable;
    in.now = std::chrono::duration<double>(now.time_since_epoch()).count();
    const auto out = g_gesture.Update(in);
    if (g_gesture.Focused() != was) {
        LOG_INFO(ImGui, "Invitation, headset controllers: the banner is {}",
                 was           ? "let go"
                 : in.left_gun ? "focused (X accepts, Y declines)"
                               : "focused (A accepts, B declines)");
    }
    if (out.event != Event::None) {
        LOG_INFO(ImGui, "Invitation, headset controllers: {}", Name(out.event));
        if (g_events.size() < 8) {
            g_events.push_back(out.event);
        }
    }
    return out;
}

void Publish(bool answerable, bool recallable) {
    std::scoped_lock lock{g_mutex};
    g_answerable = answerable;
    g_recallable = recallable;
}

Event Take() {
    std::scoped_lock lock{g_mutex};
    if (g_events.empty()) {
        return Event::None;
    }
    const Event event = g_events.front();
    g_events.pop_front();
    return event;
}

bool Focused() {
    std::scoped_lock lock{g_mutex};
    return g_gesture.Focused();
}

void Focus() {
    std::scoped_lock lock{g_mutex};
    if (!g_gesture.Focused()) {
        g_gesture.Ask();
        LOG_INFO(ImGui, "Invitation, headset controllers: the banner is focused (A, B)");
    }
}

void Unfocus() {
    std::scoped_lock lock{g_mutex};
    if (g_gesture.Focused()) {
        g_gesture.Unfocus();
        LOG_INFO(ImGui, "Invitation, headset controllers: the banner is let go");
    }
}

bool Active() {
    std::scoped_lock lock{g_mutex};
    return g_last_update != Clock::time_point{} && Clock::now() - g_last_update < ActiveFor;
}

Button Opener() {
    std::scoped_lock lock{g_mutex};
    return g_opener;
}

} // namespace ImGui::InviteXrInput
