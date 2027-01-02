// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "common/types.h"
#include "imgui/invite_banner.h"

namespace ImGui::InvitationPrompt {

// Emulator-side stand-in for the PS4 system software UI ("ShellUI") invitation notification.
//
// ORBIS_SYSTEM_SERVICE_EVENT_SESSION_INVITATION fires only after the user
// "explicitly performs an action that joins from an invitation... using invitation dialog or the
// system software UI". Titles that don't open the invitation dialog (RECV) themselves rely
// entirely on the system software UI, which doesn't exist in the emulator. This layer fills that
// role: NpHandler queues a prompt when a sessionInvitation push arrives, the user Accepts or
// Declines here, and Accept routes through NpHandler::AcceptSessionInvitation - the same path the
// RECV dialog uses - which posts the join event and consumes the invite server-side.

// Queue an accept/decline prompt for a received session invitation. Thread-safe; deduplicates on
// invitation_id (a re-pushed invite replaces the older prompt).
void Push(s32 user_id, std::string invitation_id, std::string session_id, std::string from_npid);

// Drop a queued prompt (e.g. the invite was consumed through the RECV dialog instead).
// Thread-safe,no-op if not present.
void Dismiss(const std::string& invitation_id);

// The friend picker of the game's invitation dialog, for a player in the headset, who cannot see
// the dialog: the banner, grown into a list, shows the friends (online first), each with a check
// mark, focused at once. Up and down (stick or D-pad) move the highlight, A (Cross) checks or
// unchecks the friend highlighted, up to `limit`, or on the Send row below the list sends to all
// those checked; B (Circle), Menu (headset) or Escape closes without sending.
struct FriendOffer {
    enum class Outcome { Pending, Chosen, Cancelled };
    std::atomic<Outcome> outcome{Outcome::Pending};
    std::vector<std::string> chosen;
};
struct OfferedFriend {
    std::string online_id;
    bool online = false;
};
void OfferFriends(std::vector<OfferedFriend> friends, std::size_t limit,
                  std::shared_ptr<FriendOffer> offer);
// Ends an offer that is still on show without an outcome (the dialog closed meanwhile).
void WithdrawOffer(const std::shared_ptr<FriendOffer>& offer);

// A message dialog of the game, for a player in the headset, who cannot see the window's: the
// banner shows it, focused at once, until it closes. It is modal for the game, so it takes the
// banner over: an invitation on show gives way and is announced again afterwards, those that
// arrive meanwhile wait. A (Cross on a gamepad) chooses `accept_label`, B (Circle)
// `decline_label`, where there is one. `id` names the dialog (never 0); called again while it
// lasts, the text, choices and progress are updated. Registers the layer.
void PresentMessage(u64 id, const ImGui::InviteBanner::Message& message);
// The player's answer to the message `id`, given once; None while there is none.
ImGui::InviteBanner::Answer TakeMessageAnswer(u64 id);
// The message `id` closed, answered or not: it leaves the banner. Thread-safe.
void EndMessage(u64 id);

// The player is asked whether to quit, before anything else on the banner and in place of a dialog
// of the game. In the headset A (Cross on a gamepad) quits and B (Circle) does not, once the
// question has been there for a moment: a press meant for the game must not end it. On the window
// Enter, Esc or a click. Left alone for a while it goes. Registers the layer. Thread-safe.
void AskToQuit(std::string text);
bool AsksToQuit();

// News for the player, in the headset and on the window for a while, when nothing else is on show.
// The game keeps its buttons. Registers the layer. Thread-safe.
void ShowNotice(std::string text, double seconds = 12.0);
// That news no longer counts: it leaves, or is not shown at all. Thread-safe.
void EndNotice(std::string_view text);

// The calibration of the gun in the headset (Core::Vr::GripTuner), given anew on every change: that
// it is about to open, with how far that is, and then the panel. An invitation on show gives way
// and is announced again afterwards; a message dialog of the game goes over it. Registers the
// layer. Thread-safe.
struct Calibration {
    std::string opening_text;
    float opening = -1.0f; // 0..1; below zero, the panel
    ImGui::InviteBanner::Calibration panel;
};
void PresentCalibration(Calibration calibration);
void EndCalibration();
// The panel is what the player has in front of them.
bool CalibrationOnShow();

// Add/remove the overlay layer. Call Register() once after ImGui init and Unregister() on
// teardown.
void Register();
void Unregister();
// Register() already at startup when SHADPS4_DBG_INVITE_FAKE asks for test invitations, which
// need no server.
void RegisterForFakeInvites();

} // namespace ImGui::InvitationPrompt
