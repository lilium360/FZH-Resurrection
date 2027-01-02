// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The echo of the speakers is taken out of the microphone and the player's own voice is not: two
// made-up voices, the speakers' heard again later, weaker, smeared by a room and bent by the
// speakers, with the clocks of the two devices a little apart.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "core/libraries/audio/echo.h"

namespace {

using Libraries::AudioIn::Echo;
constexpr int Rate = 48000;

/// Syllables of a buzz with two resonances that move: `seed` another speaker.
std::vector<float> Voice(int seconds, int seed, float pitch) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> any(0.0f, 1.0f);
    std::vector<float> out(static_cast<size_t>(seconds) * Rate);
    float phase = 0, y1[2]{}, y2[2]{};
    for (size_t at = 0; at < out.size();) {
        const size_t length = static_cast<size_t>((0.12f + 0.2f * any(rng)) * Rate);
        const float tone = pitch * (0.8f + 0.5f * any(rng)), loud = any(rng) < 0.25f ? 0.0f : 1.0f;
        const float f[2] = {300 + 500 * any(rng), 1000 + 1500 * any(rng)};
        for (size_t i = 0; i < length && at < out.size(); ++i, ++at) {
            phase += tone / Rate;
            float x = 0;
            if (phase >= 1) {
                phase -= 1;
                x = 1;
            }
            x = (x + 0.02f * (any(rng) - 0.5f)) * loud * std::sin(3.14159f * i / length);
            for (int k = 0; k < 2; ++k) {
                const float r = 0.985f, a = 2 * r * std::cos(6.28318f * f[k] / Rate);
                const float y = x + a * y1[k] - r * r * y2[k];
                y2[k] = y1[k];
                y1[k] = y;
                out[at] += y * 0.02f;
            }
        }
    }
    return out;
}

double Level(const std::vector<float>& x, int from, int to) {
    double sum = 0;
    for (int i = from * Rate; i < to * Rate; ++i) {
        sum += double(x[i]) * x[i];
    }
    return 10 * std::log10(sum / ((to - from) * Rate) + 1e-12);
}

/// What is left has to be well under what the game still sends, a peak of about -40 dB.
bool Case(const char* name, int way_ms, double clock_ppm, float back) {
    const int seconds = 26; // 0-12 only the friend, 12-20 both, 20-26 only the friend
    const auto far = Voice(seconds + 1, 1, 110);
    auto own = Voice(seconds + 1, 2, 200);
    std::fill(own.begin(), own.begin() + 12 * Rate, 0.0f);
    std::fill(own.begin() + 20 * Rate, own.end(), 0.0f);
    std::vector<float> mic(far.size()), clean(far.size());
    for (size_t i = 0; i < mic.size(); ++i) {
        const double t = i * (1 + clock_ppm * 1e-6) - way_ms * (Rate / 1000.0);
        float echo = 0;
        for (const auto [late, k] :
             {std::pair{0, 1.0f}, {190, 0.5f}, {530, -0.3f}, {1400, 0.15f}}) {
            const auto from = static_cast<long long>(t) - late;
            echo += from >= 0 ? k * std::tanh(3 * far[from]) / 3 : 0.0f;
        }
        mic[i] = own[i] + back * echo;
    }
    Echo echo;
    size_t given = 0;
    for (size_t at = 0; at + 128 <= mic.size(); at += 128) {
        for (; given <= at && given + 256 <= far.size(); given += 256) {
            echo.played(&far[given], 1, 256);
        }
        std::int16_t pair[256];
        for (int i = 0; i < 128; ++i) {
            pair[2 * i] = pair[2 * i + 1] =
                static_cast<std::int16_t>(std::clamp(mic[at + i], -1.0f, 1.0f) * 32767);
        }
        echo.clean(pair, 2, 128);
        for (int i = 0; i < 128; ++i) {
            if (pair[2 * i] != pair[2 * i + 1]) {
                return false;
            }
            clean[at + i] = pair[2 * i] / 32767.0f;
        }
    }
    const double before = Level(mic, 20, 26), after = Level(clean, 21, 26);
    const double voice = Level(own, 13, 20), kept = Level(clean, 13, 20);
    const bool good = (back == 0 || (after < before - 15 && after < -50)) && std::abs(kept - voice) < 3;
    std::printf("%s: echo %.0f -> %.0f dB, own voice %.1f -> %.1f dB, way %d ms  %s\n", name,
                before, after, voice, kept, echo.way(), good ? "ok" : "WRONG");
    return good;
}

} // namespace

int main() {
    bool good = Case("headphones", 60, 0, 0);
    good &= Case("open speakers", 60, 0, 0.3f);
    good &= Case("streamed headset", 230, 0, 0.3f);
    good &= Case("two clocks", 120, 150, 0.3f);
    // No sound has ever gone out: what comes in goes through.
    Echo idle;
    std::vector<std::int16_t> tone(Rate);
    for (int i = 0; i < Rate; ++i) {
        tone[i] = static_cast<std::int16_t>(8000 * std::sin(i * 0.05));
    }
    idle.clean(tone.data(), 1, Rate);
    double sum = 0;
    for (int i = Rate / 2; i < Rate; ++i) {
        sum += double(tone[i]) * tone[i];
    }
    const double as_loud = std::sqrt(sum / (Rate / 2)) / (8000 / std::sqrt(2.0));
    std::printf("no sound out: the microphone at %.2f of what it was\n", as_loud);
    good &= as_loud > 0.9 && as_loud < 1.1;
    std::puts(good ? "echo checks passed" : "ECHO CHECKS FAILED");
    return good ? 0 : 1;
}
