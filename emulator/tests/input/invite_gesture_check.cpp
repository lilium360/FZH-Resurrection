// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of ImGui::InviteXrInput::Gesture. A plain program, as the other checks built with the
// emulator: it prints each failed check and exits with 1 if there was one.

#include <cstdio>
#include <vector>

#include "imgui/invite_gesture.h"

using namespace ImGui::InviteXrInput;

namespace {

int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                    \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

/// A player at 100 updates a second; what the game sees and what comes of the invitation.
struct Player {
    Gesture gesture;
    Gesture::In in;
    std::vector<Event> events;
    u32 seen{};
    u32 ever_seen{};

    void Hold(u32 buttons, double seconds) {
        in.held = buttons;
        for (int i = 0; i < static_cast<int>(seconds * 100.0 + 0.5); ++i) {
            in.now += 0.01;
            const auto out = gesture.Update(in);
            seen = (buttons & ~out.withheld) | out.tapped;
            ever_seen |= seen;
            if (out.event != Event::None) {
                events.push_back(out.event);
            }
        }
    }
};

void HeldItOpensThenAnswers() {
    for (const bool left : {false, true}) {
        const u32 lower = left ? X : A;
        const u32 upper = left ? Y : B;
        for (const bool accept : {true, false}) {
            Player p;
            p.in.left_gun = left;
            p.in.answerable = true;
            p.Hold(lower, 0.6);
            CHECK(p.gesture.Focused() && p.events.empty());
            // Still held it answers nothing, however long.
            p.Hold(lower, 3.0);
            p.Hold(0, 0.3);
            CHECK(p.gesture.Focused() && p.events.empty() && p.ever_seen == 0);
            p.Hold(accept ? lower : upper, 0.2);
            p.Hold(0, 0.3);
            CHECK(p.events == std::vector{accept ? Event::Accept : Event::Decline});
            // The magazine stays where it is.
            CHECK(!p.gesture.Focused() && p.ever_seen == 0);
        }
    }
}

void TheOtherHandAnswersNothing() {
    Player p;
    p.in.left_gun = true;
    p.in.answerable = true;
    p.Hold(A, 1.0);
    CHECK(!p.gesture.Focused() && p.seen == A);
    p.Hold(0, 0.1);
    p.Hold(X, 0.6);
    p.Hold(0, 0.1);
    p.Hold(A, 0.1);
    p.Hold(B, 0.1);
    CHECK(p.gesture.Focused() && p.events.empty());
}

void AShortPressIsTheGamesOnceLetGo() {
    Player p;
    p.in.answerable = true;
    p.Hold(A, 0.3);
    CHECK(p.ever_seen == 0);
    p.Hold(0, 0.05);
    CHECK(p.seen == A);
    p.Hold(0, 0.2);
    CHECK(p.seen == 0 && p.events.empty() && !p.gesture.Focused());
    // Without an invitation it is the game's as it is pressed.
    p.in.answerable = false;
    p.Hold(A, 0.01);
    CHECK(p.seen == A);
    p.Hold(A, 2.0);
    CHECK(p.seen == A && p.events.empty() && !p.gesture.Focused());
}

void AWaitingOneComesBack() {
    Player p;
    p.in.recallable = true;
    p.Hold(A, 0.6);
    CHECK(p.events == std::vector{Event::Recall} && p.gesture.Focused());
    p.in.recallable = false;
    p.in.answerable = true;
    p.Hold(0, 0.1);
    p.Hold(A, 0.1);
    CHECK((p.events == std::vector{Event::Recall, Event::Accept}));
}

void SomethingToUseGoesFirst() {
    // Where the button acts, the game has it at once; it took something: nothing opens.
    Player p;
    p.in.answerable = true;
    p.in.shared = true;
    p.Hold(A, 0.02);
    CHECK(p.seen == A);
    ++p.in.takes;
    p.Hold(A, 3.0);
    CHECK(p.seen == A && !p.gesture.Focused());
    p.Hold(0, 0.1);
    CHECK(p.seen == 0 && p.events.empty());
    // It took nothing: held, the invitation opens and the game has the button back.
    p.Hold(A, 0.4);
    CHECK(p.seen == A && !p.gesture.Focused());
    p.Hold(A, 0.2);
    CHECK(p.seen == 0 && p.gesture.Focused());
    p.Hold(0, 0.1);
    p.Hold(A, 0.1);
    CHECK(p.seen == 0 && p.events == std::vector{Event::Accept});
    // A short press is not given twice.
    Player q;
    q.in.answerable = true;
    q.in.shared = true;
    q.Hold(A, 0.1);
    q.Hold(0, 0.05);
    CHECK(q.seen == 0 && q.events.empty());
    // Not known what it does: it is the game's, and Menu opens where it may.
    q.in.unknown = true;
    q.Hold(A, 2.0);
    CHECK(q.seen == A && !q.gesture.Focused());
    q.Hold(Menu, 0.1);
    CHECK(q.seen == Menu && !q.gesture.Focused());
    q.Hold(0, 0.1);
    q.in.menu_opens = true;
    q.Hold(Menu, 0.1);
    CHECK(q.gesture.Focused());
}

void AnInvitationThatArrivesDuringAPressWaits() {
    Player p;
    p.Hold(A, 0.2);
    p.in.answerable = true;
    p.Hold(A, 2.0);
    CHECK(p.seen == A && !p.gesture.Focused());
    p.Hold(0, 0.1);
    // One that goes while the button is held gives it back.
    p.Hold(A, 0.2);
    p.in.answerable = false;
    p.Hold(A, 0.1);
    CHECK(p.seen == A && !p.gesture.Focused());
}

void MenuOnlyPauses() {
    for (const bool answerable : {true, false}) {
        Player p;
        p.in.answerable = answerable;
        p.in.recallable = !answerable;
        for (int press = 0; press < 3; ++press) {
            p.Hold(Menu, 0.1);
            CHECK(p.seen == Menu);
            p.Hold(0, 0.1);
        }
        p.Hold(Menu, 2.0);
        CHECK(p.seen == Menu && !p.gesture.Focused() && p.events.empty());
        // With the invitation open too it is the game's, and answers nothing.
        p.Hold(0, 0.1);
        p.Hold(A, 0.6);
        p.Hold(0, 0.1);
        CHECK(p.gesture.Focused());
        p.Hold(Menu, 0.1);
        CHECK(p.seen == Menu && p.gesture.Focused());
    }
}

void MenuOpensInOtherTitles() {
    Player p;
    p.in.menu_opens = true;
    p.in.answerable = true;
    p.Hold(Menu, 0.1);
    CHECK(p.gesture.Focused() && p.ever_seen == 0);
    p.Hold(0, 0.1);
    p.Hold(Menu, 0.1);
    CHECK(!p.gesture.Focused() && p.events.empty());
    p.Hold(0, 1.0);
    p.in.answerable = false;
    p.in.recallable = true;
    p.Hold(Menu, 0.1);
    CHECK(p.seen == Menu);
    p.Hold(0, 0.1);
    p.Hold(Menu, 0.1);
    CHECK(p.seen == 0 && p.gesture.Focused() && p.events == std::vector{Event::Recall});
}

void TheGamesQuestionsKeepAAndB() {
    for (const bool left : {false, true}) {
        Player p;
        p.in.left_gun = left;
        p.gesture.Ask();
        p.Hold(B, 0.1);
        CHECK(p.events == std::vector{Event::Decline} && p.seen == 0);
    }
}

} // namespace

int main() {
    HeldItOpensThenAnswers();
    TheOtherHandAnswersNothing();
    AShortPressIsTheGamesOnceLetGo();
    AWaitingOneComesBack();
    SomethingToUseGoesFirst();
    AnInvitationThatArrivesDuringAPressWaits();
    MenuOnlyPauses();
    MenuOpensInOtherTitles();
    TheGamesQuestionsKeepAAndB();
    if (failures == 0) {
        std::printf("invitation checks passed\n");
    }
    return failures != 0;
}
