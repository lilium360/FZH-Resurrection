// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <deque>
#include <map>
#include <vector>

#include <gtest/gtest.h>

#include "core/net/unreal_connection.h"

using namespace Core::Net::Unreal;
using namespace std::chrono_literals;

namespace {

// Datagrams of a real join, in the order they were exchanged.
const std::vector<u8> kChallenge{0xd4, 0x15, 0x04, 0x00, 0xb0, 0x6e, 0xe0, 0xc0, 0x40, 0x02, 0x00,
                                 0x00, 0x00, 0x0d, 0x8c, 0x0d, 0x0e, 0x11, 0xce, 0x0d, 0x0e, 0xc0};
const std::vector<u8> kHello{0x0e, 0x04, 0x13, 0x00, 0x00, 0x82, 0x81, 0x02, 0x00, 0x01,
                             0xec, 0x1f, 0x8e, 0x28, 0x00, 0x00, 0x00, 0x00, 0x03};
const std::vector<u8> kAcks{0x12, 0x84, 0xea, 0x0a, 0x80, 0xeb, 0x0a, 0x80, 0x01};
// What a player's title sends the host every frame in a lobby.
const std::vector<u8> kFrame{0x8c, 0x13, 0x1c, 0x00, 0xd0, 0x9a, 0xd6, 0x81, 0xb3, 0x02,
                             0xc8, 0x42, 0x81, 0x0a, 0x80, 0x64, 0xa8, 0xdf, 0x02, 0x00,
                             0x51, 0x00, 0x24, 0x43, 0xfd, 0x16, 0x00, 0x88, 0x02, 0x20,
                             0x96, 0x42, 0x35, 0x6c, 0x33, 0x87, 0x83, 0x07};
// What the host sends when it has nothing to say and nothing to confirm.
const std::vector<u8> kNothing{0xe4, 0x98, 0x01};
const std::vector<u8> kClose{0x24, 0x04, 0x25, 0x00, 0x00, 0x05, 0x03, 0x00, 0x06};

class BitWriter {
public:
    void Bits(u32 value, u32 count) {
        for (u32 i = 0; i < count; ++i) {
            if (bits_ % 8 == 0) {
                bytes.push_back(0);
            }
            bytes.back() |= static_cast<u8>(((value >> i) & 1) << (bits_ % 8));
            ++bits_;
        }
    }
    std::vector<u8> bytes;

private:
    size_t bits_ = 0;
};

void EndMarks(BitWriter& w) {
    w.Bits(3, 2);
}
// A packet with these reliable bunches of one byte on channel 2.
std::vector<u8> FramePacket(u32 id, const std::vector<u32>& bunches) {
    BitWriter w;
    w.Bits(0, 1);
    w.Bits(id, 14);
    for (const u32 bunch : bunches) {
        w.Bits(0, 3);  // a bunch, not a control one, not paused
        w.Bits(1, 1);  // reliable
        w.Bits(2, 14); // channel
        w.Bits(0, 3);  // no exports, no guids, whole
        w.Bits(bunch % 1024, 10);
        w.Bits(2, 3);
        w.Bits(8, 13);
        w.Bits(0x5a, 8);
    }
    EndMarks(w);
    return w.bytes;
}
std::vector<u8> AckPacket(u32 id, const std::vector<u32>& acks) {
    BitWriter w;
    w.Bits(0, 1);
    w.Bits(id, 14);
    for (const u32 ack : acks) {
        w.Bits(1, 1);
        w.Bits(ack, 14);
        w.Bits(0, 1); // no server time
        w.Bits(0, 8); // rate
    }
    EndMarks(w);
    return w.bytes;
}

long long Ms(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
}

std::vector<u8> FailurePacket(const std::string& text) {
    BitWriter w;
    w.Bits(0, 1);
    w.Bits(77, 14);
    w.Bits(0, 1);     // a bunch
    w.Bits(0, 1);     // not a control one
    w.Bits(0, 1);     // not paused
    w.Bits(1, 1);     // reliable
    w.Bits(0, 14);    // channel 0
    w.Bits(0, 3);     // no exports, no guids, whole
    w.Bits(5, 10);    // sequence
    w.Bits(1, 3);     // control channel
    w.Bits(static_cast<u32>(8 + 32 + 8 * (text.size() + 1)), 13);
    w.Bits(6, 8);
    w.Bits(static_cast<u32>(text.size() + 1), 32);
    for (const char c : text) {
        w.Bits(static_cast<u8>(c), 8);
    }
    w.Bits(0, 8);
    w.Bits(3, 2); // both end marks
    return w.bytes;
}

} // namespace

TEST(UnrealConnection, ReadsControlMessages) {
    const auto hello = Parse(kHello);
    ASSERT_TRUE(hello.valid);
    EXPECT_FALSE(hello.handshake);
    EXPECT_FALSE(hello.closes);
    ASSERT_TRUE(hello.message);
    EXPECT_EQ(MessageName(*hello.message), "Hello");

    const auto challenge = Parse(kChallenge);
    ASSERT_TRUE(challenge.valid && challenge.message);
    EXPECT_EQ(MessageName(*challenge.message), "Challenge");
}

TEST(UnrealConnection, ReadsAcksHandshakesAndClose) {
    const auto acks = Parse(kAcks);
    EXPECT_TRUE(acks.valid);
    EXPECT_FALSE(acks.message || acks.closes);
    EXPECT_EQ(acks.acks.size(), 2u);
    EXPECT_TRUE(acks.reliable.empty());

    const auto frame = Parse(kFrame);
    EXPECT_TRUE(frame.valid);
    EXPECT_EQ(frame.reliable.size(), 1u);
    const auto nothing = Parse(kNothing);
    EXPECT_TRUE(nothing.valid);
    EXPECT_TRUE(nothing.acks.empty());

    EXPECT_TRUE(Parse(std::vector<u8>{0x01, 0, 0, 0, 0x01}).handshake);

    const auto close = Parse(kClose);
    EXPECT_TRUE(close.valid);
    EXPECT_TRUE(close.closes);
}

TEST(UnrealConnection, ReadsTheTextOfAFailure) {
    const auto packet = Parse(FailurePacket("Server full."));
    ASSERT_TRUE(packet.valid);
    EXPECT_EQ(packet.failure, "Server full.");
}

TEST(UnrealConnection, RefusesWhatIsNotAPacket) {
    EXPECT_FALSE(Parse({}).valid);
    EXPECT_FALSE(Parse(std::vector<u8>{0, 0, 0}).valid);
    // A packet cut short must not read past its end.
    for (size_t n = 1; n < kChallenge.size(); ++n) {
        Parse({kChallenge.data(), n});
    }
    EXPECT_FALSE(Parse({kChallenge.data(), 12}).valid);
}

TEST(UnrealConnection, TellsWhichSideClosed) {
    const auto start = Clock::now();
    Connection ours;
    ours.Note(true, kHello, start);
    ours.Note(false, kChallenge, start + 70ms);
    EXPECT_EQ(ours.Closed(), ClosedBy::Nobody);
    EXPECT_TRUE(ours.Outgoing());
    ours.Note(true, kClose, start + 340ms);
    EXPECT_EQ(ours.Closed(), ClosedBy::Us);
    EXPECT_EQ(ours.ClosedAt(), start + 340ms);

    Connection theirs;
    theirs.Note(false, kHello, start);
    EXPECT_FALSE(theirs.Outgoing());
    theirs.Note(false, kClose, start + 2s);
    // The answer to a close is a close: the first one counts.
    theirs.Note(true, kClose, start + 2s + 10ms);
    EXPECT_EQ(theirs.Closed(), ClosedBy::Peer);
    const auto lines = theirs.Describe(start + 3s);
    ASSERT_EQ(lines.size(), 4u);
    EXPECT_NE(lines[0].find("closed by the peer's game 2000 ms after it opened"), std::string::npos)
        << lines[0];
    EXPECT_NE(lines[2].find("-1000 ms received 9 bytes CLOSE"), std::string::npos) << lines[2];
}

TEST(UnrealConnection, TellsAPlayerWhoCameBack) {
    const std::vector<u8> handshake{0x01, 0, 0, 0, 0x01};
    const auto start = Clock::now();
    Connection c;
    EXPECT_FALSE(c.Reopens(false, handshake, start));
    c.Note(false, handshake, start);
    // However long the handshake takes, it is the same connection.
    EXPECT_FALSE(c.Reopens(false, handshake, start + 10s));
    c.Note(false, kHello, start + 10s);
    EXPECT_FALSE(c.Reopens(false, handshake, start + 11s)) << "a handshake packet that arrived late";
    EXPECT_FALSE(c.Reopens(false, kHello, start + 60s));
    EXPECT_TRUE(c.Reopens(false, handshake, start + 60s));
    EXPECT_FALSE(c.Reopens(true, handshake, start + 60s)) << "the host's answer is not a player who came";
}

// The engine's side of a guest's connection over a line that dies: what it sends, what it waits for, and
// how a confirmation makes it send again all that was passed over. It lets go of its bunches in order
// only, and gives up at 256.
struct Guest {
    Connection connection;
    Clock::time_point now = Clock::now();
    Clock::duration rtt;
    Clock::time_point dead_from = Clock::time_point::max();
    Clock::time_point dead_until = Clock::time_point::max();
    // So many packets with something sent again are lost as well.
    int again_lost = 0;
    u32 next_id = 100;
    u32 next_bunch = 1000; // the numbers of both run round
    struct Bunch {
        u32 number;
        u32 packet;
        bool confirmed;
    };
    std::deque<Bunch> waiting;
    std::multimap<Clock::time_point, u32> confirmations; // when they arrive
    size_t most = 0;
    Clock::duration held{};

    bool Dead(Clock::time_point at) const {
        return at >= dead_from && at < dead_until;
    }
    void Send(const std::vector<u32>& bunches, bool again) {
        const u32 id = next_id++;
        for (const u32 number : bunches) {
            const auto known = std::ranges::find(waiting, number, &Bunch::number);
            if (known != waiting.end()) {
                known->packet = id;
            } else {
                waiting.push_back({number, id, false});
            }
        }
        most = std::max(most, waiting.size());
        connection.Note(true, FramePacket(id % 16384, bunches), now);
        const bool lost = again && again_lost > 0 && again_lost-- > 0;
        if (!lost && !Dead(now) && !Dead(now + rtt)) {
            confirmations.emplace(now + rtt, id);
        }
        const auto hold = connection.Hold(now);
        held += hold;
        now += hold;
    }
    void Frame(Clock::duration time) {
        while (!confirmations.empty() && confirmations.begin()->first <= now) {
            const u32 id = confirmations.begin()->second;
            confirmations.erase(confirmations.begin());
            connection.Note(false, AckPacket(7, {id % 16384}), now);
            std::vector<u32> again;
            for (Bunch& bunch : waiting) {
                bunch.confirmed |= bunch.packet == id;
                if (!bunch.confirmed && bunch.packet < id) {
                    again.push_back(bunch.number);
                }
            }
            while (!waiting.empty() && waiting.front().confirmed) {
                waiting.pop_front();
            }
            for (size_t i = 0; i < again.size(); i += 25) {
                Send({again.begin() + i, again.begin() + std::min(again.size(), i + 25)}, true);
            }
        }
        Send({next_bunch++}, false);
        now += time;
    }
};

TEST(UnrealConnection, SurvivesALineThatIsDeadForSeconds) {
    for (const auto frame : {8333us, 11111us, 13889us}) {
        for (const auto rtt : {60ms, 140ms, 300ms}) {
            for (const auto dead : {1500ms, 4000ms, 8000ms, 12000ms}) {
                for (const int again_lost : {0, 3}) {
                    Guest guest{.rtt = rtt, .again_lost = again_lost};
                    guest.next_id = 16300;
                    const auto start = guest.now;
                    guest.dead_from = start + 3s;
                    guest.dead_until = guest.dead_from + dead;
                    while (guest.now < guest.dead_from) {
                        guest.Frame(frame);
                    }
                    EXPECT_EQ(guest.held, Clock::duration::zero()) << "held for no reason";
                    while (guest.now < guest.dead_until + 10 * rtt + 1s) {
                        guest.Frame(frame);
                        ASSERT_EQ(guest.connection.Unconfirmed(), guest.waiting.size());
                    }
                    EXPECT_LT(guest.most, 256u)
                        << Ms(dead) << " ms dead, " << Ms(rtt) << " ms away, a frame every "
                        << frame.count() << " us, lost again " << again_lost;
                    // And then it is over.
                    const auto held = guest.held;
                    while (guest.now < guest.dead_until + 10 * rtt + 4s) {
                        guest.Frame(frame);
                    }
                    EXPECT_EQ(guest.held, held);
                }
            }
        }
    }
}

TEST(UnrealConnection, NeverHoldsTheHostBack) {
    Connection c;
    auto now = Clock::now();
    c.Note(false, kHello, now);
    c.Note(false, kAcks, now);
    for (int i = 0; i < 1000; ++i) {
        now += 10ms;
        c.Note(true, FramePacket(i, {static_cast<u32>(i)}), now);
        ASSERT_EQ(c.Hold(now), Clock::duration::zero());
    }
}

TEST(UnrealConnection, RemembersOnlyTheLastDatagrams) {
    const auto start = Clock::now();
    Connection c;
    for (int i = 0; i < 100; ++i) {
        c.Note(true, kAcks, start + i * 10ms);
    }
    EXPECT_EQ(c.Describe(start + 1s).size(), 33u);
}
