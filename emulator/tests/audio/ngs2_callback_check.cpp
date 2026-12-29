// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of the calls a title gets from sceNgs2 at the end of a waveform block, with a source that
// feeds its voice as Unreal does. A plain program, as the other checks built with the emulator: it
// prints each failed check and exits with 1 if there was one.

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <future>
#include <string>
#include <vector>

#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/thread.h"
#include "core/libraries/ngs2/ngs2_codec.h"
#include "core/libraries/ngs2/ngs2_engine.h"
#include "core/libraries/ngs2/ngs2_mastering.h"
#include "core/libraries/ngs2/ngs2_sampler.h"

namespace Common {
std::string GetCurrentThreadName() {
    return "audio_checks";
}
} // namespace Common

namespace Common::Log {
std::unordered_map<std::string_view, std::shared_ptr<spdlog::logger>> ALL_LOGGERS;
}

namespace Common::FS {
const std::filesystem::path& GetUserPath(PathType) {
    static const std::filesystem::path path{"."};
    return path;
}
} // namespace Common::FS

using namespace Libraries::Ngs2;

namespace {

int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                    \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

constexpr u32 Grain = 256;
constexpr u32 Play = 0, StopImmediate = 2;
constexpr u32 BlockEnd = 1;

template <typename T>
s32 Control(OrbisNgs2Handle voice, u32 id, T param) {
    param.header = {.size = sizeof(T), .next = 0, .id = id};
    return Engine::VoiceControl(voice, &param.header);
}

/// A system with two sampler voices that play into one output.
struct Player {
    OrbisNgs2Handle system{}, samplers{}, master{}, out{};
    std::array<OrbisNgs2Handle, 2> voices{};

    Player() {
        OrbisNgs2SystemOption option{};
        option.size = sizeof(option);
        option.numGrainSamples = Grain;
        option.sampleRate = 48000;
        Engine::SystemCreate(&option, {}, nullptr, &system);
        OrbisNgs2RackOption rack{};
        rack.size = sizeof(rack);
        rack.maxVoices = 2;
        Engine::RackCreate(system, 0x1000, &rack, {}, nullptr, &samplers);
        rack.maxVoices = 1;
        Engine::RackCreate(system, 0x3000, &rack, {}, nullptr, &master);
        Engine::RackGetVoiceHandle(master, 0, &out);
        Control(out, 0x30000000, OrbisNgs2MasteringVoiceSetupParam{.numInputChannels = 1});
        Control(out, 6, OrbisNgs2VoiceEventParam{.eventId = Play});
        for (u32 i = 0; i < 2; ++i) {
            Engine::RackGetVoiceHandle(samplers, i, &voices[i]);
            Setup(i);
        }
    }
    ~Player() {
        Engine::SystemDestroy(system, nullptr);
    }

    void Setup(u32 i) {
        OrbisNgs2SamplerVoiceSetupParam setup{};
        setup.format = {.waveformType = WaveformPcmF32L, .numChannels = 1, .sampleRate = 48000};
        Control(voices[i], 0x10000000, setup);
        Control(voices[i], 5, OrbisNgs2VoicePatchParam{.destHandle = out});
    }
    void Event(u32 i, u32 event) {
        Control(voices[i], 6, OrbisNgs2VoiceEventParam{.eventId = event});
    }
    /// `more`: other blocks follow.
    void Add(u32 i, const float* data, u32 size, u32 samples, uintptr_t user, bool more = true,
             u32 repeats = 0) {
        const OrbisNgs2WaveformBlock block{
            .dataSize = size, .numRepeats = repeats, .numSamples = samples, .userData = user};
        Control(voices[i], 0x10000001,
                OrbisNgs2SamplerVoiceWaveformBlocksParam{
                    .data = data, .flags = more ? 0x11u : 0x10u, .numBlocks = 1, .aBlock = &block});
    }
    void Render(std::vector<float>& to) {
        std::array<float, Grain> grain{};
        const OrbisNgs2RenderBufferInfo info{.buffer = grain.data(),
                                             .bufferSize = sizeof(grain),
                                             .waveformType = WaveformPcmF32L,
                                             .numChannels = 1};
        CHECK(Engine::SystemRender(system, &info, 1) == 0);
        to.insert(to.end(), grain.begin(), grain.end());
    }
};

using Handler = std::function<void(const OrbisNgs2VoiceCallbackInfo&)>;

void PS4_SYSV_ABI Called(const OrbisNgs2VoiceCallbackInfo* info) {
    (*reinterpret_cast<const Handler*>(info->callbackData))(*info);
}

void SetCallback(Player& player, u32 i, const Handler& handler, u32 flags = BlockEnd) {
    CHECK(Control(player.voices[i], 7,
                  OrbisNgs2VoiceCallbackParam{.callbackHandler = Called,
                                              .callbackData = reinterpret_cast<uintptr_t>(&handler),
                                              .flags = flags}) == 0);
}

/// Unreal's source: an empty block, two full ones, and at each call the third buffer is queued and
/// the next one, taken to be over, is written again. The samples count up, so that one played
/// twice, skipped or written over while it plays shows as a step.
void AStreamedSoundPlaysWithoutGaps() {
    constexpr u32 Samples = 1000;
    Player player;
    std::array<std::array<float, Samples>, 3> buffers{};
    u32 next_sample = 0;
    const auto fill = [&](u32 at) {
        for (float& sample : buffers[at]) {
            sample = static_cast<float>(++next_sample) / 65536.0f;
        }
    };
    const auto queue = [&](u32 at) {
        player.Add(0, buffers[at].data(), sizeof(buffers[at]), Samples, 7);
    };
    u32 current = 2, calls = 0;
    const Handler handler = [&](const OrbisNgs2VoiceCallbackInfo& info) {
        ++calls;
        CHECK(info.voiceHandle == player.voices[0] && info.flag == BlockEnd);
        CHECK(info.param.waveformBlock.userData == 7);
        CHECK(info.param.waveformBlock.dataSize == sizeof(buffers[0]));
        queue(current);
        current = (current + 1) % 3;
        fill(current);
    };
    SetCallback(player, 0, handler);
    player.Add(0, buffers[0].data(), 0, 8193, 7);
    for (u32 at = 0; at < 3; ++at) {
        fill(at);
    }
    queue(0);
    queue(1);
    player.Event(0, Play);

    std::vector<float> sound;
    while (sound.size() < 60000) {
        player.Render(sound);
    }
    CHECK(calls == sound.size() / Samples);
    size_t steps = 0;
    for (size_t i = 8; i < sound.size(); ++i) {
        steps += std::abs(sound[i] - sound[i - 1] - 1.0f / 65536.0f) > 1e-6f;
    }
    CHECK(steps == 0);
    CHECK(sound.back() > 0.9f);
}

void OnlyWhatWasAskedForIsCalled() {
    Player player;
    const std::vector<float> data(100, 0.25f);
    u32 calls = 0;
    std::vector<uintptr_t> users;
    std::vector<u32> repeats;
    const Handler handler = [&](const OrbisNgs2VoiceCallbackInfo& info) {
        ++calls;
        users.push_back(info.param.waveformBlock.userData);
        repeats.push_back(info.param.waveformBlock.repeatedCount);
    };
    std::vector<float> sound;

    // Without the flag.
    SetCallback(player, 0, handler, 0);
    player.Add(0, data.data(), 400, 100, 1);
    player.Event(0, Play);
    player.Render(sound);
    CHECK(calls == 0);

    // Two blocks in one grain, in order, the second one played three times and the last one, after
    // which the voice ends by itself.
    SetCallback(player, 0, handler);
    player.Add(0, data.data(), 80, 20, 2);
    player.Add(0, data.data(), 80, 20, 3, false, 2);
    player.Render(sound);
    CHECK((users == std::vector<uintptr_t>{2, 3}));
    CHECK((repeats == std::vector<u32>{0, 2}));
    u32 flags = 1;
    Engine::VoiceGetStateFlags(player.voices[0], &flags);
    CHECK((flags & 1) == 0);

    // An empty block that nothing follows still counts.
    calls = 0;
    player.Setup(0);
    SetCallback(player, 0, handler);
    player.Add(0, data.data(), 0, 100, 4);
    player.Event(0, Play);
    player.Render(sound);
    player.Render(sound);
    CHECK(calls == 1);

    // Another use of the voice does not inherit the callback.
    calls = 0;
    player.Setup(0);
    player.Add(0, data.data(), 400, 100, 5);
    player.Event(0, Play);
    player.Render(sound);
    CHECK(calls == 0);
}

/// Both voices end a block in the same grain; the first call makes the second one void.
void AVoiceStoppedOrGoneIsNotCalled() {
    const std::vector<float> data(100, 0.25f);
    for (int how = 0; how < 3; ++how) {
        Player player;
        u32 first = 0, second = 0;
        const Handler other = [&](const OrbisNgs2VoiceCallbackInfo&) { ++second; };
        const Handler handler = [&](const OrbisNgs2VoiceCallbackInfo&) {
            ++first;
            if (how == 0) {
                player.Event(1, StopImmediate);
            } else if (how == 1) {
                player.Setup(1);
                SetCallback(player, 1, other);
            } else {
                Engine::RackDestroy(player.samplers, nullptr);
            }
        };
        SetCallback(player, 0, handler);
        SetCallback(player, 1, other);
        for (u32 i = 0; i < 2; ++i) {
            player.Add(i, data.data(), 400, 100, 1);
            player.Event(i, Play);
        }
        std::vector<float> sound;
        player.Render(sound);
        CHECK(first == 1 && second == 0);
    }
}

/// The title's callback waits for a lock that another of its threads holds while it controls a
/// voice.
void AnotherThreadCanUseTheVoicesDuringACall() {
    Player player;
    const std::vector<float> data(100, 0.25f);
    std::future<void> other;
    bool free = false;
    const Handler handler = [&](const OrbisNgs2VoiceCallbackInfo&) {
        other = std::async(std::launch::async, [&] { player.Event(1, StopImmediate); });
        free = other.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    };
    SetCallback(player, 0, handler);
    player.Add(0, data.data(), 400, 100, 1);
    player.Event(0, Play);
    std::vector<float> sound;
    player.Render(sound);
    CHECK(free);
}

} // namespace

int main() {
    AStreamedSoundPlaysWithoutGaps();
    OnlyWhatWasAskedForIsCalled();
    AVoiceStoppedOrGoneIsNotCalled();
    AnotherThreadCanUseTheVoicesDuringACall();
    if (failures == 0) {
        std::printf("audio checks passed\n");
    }
    return failures != 0;
}
