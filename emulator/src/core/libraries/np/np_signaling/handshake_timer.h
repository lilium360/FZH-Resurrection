// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

namespace Libraries::Np::NpSignaling {

// Paces the handshake with one peer and says when it has failed. The limit counts from the first
// step of the attempt: counted from the last packet sent, as it once was, it never came, since one
// is sent every half second. A failed handshake may go on, more slowly: a relay both can reach may
// come online later.
class HandshakeTimer {
public:
    static constexpr s64 kResendUs = 500'000;
    static constexpr s64 kSlowResendUs = 3'000'000;
    static constexpr s64 kGiveUpUs = 30'000'000;

    enum class Step { Wait, Send, GiveUp }; // GiveUp once

    // Call it often while the handshake is pending.
    Step Next(s64 now_us) {
        if (started_us_ == 0) {
            started_us_ = now_us;
        }
        if (!failed_ && now_us - started_us_ >= kGiveUpUs) {
            failed_ = true;
            return Step::GiveUp;
        }
        if (last_try_us_ != 0 && now_us - last_try_us_ < (failed_ ? kSlowResendUs : kResendUs)) {
            return Step::Wait;
        }
        last_try_us_ = now_us;
        return Step::Send;
    }

    // A packet left for another reason, such as an answer to the peer.
    void Sent(s64 now_us) {
        last_try_us_ = now_us;
    }

    // The handshake is over, or starts again.
    void Reset() {
        started_us_ = 0;
        last_try_us_ = 0;
        failed_ = false;
    }

private:
    s64 started_us_ = 0;
    s64 last_try_us_ = 0;
    bool failed_ = false;
};

} // namespace Libraries::Np::NpSignaling
