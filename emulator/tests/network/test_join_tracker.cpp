// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include "core/libraries/np/np_matching2/join_tracker.h"

using Libraries::Np::NpMatching2::JoinTracker;
using namespace std::chrono_literals;

namespace {

const auto T = JoinTracker::Clock::now();

JoinTracker::Link LinkAt(std::chrono::milliseconds opened, std::chrono::milliseconds last) {
    return {.opened = T + opened, .first_received = T + opened + 70ms, .last_received = T + last};
}

} // namespace

TEST(JoinTracker, AJoinStillConnectedAfterHalfAMinuteHeld) {
    JoinTracker t;
    t.Requested(T);
    t.Answered(2, 0, T + 100ms);
    auto first = LinkAt(2000ms, 2300ms);
    t.Observe(first, T + 2300ms);
    first.closed = T + 2340ms; // the game always opens it twice
    first.closed_by = "us";
    t.Observe(first, T + 2350ms);
    t.Observe(LinkAt(2400ms, 30s), T + 30s);
    EXPECT_FALSE(t.Next());
    t.Observe(LinkAt(2400ms, 30s), T + 30s + 100ms);
    const auto o = t.Next();
    ASSERT_TRUE(o);
    EXPECT_EQ(o->result, "ok");
    EXPECT_EQ(o->connections, 2u);
    EXPECT_EQ(o->room_ms, 100u);
    EXPECT_EQ(o->connected_ms, 2470u);
    EXPECT_FALSE(t.Active());
}

TEST(JoinTracker, AConnectionLostTellsWhoClosedIt) {
    JoinTracker t;
    t.Requested(T);
    t.Answered(2, 0, T + 100ms);
    auto link = LinkAt(1000ms, 3000ms);
    link.closed = T + 3000ms;
    link.closed_by = "peer";
    t.Observe(link, T + 3100ms);
    t.Left(9, "room_destroyed", T + 3200ms); // another room
    t.Left(2, "left", T + 3300ms);
    t.Observe(link, T + 4s);
    EXPECT_FALSE(t.Next());
    t.MessageShown();
    t.Observe(link, T + 8300ms);
    const auto o = t.Next();
    ASSERT_TRUE(o);
    EXPECT_EQ(o->result, "failed");
    EXPECT_EQ(o->closed_by, "peer");
    EXPECT_EQ(o->cause, "left");
    EXPECT_EQ(o->lasted_ms, 1930u);
    EXPECT_TRUE(o->message);
}

TEST(JoinTracker, LeavingAWorkingConnectionIsNotAFailure) {
    JoinTracker t;
    const auto leave = [&](bool message) {
        t.Requested(T);
        t.Answered(2, 0, T);
        auto link = LinkAt(1s, 9s);
        t.Observe(link, T + 9s);
        link.closed = T + 9s;
        link.closed_by = "us";
        t.Observe(link, T + 9s);
        t.Left(2, "left", T + 9s);
        if (message) {
            t.MessageShown();
        }
        t.Observe(link, T + 14s);
        return t.Next()->result;
    };
    EXPECT_EQ(leave(false), "left");
    EXPECT_EQ(leave(true), "failed"); // the game gave up and said so
}

TEST(JoinTracker, AConnectionGoneQuietDidNotHold) {
    JoinTracker t;
    t.Requested(T);
    t.Answered(2, 0, T);
    t.Observe(LinkAt(1s, 10s), T + 30s);
    EXPECT_EQ(t.Next()->result, "failed");
}

TEST(JoinTracker, NoConnectionAndNoAnswerAreToldApart) {
    JoinTracker t;
    t.Requested(T);
    t.Answered(2, 0, T);
    // One from before the join is not this join's.
    t.Observe(LinkAt(-5s, 30s), T + 30s);
    EXPECT_EQ(t.Next()->result, "no_connection");

    t.Requested(T);
    t.Answered(2, 0, T);
    t.Observe(JoinTracker::Link{.opened = T + 1s}, T + 30s);
    EXPECT_EQ(t.Next()->result, "unanswered");
}

TEST(JoinTracker, RefusalsAndNewJoinsEndTheOldOne) {
    JoinTracker t;
    t.Requested(T);
    t.Answered(0, 16, T + 50ms);
    auto o = t.Next();
    ASSERT_TRUE(o);
    EXPECT_EQ(o->result, "refused");
    EXPECT_EQ(o->cause, "error_16");

    t.Requested(T);
    t.Answered(2, 0, T + 50ms);
    t.Requested(T + 5s);
    o = t.Next();
    ASSERT_TRUE(o);
    EXPECT_EQ(o->cause, "superseded");
    EXPECT_TRUE(t.Active());
}
