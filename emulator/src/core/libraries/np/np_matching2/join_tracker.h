// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// How each join of another player's room ended, for the join report to the server
// (np_matching2_mm.cpp). Only the rules: no clock, no socket, no lock.

#pragma once

#include <algorithm>
#include <chrono>
#include <deque>
#include <optional>
#include <string>
#include <utility>

#include "common/types.h"

namespace Libraries::Np::NpMatching2 {

class JoinTracker {
public:
    using Clock = std::chrono::steady_clock;

    // A join that is still connected after this long held.
    static constexpr auto HoldTime = std::chrono::seconds{30};
    // A connection this quiet at that point is not one any more.
    static constexpr auto SilenceLimit = std::chrono::seconds{5};
    // The game closes, leaves and tells the player in no fixed order: wait for all of it.
    static constexpr auto SettleTime = std::chrono::seconds{5};

    // The newest connection the game opened to a host.
    struct Link {
        Clock::time_point opened{};
        std::optional<Clock::time_point> first_received;
        std::optional<Clock::time_point> last_received;
        std::optional<Clock::time_point> closed;
        std::string closed_by = "nobody";
    };

    struct Outcome {
        // ok: connected to the host for HoldTime.  failed: the connection was made and lost.
        // left: the player went away from a working connection, no message, not closed by the host.
        // unanswered: the game tried, the host never answered.  no_connection: the game never
        // tried (a squad's room has none).  refused: the server did not let it in.
        std::string result;
        std::string closed_by = "nobody";
        std::string cause; // what ended the stay in the room, empty while in it
        u32 room_ms = 0;   // from the request to the server's answer
        u32 connected_ms = 0; // from the request to the first packet of the last connection
        u32 lasted_ms = 0;    // how long that connection lived
        u32 connections = 0;
        bool message = false; // the game showed a message meanwhile
    };

    void Requested(Clock::time_point now) {
        if (attempt_) {
            Finish(attempt_->left ? attempt_->cause : "superseded", now);
        }
        attempt_ = Attempt{.requested = now};
    }

    void Answered(u64 room, s32 error, Clock::time_point now) {
        if (!attempt_ || attempt_->answered) {
            return;
        }
        attempt_->answered = now;
        attempt_->room = room;
        if (error != 0) {
            attempt_->refused = true;
            Finish("error_" + std::to_string(error), now);
        }
    }

    // Room 0 stands for whichever it is.
    void Left(u64 room, std::string cause, Clock::time_point now) {
        if (attempt_ && attempt_->answered && !attempt_->left &&
            (room == 0 || room == attempt_->room)) {
            attempt_->left = now;
            attempt_->cause = std::move(cause);
        }
    }

    void MessageShown() {
        if (attempt_) {
            attempt_->message = true;
        }
    }

    // Call it often with the game's newest connection.
    void Observe(const std::optional<Link>& link, Clock::time_point now) {
        if (!attempt_) {
            return;
        }
        if (link && link->opened >= attempt_->requested) {
            if (!attempt_->link || attempt_->link->opened != link->opened) {
                ++attempt_->connections;
            }
            attempt_->link = link;
        }
        if (attempt_->left) {
            if (now - *attempt_->left >= SettleTime) {
                Finish(attempt_->cause, now);
            }
        } else if (attempt_->answered && now - *attempt_->answered >= HoldTime) {
            Finish({}, now);
        }
    }

    std::optional<Outcome> Next() {
        if (done_.empty()) {
            return std::nullopt;
        }
        Outcome outcome = std::move(done_.front());
        done_.pop_front();
        return outcome;
    }

    bool Active() const {
        return attempt_.has_value();
    }

private:
    struct Attempt {
        Clock::time_point requested{};
        std::optional<Clock::time_point> answered;
        std::optional<Clock::time_point> left;
        std::string cause;
        u64 room = 0;
        bool refused = false;
        bool message = false;
        u32 connections = 0;
        std::optional<Link> link;
    };

    static u32 Milliseconds(Clock::duration d) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
        return static_cast<u32>(std::clamp<long long>(ms, 0, 0x7fffffff));
    }

    void Finish(std::string cause, Clock::time_point now) {
        const Attempt a = *std::exchange(attempt_, std::nullopt);
        Outcome o{.cause = std::move(cause), .connections = a.connections, .message = a.message};
        if (a.answered) {
            o.room_ms = Milliseconds(*a.answered - a.requested);
        }
        if (a.link) {
            o.closed_by = a.link->closed_by;
            if (a.link->first_received) {
                const auto end = a.link->closed.value_or(a.left.value_or(now));
                o.connected_ms = Milliseconds(*a.link->first_received - a.requested);
                o.lasted_ms = Milliseconds(end - *a.link->first_received);
            }
        }
        const bool alive = a.link && a.link->first_received && !a.link->closed &&
                           now - *a.link->last_received < SilenceLimit;
        if (a.refused) {
            o.result = "refused";
        } else if (!a.link) {
            o.result = "no_connection";
        } else if (!a.link->first_received) {
            o.result = "unanswered";
        } else if (o.cause.empty()) {
            o.result = alive ? "ok" : "failed";
        } else {
            const bool chosen = o.cause == "left" && !a.message && a.link->closed_by != "peer";
            o.result = chosen ? "left" : "failed";
        }
        done_.push_back(std::move(o));
    }

    std::optional<Attempt> attempt_;
    std::deque<Outcome> done_;
};

} // namespace Libraries::Np::NpMatching2
