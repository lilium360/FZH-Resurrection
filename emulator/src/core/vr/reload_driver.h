// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <optional>

#include "core/vr/front_pull.h"
#include "core/vr/gun_touch.h"
#include "core/vr/manual_reload.h"
#include "core/vr/pump_gesture.h"
#include "core/vr/rack_gesture.h"
#include "core/vr/vr_runtime.h"

namespace Core::Vr {

/// The full VR mode's reload by hand, between the hands and the game: the magazine out, a fresh one
/// from the pouch and in (ManualReload), the charging handle or slide (RackGesture), and what each
/// step tells the game (Libraries::Move's magazine events) and the player (a tick in a hand, a
/// sound). Fed once a frame, in a match with the mode's controls, by whatever tracks the hands.
class ReloadDriver {
public:
    struct Frame {
        double seconds{};
        /// Counts the player's characters (a new one starts loaded, with empty hands).
        unsigned life{};
        /// The gun is in the gun hand (phase 2's GunHold): reloading waits while it hangs.
        bool gun_held{};
        /// The gun hand's controller and the free hand, where seen.
        std::optional<Pose> gun_hand;
        /// How the gun is turned as the game is told it (-Z the muzzle, +Y its top).
        std::optional<Quat> gun_turn;
        std::optional<Vec3> other_hand;
        /// The free hand as the game draws it, a little off the controller.
        std::optional<Vec3> other_drawn;
        /// The free hand's grip, 0 to 1 (0 when the squeeze is the controls' own).
        float other_grip{};
        std::optional<Vec3> head;
        /// The base of the neck, as the places on the body hang from it.
        std::optional<Vec3> neck;
        /// The magazine release (B for a right gun hand, Y for a left one) is held.
        bool release{};
        /// What the free hand's palm touches of the gun, if its shape is known.
        std::optional<FullVr::Piece> piece;
        /// The gun may be racked though it waits for nothing (never while it fires).
        bool can_rack{};
        /// It is a revolver; a round is missing from it and there are more.
        bool revolver{};
        bool wants_rounds{};
        /// How far the free hand's palm is from its cylinder swung out, metres.
        std::optional<float> to_cylinder;
        /// The free hand holds the gun by its pump.
        bool on_pump{};
        /// It holds the gun by a handguard that has the handle within it (see FrontPull).
        bool on_handle_front{};
        /// The free hand is right by the gun.
        bool near_gun{};
        /// The free arm holds the free hand on the gun's front grip.
        bool on_front_grip{};
        /// Where the spare magazines (a pump shotgun's shells) hang at the free hand's hip.
        std::optional<Vec3> pouch;
    };

    struct Pulse {
        bool gun_hand{};
        float amplitude{};
        long long nanoseconds{};
    };

    struct Output {
        /// The title's reload button is to be pressed this frame.
        bool press_reload{};
        std::array<Pulse, 4> pulses{};
        int pulse_count{};
    };

    explicit ReloadDriver(const ManualReload::Settings& settings) : reload{settings} {}

    /// Before the controls take the free hand's squeeze: whether it is the reload's this frame (a
    /// magazine in the hand or to be taken where the hand is, or the hand at the handle while a
    /// rack is wanted).
    bool FreeHandBusy(const Frame& frame) const;
    /// It is, but only for ammunition the hand could take where it is, and the hand is held out as
    /// to something of the game's: that comes first.
    bool FreeHandAsksFirst(const Frame& frame) const;
    /// The free hand has a magazine in it, or is at the handle while a rack is wanted: it takes
    /// nothing else. (With the magazine only out of the gun, equipment can still be taken.)
    bool FreeHandCommitted(const Frame& frame) const;
    /// A revolver's cylinder is out: it does not fire.
    bool CylinderOpen() const {
        return cylinder_open;
    }
    /// The magazine is in the gun, to be pulled out.
    bool MagazineIn() const {
        return reload.GetStage() == ManualReload::Stage::Loaded && !reload.HoldingPulled();
    }
    /// The magazine is out and none is in the hand: a squeeze may be for a fresh one.
    bool WantsMagazine() const {
        return reload.GetStage() == ManualReload::Stage::Empty && !reload.HoldingPulled();
    }
    bool AtAmmunition(const Vec3& hand, const Vec3& head) const {
        return reload.TakesFreshAt(hand, head);
    }
    void SetChestTaken(bool taken) {
        reload.SetChestTaken(taken);
    }

    Output Update(const Frame& frame);

private:
    void Buzz(Output& out, bool gun_hand, float amplitude, long long nanoseconds) const;
    /// Where the handle is on the gun in the hand and which way it is pulled, in the gun hand's
    /// frame: learnt from the game's model while a rack is wanted, else the guess.
    void PlaceHandle(const Frame& frame);
    std::optional<Vec3> InGunFrame(const Frame& frame, const Vec3& point) const;
    /// A squeeze of the free hand takes the handle.
    bool AtHandle(const Frame& frame) const;
    /// The handle, slide or pump has come all the way back, or gone home.
    void HandleBack(Output& out, bool wanted, float pull) const;
    void HandleHome(Output& out) const;
    /// The gun in the hand takes shells and has room, and the free hand is at the pouch.
    bool ShellAtPouch(const Frame& frame) const;

    bool cylinder_open{};
    /// When the last fresh magazine went in, until the gun is ready.
    std::optional<double> loaded_at;
    ManualReload reload;
    RackGesture rack;
    PumpGesture pump;
    PumpRail pump_rail;
    /// The furthest back it went in this hold, for the log.
    float pump_most{-1.0f};
    FrontPull front_pull;
    unsigned life{};
    bool life_known{};
    bool release_was{};
    bool squeeze_was{};
    bool fresh_press{};
    bool was_pressing{};
    bool held_dropped{true};
    ManualReload::Stage last_stage{ManualReload::Stage::Loaded};
    ManualReload::Stage logged_stage{ManualReload::Stage::Loaded};
    bool wanted_was{};
    bool rack_squeeze{};
    bool at_pouch_was{};
    /// Per gun (its place in the character's weapons): the handle learnt from the game.
    struct Learnt {
        Vec3 at{};
        Vec3 back{0.0f, 0.0f, 1.0f};
        int samples{};
    };
    std::array<Learnt, 16> learnt{};
    std::optional<Vec3> gun_was;
    bool handle_from_game{};
};

} // namespace Core::Vr
