// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks that an action of the hands begins once, run through the title's own few instructions and
// the changed call in an image that holds nothing else of it. A plain program, as the other checks
// built with the emulator: it prints each failed check and exits with 1 if there was one.

#include <cstdio>
#include <initializer_list>
#include <vector>

#include <windows.h>

#include "core/firewall_action_start.h"

using namespace Core::KnownTitle::FirewallActionStart;

namespace {

int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                    \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

constexpr size_t ImageSize = 0x5100000;
constexpr u32 EngineUpdate = 0x1b55da0;
constexpr u32 OtherTable = 0x4d79118;
constexpr float GrabTime = 0.01f, ThrowTime = 0.2f;

u8* image;

struct Node {
    alignas(8) u8 bytes[0x80]{};

    template <typename T>
    T& At(size_t offset) {
        return *reinterpret_cast<T*>(bytes + offset);
    }
};

/// What a frame is given: the sequence the graph wants now, and how long the frame is.
struct Frame {
    u64 wanted;
    float seconds;
};
int reads;
std::vector<char> told;

/// The engine's reading of the inputs.
void PS4_SYSV_ABI Read(u8* inputs, const Frame* frame) {
    ++reads;
    reinterpret_cast<Node*>(inputs - NodeInputs)->At<u64>(NodeSequence) = frame->wanted;
}

/// The rest of the engine's update: time goes on, and what it passes is told. Sequence 2 is a throw.
void PS4_SYSV_ABI Play(Node* node, const Frame* frame) {
    float& time = node->At<float>(NodeTime);
    const float from = time;
    time += frame->seconds;
    if (node->At<u64>(NodeSequence) != 2) {
        time = 0.0f; // (a pose, not an action)
        return;
    }
    const auto passes = [&](float at) { return from <= at && at < time; };
    if (passes(GrabTime)) {
        told.push_back('g');
    }
    if (passes(ThrowTime)) {
        told.push_back('T');
    }
}

void Jump(u32 at, const void* to) {
    const auto address = reinterpret_cast<u64>(to);
    std::ranges::copy(std::initializer_list<u8>{0x48, 0xb8}, image + at);
    std::memcpy(image + at + 2, &address, sizeof(address));
    std::ranges::copy(std::initializer_list<u8>{0xff, 0xe0}, image + at + 10);
}

void MakeImage() {
    image = static_cast<u8*>(
        VirtualAlloc(nullptr, ImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    std::ranges::copy(NodeUpdateCode, image + NodeUpdate);
    // The engine's update as far as the changed call: what it keeps in rbx, r12 and r14 there.
    // push rbp; mov rbp, rsp; push rbx; push r12; push r14; sub rsp, 0x28; mov rbx, rdi;
    // mov r14, rsi; mov r12, rsp; (up to the code that is known: nothing)
    std::fill(image + EngineUpdate, image + ReadAt, u8{0x90});
    std::ranges::copy(std::initializer_list<u8>{0x55, 0x48, 0x89, 0xe5, 0x53, 0x41, 0x54, 0x41,
                                                0x56, 0x48, 0x83, 0xec, 0x28, 0x48, 0x89, 0xfb,
                                                0x49, 0x89, 0xf6, 0x49, 0x89, 0xe4},
                      image + EngineUpdate);
    std::ranges::copy(ReadCode, image + ReadAt);
    // mov rdi, rbx; mov rsi, r14; add rsp, 0x28; pop r14; pop r12; pop rbx; pop rbp; then Play
    constexpr std::array<u8, 16> rest{0x48, 0x89, 0xdf, 0x4c, 0x89, 0xf6, 0x48, 0x83,
                                      0xc4, 0x28, 0x41, 0x5e, 0x41, 0x5c, 0x5b, 0x5d};
    constexpr u32 After = ReadAt + ReadCode.size();
    std::ranges::copy(rest, image + After);
    Jump(After + rest.size(), reinterpret_cast<const void*>(&Play));
    Jump(ReadInputs, reinterpret_cast<const void*>(&Read));
}

/// What a node of the table `table` tells when, after a pose, a throw is wanted in frames that
/// long; twice in a row if `again`.
std::vector<char> Throw(std::vector<float> frames, u32 table = NodeTable, bool again = false) {
    const auto update = reinterpret_cast<void PS4_SYSV_ABI (*)(Node*, const Frame*)>(
        image + (table == NodeTable ? NodeUpdate : EngineUpdate));
    Node node;
    node.At<const u8*>(0) = image + table;
    told.clear();
    for (int time = 0; time <= int{again}; ++time) {
        const Frame pose{1, 0.016f};
        for (int i = 0; i < 3; ++i) {
            update(&node, &pose);
        }
        for (const float seconds : frames) {
            const Frame frame{2, seconds};
            reads = 0;
            update(&node, &frame);
            CHECK(reads == 1);
        }
    }
    return told;
}

} // namespace

int main() {
    using Told = std::vector<char>;
    const std::vector<float> quick(40, 0.016f);
    std::vector<float> slow = quick;
    slow.front() = 0.4f;
    std::vector<float> later = quick;
    later[3] = 0.4f;

    // As the title is: the first frame twice, and with a long one two throws.
    MakeImage();
    CHECK(Throw(quick) == (Told{'g', 'g', 'T'}));
    CHECK(Throw(slow) == (Told{'g', 'T', 'g', 'T'}));

    // Nothing is written where the code is another.
    for (const u32 at : {ReadAt, CallAt + 1, NodeUpdate + 20, Spare}) {
        image[at] ^= 0x55;
        CHECK(!Apply({image, ImageSize}));
        image[at] ^= 0x55;
    }
    CHECK(!Apply({image, NodeUpdate}));
    CHECK(std::memcmp(image + ReadAt, ReadCode.data(), ReadCode.size()) == 0);

    CHECK(Apply({image, ImageSize}));
    CHECK(!Apply({image, ImageSize})); // not twice
    CHECK(Throw(quick) == (Told{'g', 'T'}));
    CHECK(Throw(slow) == (Told{'g', 'T'}));
    CHECK(Throw(later) == (Told{'g', 'T'}));
    CHECK(Throw(slow, NodeTable, true) == (Told{'g', 'T', 'g', 'T'})); // two throws are two
    // The engine's own node, which never began again by itself, is left as it was.
    CHECK(Throw(quick, OtherTable) == (Told{'g', 'T'}));

    VirtualFree(image, 0, MEM_RELEASE);
    if (failures == 0) {
        std::printf("throw checks passed\n");
    }
    return failures != 0;
}
