// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>
#include "shadnet/outbox.h"

using ShadNet::Outbox;
using ShadNet::ResumeDelay;
using Packets = std::vector<std::vector<u8>>;

TEST(Outbox, SendsEachRequestOnce) {
    Outbox box;
    EXPECT_FALSE(box.HasUnsent());
    box.Add(1, {10});
    box.Add(2, {20});
    EXPECT_TRUE(box.HasUnsent());
    EXPECT_EQ(box.TakeUnsent(), (Packets{{10}, {20}}));
    EXPECT_FALSE(box.HasUnsent());
    EXPECT_TRUE(box.TakeUnsent().empty());
    box.Add(3, {30});
    EXPECT_EQ(box.TakeUnsent(), (Packets{{30}}));
}

TEST(Outbox, SendsAgainWhatHasNoReply) {
    Outbox box;
    for (u8 id = 1; id <= 4; ++id) {
        box.Add(id, {id});
    }
    box.TakeUnsent();
    box.Answered(2);
    box.Answered(9); // never asked
    box.Add(5, {5});
    box.SendAgain();
    EXPECT_EQ(box.Waiting(), 4);
    EXPECT_EQ(box.TakeUnsent(), (Packets{{1}, {3}, {4}, {5}}));
    for (const u64 id : {1, 3, 4, 5}) {
        box.Answered(id);
    }
    box.SendAgain();
    EXPECT_FALSE(box.HasUnsent());
}

TEST(Outbox, KeepsTheOrderOfRequestsAddedOutOfOrder) {
    Outbox box;
    box.Add(2, {2}); // two threads took their numbers and then added them the other way round
    box.Add(1, {1});
    EXPECT_EQ(box.TakeUnsent(), (Packets{{1}, {2}}));
}

TEST(Outbox, AnAnswerBeforeTheSendingCounts) {
    Outbox box;
    box.Add(1, {1});
    box.Answered(1);
    EXPECT_FALSE(box.HasUnsent());
}

TEST(ResumeDelay, FirstAtOnceThenUpToTwoSeconds) {
    using std::chrono::milliseconds;
    EXPECT_EQ(ResumeDelay(0), milliseconds{0});
    EXPECT_EQ(ResumeDelay(1), milliseconds{250});
    EXPECT_EQ(ResumeDelay(2), milliseconds{500});
    EXPECT_EQ(ResumeDelay(4), milliseconds{2000});
    EXPECT_EQ(ResumeDelay(50), milliseconds{2000});
}
