// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"
#include "imgui/invite_gesture.h"

namespace ImGui::InviteXrInput {

// Answering an invitation with the headset's controllers. The OpenXR host decides on its own
// thread, as each press comes in, whether the game sees it, from what the prompt layer last
// published; the prompt layer then takes the outcome on the present thread.

// XrHost thread, on each read of the controllers while they play: what is held and what the gun
// hand's lower button does in the game (the invitations and the time are filled in here). Returns
// what the game must not be given, and what it is to be given though let go.
Gesture::Out Update(Gesture::In in);

// Present thread, every frame the prompt layer draws. `answerable`: a banner offers an
// invitation that can still be answered. `recallable`: none is on show, but one is waiting.
void Publish(bool answerable, bool recallable);
Event Take();
bool Focused();
void Focus();
void Unfocus();
// The headset's controllers were read as the game's pad within the last second.
bool Active();
// What opened the invitation when they were: A, X with the gun in the left hand, or Menu alone.
Button Opener();

} // namespace ImGui::InviteXrInput
