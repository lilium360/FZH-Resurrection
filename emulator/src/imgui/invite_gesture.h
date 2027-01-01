// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

namespace ImGui::InviteXrInput {

enum Button : u32 {
    Menu = 1u << 0,
    A = 1u << 1,
    B = 1u << 2,
    X = 1u << 3,
    Y = 1u << 4,
};

enum class Event { None, Accept, Decline, Recall };

/// How the headset's controllers open and answer an invitation: the lower button of the gun hand
/// (A, X for a left one) held for half a second. Open, the lower button accepts and the upper one
/// declines. Menu is the game's pause and opens nothing, but for a title whose buttons are not known
/// (`menu_opens`). Pure: what is held goes in, what the game must not see comes out.
class Gesture {
public:
    static constexpr double HoldFor = 0.5;
    static constexpr double DoublePress = 0.4;
    /// How long the game sees a press it is only given once let go.
    static constexpr double TapFor = 0.12;

    struct In {
        u32 held{};
        bool left_gun{};
        /// A banner offers an invitation that can still be answered.
        bool answerable{};
        /// None is on show, but one is waiting.
        bool recallable{};
        /// The lower button does something in the game now: the game has it as it is pressed, and
        /// held it opens an invitation only if nothing was taken with it (`takes`, a count).
        bool shared{};
        u64 takes{};
        /// It cannot be told what the button does in the game: held, it opens nothing.
        bool unknown{};
        /// Menu opens an invitation, and pressed twice brings the last one back.
        bool menu_opens{};
        double now{};
    };
    struct Out {
        /// Held since a press the game was not given, until let go, so that it never sees half of
        /// one.
        u32 withheld{};
        /// Pressed for the game, though no longer held.
        u32 tapped{};
        Event event{Event::None};
    };

    Out Update(const In& in) {
        Out out;
        const u32 lower = in.left_gun ? X : A;
        const u32 pressed = in.held & ~held;
        held = in.held;
        withheld &= held;
        const bool offered = in.answerable || in.recallable;

        if (in.menu_opens && (pressed & Menu) != 0) {
            if (in.answerable) {
                focus = focus == Focus::None ? Focus::Invitation : Focus::None;
                withheld |= Menu;
            } else if (in.recallable && in.now - menu_to_game < DoublePress) {
                focus = Focus::Invitation;
                withheld |= Menu;
                menu_to_game = Never;
                out.event = Event::Recall;
            } else {
                menu_to_game = in.now;
            }
        }

        if (focus != Focus::None) {
            pending = false;
            // The game's own questions (Focus()) say A and B, whichever hand has the gun.
            const u32 yes = focus == Focus::Question ? u32{A} : lower;
            const u32 no = focus == Focus::Question ? u32{B} : in.left_gun ? u32{Y} : u32{B};
            if ((pressed & (yes | no)) != 0) {
                out.event = (pressed & yes) != 0 ? Event::Accept : Event::Decline;
                focus = Focus::None;
                withheld |= pressed & (yes | no);
            }
        } else if (pending) {
            if (!offered || in.unknown || in.takes != takes_at) {
                pending = false;
                withheld &= ~lower;
            } else if ((held & lower) == 0) {
                pending = false;
                if (!shared) {
                    tap = lower;
                    tap_until = in.now + TapFor;
                }
            } else if (in.now - since >= HoldFor) {
                pending = false;
                withheld |= lower;
                focus = Focus::Invitation;
                if (!in.answerable) {
                    out.event = Event::Recall;
                }
            }
        } else if ((pressed & lower) != 0 && offered && !in.unknown) {
            pending = true;
            shared = in.shared;
            since = in.now;
            takes_at = in.takes;
            if (!shared) {
                withheld |= lower;
            }
        }
        out.withheld = withheld;
        out.tapped = in.now < tap_until ? tap : 0;
        return out;
    }

    bool Focused() const {
        return focus != Focus::None;
    }
    /// A question of the game is on the banner, to be answered at once.
    void Ask() {
        if (focus == Focus::None) {
            focus = Focus::Question;
        }
    }
    void Unfocus() {
        focus = Focus::None;
    }

private:
    static constexpr double Never = -1e9;
    enum class Focus { None, Invitation, Question };

    u32 held{};
    u32 withheld{};
    Focus focus{Focus::None};
    bool pending{};
    bool shared{};
    double since{};
    u64 takes_at{};
    double menu_to_game{Never};
    u32 tap{};
    double tap_until{Never};
};

} // namespace ImGui::InviteXrInput
