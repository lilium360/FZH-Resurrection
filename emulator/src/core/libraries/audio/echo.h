// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Takes out of the microphone what the player's own speakers play: without it whoever talks hears
// themselves again from the headset of each friend.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>

namespace Libraries::AudioIn {

// What goes to the speakers comes in with played(), what the microphone hears goes through clean();
// each from a thread of its own, both at 48 kHz. Nothing here waits. The microphone comes out 20 ms
// later.
//
// Two steps. An adaptive filter (SpeexDSP) takes the echo out as long as speakers and microphone
// keep the same time. What is left, and all of it when they do not (two sound cards, a streamed
// headset) or the speakers distort, is told by its spectrum: how loud each band comes back is
// learned, and a band that is no louder than that is turned down. The player's own voice is much
// louder at the microphone than the echo, and passes.
class Echo {
public:
    /// The one between the main ports and the microphone of a voice chat.
    static Echo& Instance();
    /// For tests: the microphone hears the speakers, `ms` later and `gain` as loud.
    void hear_speakers(int16_t* samples, int channels, uint32_t frames, int ms, float gain);

    Echo();
    ~Echo();
    static constexpr int kSources = 2;
    // Interleaved, 1 is full scale; gain: what the system does to it on the way out. What plays at
    // the same time from other threads is another source
    void played(const float* samples, int channels, uint32_t frames, float gain = 1.0f,
                int source = 0);
    // Interleaved, in place: every channel gets the same clean voice
    void clean(int16_t* samples, int channels, uint32_t frames);
    // For the log: how much louder the microphone was than what is left of it while the speakers
    // were playing, dB over the last seconds
    float taken_out() const {
        return taken_.load(std::memory_order_relaxed);
    }
    // How long the echo takes, ms; less than 0 when none has been found
    int way() const {
        return way_.load(std::memory_order_relaxed);
    }

private:
    struct State;
    static constexpr uint32_t kFrame = 480; // 10 ms
    void frame(int16_t* mic);
    void rest(const float (*far)[kFrame], const int16_t* mic, int16_t* out);
    static constexpr uint32_t kTail =
        48000 * 12 / 100;            // what the filter reaches, once the way of the echo is known
    static constexpr int kLags = 50; // the longest way from the mixer to the ear and back into the
                                     // microphone, 10 ms each: a streamed headset takes long
    static constexpr uint32_t kRing = 1 << 16;
    static constexpr uint32_t kBehind =
        48000 / 50; // how far behind the mixer it is read, as the mixer comes in pieces
    std::unique_ptr<State> s_;
    std::atomic<float> taken_{0};
    std::atomic<int> way_{-10};
};

} // namespace Libraries::AudioIn
