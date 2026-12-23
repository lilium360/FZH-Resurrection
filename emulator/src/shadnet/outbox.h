// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <chrono>
#include <map>
#include <utility>
#include <vector>
#include "common/types.h"

namespace ShadNet {

// The requests on their way to the server. Each is kept until its reply comes: when a dropped
// connection is resumed, those without one are sent again, oldest first. Not thread-safe.
class Outbox {
public:
    void Add(u64 id, std::vector<u8> packet) {
        m_waiting[id] = {std::move(packet), false};
        ++m_unsent;
    }

    void Answered(u64 id) {
        if (const auto it = m_waiting.find(id); it != m_waiting.end()) {
            m_unsent -= it->second.sent ? 0 : 1;
            m_waiting.erase(it);
        }
    }

    bool HasUnsent() const {
        return m_unsent != 0;
    }

    size_t Waiting() const {
        return m_waiting.size();
    }

    // The packets to send now, counted as sent.
    std::vector<std::vector<u8>> TakeUnsent() {
        std::vector<std::vector<u8>> out;
        for (auto& [id, request] : m_waiting) {
            if (!std::exchange(request.sent, true)) {
                out.push_back(request.packet);
            }
        }
        m_unsent = 0;
        return out;
    }

    // Another connection takes over: what the last one carried may never have arrived.
    void SendAgain() {
        for (auto& [id, request] : m_waiting) {
            request.sent = false;
        }
        m_unsent = m_waiting.size();
    }

private:
    struct Request {
        std::vector<u8> packet;
        bool sent = false;
    };
    std::map<u64, Request> m_waiting;
    size_t m_unsent = 0;
};

// How long to wait before the given attempt (0 is the first) to get a dropped connection back. The
// first comes at once: a server that was just updated is there again already.
constexpr std::chrono::milliseconds ResumeDelay(u32 attempt) {
    return attempt == 0 ? std::chrono::milliseconds{0}
                        : std::chrono::milliseconds{250 << std::min(attempt - 1, 3u)};
}

} // namespace ShadNet
