// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include "core/libraries/np/np_signaling/handshake_timer.h"

using Libraries::Np::NpSignaling::HandshakeTimer;
using Step = HandshakeTimer::Step;

TEST(HandshakeTimer, GivesUpHalfAMinuteAfterItStartedHoweverManyPacketsLeft) {
    HandshakeTimer timer;
    int sent = 0;
    s64 now = 1'000'000;
    const s64 start = now;
    for (;; now += 5'000) { // the runtime thread's period
        const Step step = timer.Next(now);
        if (step == Step::GiveUp) {
            break;
        }
        sent += step == Step::Send;
        ASSERT_LT(now, start + 60'000'000);
    }
    EXPECT_EQ(now - start, HandshakeTimer::kGiveUpUs);
    EXPECT_EQ(sent, 60);
}

TEST(HandshakeTimer, AnAnswerToThePeerPutsOffTheNextPacketButNotTheEnd) {
    HandshakeTimer timer;
    EXPECT_EQ(timer.Next(1), Step::Send);
    timer.Sent(400'000);
    EXPECT_EQ(timer.Next(600'000), Step::Wait);
    EXPECT_EQ(timer.Next(900'000), Step::Send);
    timer.Sent(29'900'000);
    EXPECT_EQ(timer.Next(30'000'001), Step::GiveUp);
}

TEST(HandshakeTimer, GoesOnMoreSlowlyAfterItFailed) {
    HandshakeTimer timer;
    timer.Next(1);
    EXPECT_EQ(timer.Next(30'000'001), Step::GiveUp);
    int sent = 0;
    for (s64 now = 30'005'000; now <= 60'000'000; now += 5'000) {
        const Step step = timer.Next(now);
        ASSERT_NE(step, Step::GiveUp);
        sent += step == Step::Send;
    }
    EXPECT_EQ(sent, 10);
}

TEST(HandshakeTimer, StartsAfreshWhenReset) {
    HandshakeTimer timer;
    timer.Next(1);
    timer.Reset();
    EXPECT_EQ(timer.Next(40'000'000), Step::Send);
    EXPECT_EQ(timer.Next(69'000'000), Step::Send);
    EXPECT_EQ(timer.Next(70'000'000), Step::GiveUp);
}
