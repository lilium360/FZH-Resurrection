// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "echo.h"

#include <algorithm>
#include <cmath>
#include <cstring>

extern "C" {
#include "fftwrap.h"
}
#include "speex/speex_echo.h"

namespace Libraries::AudioIn {

namespace {
constexpr int kWindow = 960, kBins = kWindow / 2; // 50 Hz each
constexpr int kBands = 22, kFirst = 3,
              kLast = 16; // those from 300 Hz to 4 kHz tell the way of the echo
constexpr int kEdges[kBands + 1] = {1,  3,  5,  7,  9,  11,  13,  16,  19,  23,  28,   34,
                                    41, 49, 59, 71, 86, 104, 126, 153, 190, 260, kBins};
constexpr float kFaint = 1e-9f; // of the far side, full scale 1: nothing that could come back
} // namespace

struct Echo::State {
    SpeexEchoState* echo = nullptr;
    void* fft = nullptr;
    // The ways differ from one to the other: each has a queue of its own before the speakers
    struct Source {
        float ring[kRing] = {};
        std::atomic<uint32_t> in{0};
        uint32_t at = 0, seen = 0; // what of the ring goes with the microphone's next frame; how
                                   // far it was when it last ran dry
        bool started = false;
        int32_t least = 1 << 30; // ahead, in the last second
        float before[kFrame] = {};
        float past[kLags + 4][kBands] = {}; // the newest at `now`
        float mean[kBands], moved[kLags + 4][kBands] = {};
        float alike[kLags] = {};
        int lag = -1, set_lag = -1, other = 0;
        uint32_t test_at = 0;
    } sources[kSources];
    int16_t waiting[kFrame] = {}, ready[kFrame] = {};
    uint32_t have = 0;
    float heard = 0, left = 0; // loudness while the speakers play, slow

    float window[kWindow];
    float mic_before[kFrame] = {}, out_before[kFrame] = {}, tail[kFrame] = {}, mic_mean[kBands];
    int now = 0, beat = 0;
    float raw[kBands];  // dB: how loud a band comes back into the microphone
    float back[kBands]; // dB: how loud a band comes back, of what is left after the filter
    float gain[kBands];

    void spectrum(const float* before, const float* x, float* out) {
        float t[kWindow];
        for (uint32_t i = 0; i < kFrame; ++i) {
            t[i] = before[i] * window[i];
            t[kFrame + i] = x[i] * window[kFrame + i];
        }
        spx_fft(fft, t, out); // scaled by 1 / kWindow: 0, then pairs, then the last
    }
    static void bands(const float* f, float* power) {
        for (int b = 0; b < kBands; ++b) {
            power[b] = 0;
            for (int i = kEdges[b]; i < kEdges[b + 1]; ++i) {
                power[b] += f[2 * i - 1] * f[2 * i - 1] + f[2 * i] * f[2 * i];
            }
        }
    }
};

Echo& Echo::Instance() {
    static Echo one;
    return one;
}

void Echo::hear_speakers(int16_t* samples, int channels, uint32_t frames, int ms, float gain) {
    for (State::Source& from : s_->sources) {
        const uint32_t in = from.in.load(std::memory_order_acquire), late = uint32_t(ms) * 48;
        const int32_t behind = int32_t(in - from.test_at);
        if (behind < int32_t(late / 2 + frames) || behind > int32_t(late * 2 + kBehind * 4)) {
            from.test_at = in - late;
        }
        for (uint32_t i = 0; in > late && i < frames; ++i) {
            const int add = int(from.ring[(from.test_at + i) % kRing] * gain * 32767.0f);
            for (int c = 0; c < channels; ++c) {
                int16_t& x = samples[i * channels + c];
                x = int16_t(std::min(32767, std::max(-32768, x + add)));
            }
        }
        from.test_at += frames;
    }
}

Echo::Echo() : s_(new State) {
    State& s = *s_;
    int rate = 48000;
    s.echo = speex_echo_state_init_mc(kFrame, kTail, 1, kSources);
    speex_echo_ctl(s.echo, SPEEX_ECHO_SET_SAMPLING_RATE, &rate);
    s.fft = spx_fft_init(kWindow);
    for (int i = 0; i < kWindow; ++i) {
        s.window[i] = std::sin(3.14159265f * (float(i) + 0.5f) / kWindow);
    }
    for (State::Source& from : s.sources) {
        std::fill(from.mean, from.mean + kBands, -80.0f);
    }
    std::fill(s.mic_mean, s.mic_mean + kBands, -80.0f);
    std::fill(s.raw, s.raw + kBands, -20.0f);
    std::fill(s.back, s.back + kBands, -20.0f);
    std::fill(s.gain, s.gain + kBands, 1.0f);
}

Echo::~Echo() {
    speex_echo_state_destroy(s_->echo);
    spx_fft_destroy(s_->fft);
}

void Echo::played(const float* samples, int channels, uint32_t frames, float gain, int source) {
    if (source < 0 || source >= kSources) {
        return;
    }
    State::Source& to = s_->sources[source];
    const uint32_t in = to.in.load(std::memory_order_relaxed);
    const float k = gain / float(channels);
    for (uint32_t i = 0; i < frames; ++i) {
        float sum = 0;
        for (int c = 0; c < channels; ++c) {
            sum += samples[i * channels + c];
        }
        to.ring[(in + i) % kRing] = std::min(1.0f, std::max(-1.0f, sum * k));
    }
    to.in.store(in + frames, std::memory_order_release);
}

// Where the echo is, and what of it the filter has left
void Echo::rest(const float (*far)[kFrame], const int16_t* mic, int16_t* out) {
    State& s = *s_;
    constexpr int kPast = kLags + 4;
    float x[kFrame], f[kWindow], power_mic[kBands], power[kBands], moves[kBands];
    const auto loudness = [](float p) { return std::max(-80.0f, 10 * std::log10(p + 1e-12f)); };
    for (uint32_t i = 0; i < kFrame; ++i) {
        x[i] = mic[i] / 32768.0f;
    }
    s.spectrum(s.mic_before, x, f);
    State::bands(f, power_mic);
    memcpy(s.mic_before, x, sizeof(x));
    for (int b = 0; b < kBands; ++b) {
        const float m = loudness(power_mic[b]);
        s.mic_mean[b] += (m - s.mic_mean[b]) * 0.02f;
        moves[b] = m - s.mic_mean[b];
    }
    s.now = (s.now + 1) % kPast;
    for (int k = 0; k < kSources; ++k) {
        State::Source& from = s.sources[k];
        float* const p = from.past[s.now];
        s.spectrum(from.before, far[k], f);
        State::bands(f, p);
        memcpy(from.before, far[k], sizeof(from.before));
        bool plays = false;
        for (int b = 0; b < kBands; ++b) {
            const float a = loudness(p[b]);
            from.mean[b] += (a - from.mean[b]) * 0.02f;
            from.moved[s.now][b] = a - from.mean[b];
            plays = plays || p[b] > kFaint * 10;
        }
        if (!plays) {
            continue;
        }
        int best = 0;
        float sum = 0;
        for (int l = 0; l < kLags; ++l) {
            const float* const then = from.moved[(s.now + kPast - l) % kPast];
            float c = 0;
            for (int b = kFirst; b < kLast; ++b) {
                c += then[b] * moves[b];
            }
            from.alike[l] += (c - from.alike[l]) * 0.005f;
            best = from.alike[l] > from.alike[best] ? l : best;
            sum += std::fabs(from.alike[l]);
        }
        if (from.alike[best] > 2.0f * sum / kLags && from.alike[best] > 30) {
            from.lag = best;
        }
    }
    for (uint32_t i = 0; i < kFrame; ++i) {
        x[i] = out[i] / 32768.0f;
    }
    s.spectrum(s.out_before, x, f);
    State::bands(f, power);
    memcpy(s.out_before, x, sizeof(x));

    float total = 0, expected = 0, want[kBands];
    for (int b = 0; b < kBands; ++b) {
        float echo = 0, come = 0;
        for (const State::Source& from : s.sources) {
            const float fade[5] = {0.5f, 1.0f, 1.0f, 0.5f,
                                   0.2f}; // a little before, as the way is known to 10 ms, and
                                          // after, as a room goes on
            float most = 0;
            for (int k = 0; from.lag >= 0 && k < 5; ++k) {
                const int l = from.lag - 1 + k;
                most = l < 0 || l >= kPast - 1
                           ? most
                           : std::max(most, fade[k] * from.past[(s.now + kPast - l) % kPast][b]);
            }
            come += most;
        }
        if (come > kFaint) {
            // Of all that is heard meanwhile the quieter part is the echo, the rest is the player:
            // its lower third is followed
            const float whole = 10 * std::log10((power_mic[b] + 1e-12f) / come),
                        r = 10 * std::log10((power[b] + 1e-12f) / come);
            s.raw[b] =
                std::min(6.0f, std::max(-70.0f, s.raw[b] + (whole > s.raw[b] ? 0.12f : -0.24f)));
            // The filter is believed so far and no farther: it starts anew when the way changes,
            // and what it leaves then would pass for seconds
            s.back[b] = std::min(
                6.0f, std::max(s.raw[b] - 12, s.back[b] + (r > s.back[b] ? 0.12f : -0.24f)));
            echo = come * std::pow(10.0f, (s.back[b] + 9) / 10);
        }
        total += power[b];
        expected += std::min(power[b], echo);
        want[b] = power[b] > 1e-12f ? std::max(0.0f, 1 - echo / power[b]) : 1.0f;
    }
    const bool only_echo = expected > 0.6f * total;
    for (int b = 0; b < kBands; ++b) {
        const float g = only_echo ? 0.003f : std::max(0.03f, std::sqrt(want[b]));
        s.gain[b] += (g - s.gain[b]) * (g < s.gain[b] ? 0.7f : 0.5f);
        for (int i = kEdges[b]; i < kEdges[b + 1]; ++i) {
            f[2 * i - 1] *= s.gain[b];
            f[2 * i] *= s.gain[b];
        }
    }
    f[0] = f[kWindow - 1] = 0;
    float t[kWindow];
    spx_ifft(s.fft, f, t);
    for (uint32_t i = 0; i < kFrame; ++i) {
        const float v = s.tail[i] + t[i] * s.window[i];
        s.tail[i] = t[kFrame + i] * s.window[kFrame + i];
        out[i] = int16_t(std::min(32767.0f, std::max(-32768.0f, v * 32768.0f)));
    }
}

void Echo::frame(int16_t* mic) {
    State& s = *s_;
    float far[kSources][kFrame] = {}, loud = 0;
    int16_t late[kFrame * kSources], out[kFrame];
    s.beat = (s.beat + 1) % 100;
    for (int k = 0; k < kSources; ++k) {
        State::Source& from = s.sources[k];
        const uint32_t in = from.in.load(std::memory_order_acquire);
        const int32_t ahead = int32_t(in - from.at);
        // Not begun, run dry (the game stands still, no sound goes out) or far too much (the
        // microphone stood still): from where it should be again
        if (!from.started || ahead < int32_t(kFrame) || ahead > int32_t(kBehind * 8)) {
            from.started = in != from.seen && in >= kBehind + kFrame;
            from.seen = in;
            from.at = in - (from.started ? kBehind + kFrame : 0);
            from.least = 1 << 30;
        } else {
            from.least = std::min(from.least, ahead);
            if (s.beat == 0) {
                // More in hand than the pieces it comes in ask for, since something stood still:
                // back to as little as at the beginning
                from.at +=
                    from.least > int32_t(kBehind + kFrame) ? uint32_t(from.least) - kBehind : 0;
                from.least = 1 << 30;
            }
        }
        // The filter begins a little before the echo comes
        const uint32_t back = from.set_lag > 2 ? uint32_t(from.set_lag - 2) * kFrame : 0;
        for (uint32_t i = 0; i < kFrame; ++i) {
            far[k][i] = from.started ? from.ring[(from.at + i) % kRing] : 0;
            late[i * kSources + k] =
                int16_t(from.started && from.at + i >= back
                            ? from.ring[(from.at + i - back) % kRing] * 32767.0f
                            : 0);
            loud += far[k][i] * far[k][i];
        }
        from.at += from.started ? kFrame : 0;
    }
    speex_echo_cancellation(s.echo, mic, late, out);
    rest(far, mic, out);
    for (State::Source& from : s.sources) {
        // The way has changed by more than the filter takes, for half a second
        from.other = from.lag >= 0 && (from.set_lag < 0 ? from.lag > 2
                                                        : std::abs(from.lag - from.set_lag) > 3)
                         ? from.other + 1
                         : 0;
        if (from.other > 50) {
            from.set_lag = from.lag;
            from.other = 0;
            speex_echo_state_reset(s.echo);
        }
    }
    if (loud / kFrame > 1e-6f) {
        float before = 0, after = 0;
        for (uint32_t i = 0; i < kFrame; ++i) {
            before += float(mic[i]) * mic[i];
            after += float(out[i]) * out[i];
        }
        s.heard += (before - s.heard) * 0.005f;
        s.left += (after - s.left) * 0.005f;
        taken_.store(10.0f * std::log10((s.heard + 1.0f) / (s.left + 1.0f)),
                     std::memory_order_relaxed);
        way_.store(std::max(s.sources[0].lag, s.sources[1].lag) * 10, std::memory_order_relaxed);
    }
    memcpy(mic, out, sizeof(out));
}

void Echo::clean(int16_t* samples, int channels, uint32_t frames) {
    State& s = *s_;
    for (uint32_t i = 0; i < frames; ++i) {
        int sum = 0;
        for (int c = 0; c < channels; ++c) {
            sum += samples[i * channels + c];
        }
        const int16_t out = s.ready[s.have];
        s.waiting[s.have++] = int16_t(sum / channels);
        for (int c = 0; c < channels; ++c) {
            samples[i * channels + c] = out;
        }
        if (s.have == kFrame) {
            frame(s.waiting);
            memcpy(s.ready, s.waiting, sizeof(s.ready));
            s.have = 0;
        }
    }
}

} // namespace Libraries::AudioIn
