// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Checks of who decides a CONTRACTS match when players leave, run through the changed code itself
// in an image that holds nothing else of the title. A plain program, as the other checks built with
// the emulator: it prints each failed check and exits with 1 if there was one.

#include <cstdio>
#include <initializer_list>
#include <vector>

#include <windows.h>

#include "core/firewall_match_start.h"

using namespace Core::KnownTitle::FirewallMatchStart;

namespace {

int failures = 0;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                    \
            ++failures;                                                                            \
        }                                                                                          \
    } while (false)

constexpr size_t ImageSize = 0x5904000;
constexpr u32 LeaveEntry = 0x379bf40;
constexpr u32 BeginEntry = 0x378be30;
constexpr u64 Loading = 7, Warmup = 8, Official = 100, PostMatch = 101;

enum Team { None, Attackers, Defenders };

struct Player {
    Team team;
    bool body;
};

/// The parts of the game mode, its game state and its virtual table that are looked at.
struct Match {
    alignas(8) u8 mode[0xb00]{};
    alignas(8) u8 state[0x400]{};
    void* table[0xb00 / 8]{};
    std::vector<Player> players;
    std::vector<const Player*> list;
    bool pvp = true;
    int checks = 0, begun = 0;
    const char* winner = nullptr;
};
Match* match;
u8* image;

template <typename T>
void Write(u8* to, size_t offset, T value) {
    std::memcpy(to + offset, &value, sizeof(value));
}

int Up(Team team) {
    int up = 0;
    for (const auto& player : match->players) {
        up += player.team == team && player.body;
    }
    return up;
}

void PS4_SYSV_ABI TitleCount(void* mode) {
    Write<s32>(match->mode, ModeAttackersUp, Up(Attackers));
}
/// What the title does: the attackers first.
void PS4_SYSV_ABI TitleCheck(void* mode, void*, void*) {
    ++match->checks;
    CHECK(mode == match->mode);
    if (match->winner == nullptr) {
        match->winner = Read<s32>(match->mode, ModeAttackersUp) == 0 ? "defenders"
                        : Up(Defenders) == 0                         ? "attackers"
                                                                     : nullptr;
    }
}
void PS4_SYSV_ABI TitleBegin(void* mode) {
    ++match->begun;
    CHECK(mode == match->mode);
}
bool PS4_SYSV_ABI TitlePvp(void*) {
    return match->pvp;
}
bool PS4_SYSV_ABI TitleIsAttacker(const void* player) {
    return static_cast<const Player*>(player)->team == Attackers;
}
bool PS4_SYSV_ABI TitleIsDefender(const void* player) {
    return static_cast<const Player*>(player)->team == Defenders;
}

void Put(u32 at, std::initializer_list<u8> code) {
    std::ranges::copy(code, image + at);
}
void JumpTo(u32 at, const void* function) {
    Put(at, {0x48, 0xb8});
    Write(image, at + 2, function);
    Put(at + 10, {0xff, 0xe0});
}

void MakeImage() {
    image = static_cast<u8*>(
        VirtualAlloc(nullptr, ImageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    std::ranges::copy(LeaveCode, image + LeaveAt);
    std::ranges::copy(BeginCode, image + BeginAt);
    // push rbp; mov rbp, rsp; push rbx; push rax; mov rbx, rdi; then on to the code in question,
    // which leaves by itself in the first, and by the way out put after it in the second.
    for (const u32 at : {LeaveEntry, BeginEntry}) {
        Put(at, {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x89, 0xfb});
    }
    std::fill(image + LeaveEntry + 9, image + LeaveAt, u8{0x90});
    Put(BeginEntry + 9, {0x48, 0x8b, 0x03}); // mov rax, [rbx]
    std::fill(image + BeginEntry + 12, image + BeginAt, u8{0x90});
    Put(BeginAt + BeginCode.size(), {0x48, 0x83, 0xc4, 0x08, 0x5b, 0x5d, 0xc3});
    JumpTo(DownloadCheckTeams, reinterpret_cast<const void*>(TitleCheck));
    JumpTo(IsAttacker, reinterpret_cast<const void*>(TitleIsAttacker));
    JumpTo(IsDefender, reinterpret_cast<const void*>(TitleIsDefender));
    for (u64 i = 0; i < BegunStates.size(); ++i) {
        Write(image, BegunStates[i], Official + i);
    }
}

void Start(Match& m, std::vector<Player> players, u64 name = 1) {
    match = &m;
    m.players = std::move(players);
    m.table[VirtualIsPvp / 8] = reinterpret_cast<void*>(TitlePvp);
    m.table[VirtualBegin / 8] = reinterpret_cast<void*>(TitleBegin);
    m.table[VirtualCheckTeams / 8] = image + DownloadCheckTeams;
    m.table[VirtualCountBodies / 8] = reinterpret_cast<void*>(TitleCount);
    Write(m.mode, 0, static_cast<void**>(m.table));
    Write(m.mode, ObjectName, name);
    Write(m.mode, ModeGameState, static_cast<u8*>(m.state));
}

using Entry = void PS4_SYSV_ABI (*)(void*);

void Leave(size_t player, u64 state) {
    match->players.erase(match->players.begin() + player);
    Write(match->mode, ModeMatchState, state);
    TitleCount(match->mode);
    reinterpret_cast<Entry>(image + LeaveEntry)(match->mode);
}

void Begin(bool everybody_has_a_body = true) {
    match->list.clear();
    for (auto& player : match->players) {
        player.body |= everybody_has_a_body;
        match->list.push_back(&player);
    }
    Write(match->state, StatePlayers, match->list.data());
    Write(match->state, StatePlayers + 8, static_cast<s32>(match->list.size()));
    Write(match->mode, ModeMatchState, Official);
    reinterpret_cast<Entry>(image + BeginEntry)(match->mode);
    CHECK(match->begun == 1);
}

const std::vector<Player> StillLoading{
    {Attackers, false}, {Attackers, false}, {Defenders, true}, {Defenders, true}};

void TheTitleAsItIsEndsTheMatch() {
    Match m;
    Start(m, StillLoading);
    Leave(3, Loading);
    CHECK(m.winner != nullptr);
}

void WhoLeavesEarlyDecidesNothing() {
    for (const u64 state : {Loading, Warmup}) {
        for (const size_t who : {0, 3}) {
            Match m;
            Start(m, StillLoading);
            Leave(who, state);
            CHECK(m.checks == 0 && m.winner == nullptr);
            Begin();
            CHECK(m.winner == nullptr);
        }
    }
}

void ATeamThatIsGoneLosesWhenTheMatchBegins() {
    Match attackers;
    Start(attackers, {{Attackers, false}, {Defenders, true}});
    Leave(0, Loading);
    CHECK(attackers.winner == nullptr);
    Begin();
    CHECK(attackers.winner != nullptr && attackers.winner[0] == 'd');

    Match defenders;
    Start(defenders, {{Attackers, true}, {Defenders, false}});
    Leave(1, Loading);
    Begin();
    CHECK(defenders.winner != nullptr && defenders.winner[0] == 'a');

    // Somebody still loading at that moment does not lose for it.
    Match late;
    Start(late, StillLoading);
    Leave(3, Loading);
    Begin(false);
    CHECK(late.winner == nullptr);
}

void AfterTheBeginningItIsAsBefore() {
    for (const u64 state : {Official, PostMatch}) {
        Match m;
        Start(m, {{Attackers, true}, {Defenders, true}});
        Begin();
        CHECK(m.checks == 0);
        Leave(1, state);
        CHECK(m.checks == 1 && m.winner != nullptr && m.winner[0] == 'a');
    }
}

void OtherMatchesAreLeftAlone() {
    // Against the guards.
    Match guards;
    guards.pvp = false;
    Start(guards, StillLoading);
    Leave(3, Loading);
    CHECK(guards.checks == 1);

    // Nobody left: a match begun with one team empty goes on, as before.
    Match alone;
    Start(alone, {{Attackers, true}});
    Begin();
    CHECK(alone.checks == 0);

    // Who left did so in an earlier match, whose game mode was at the same address.
    Match again;
    Start(again, StillLoading, 1);
    Leave(0, Loading);
    Start(again, {{Attackers, true}}, 2);
    Begin();
    CHECK(again.checks == 0);

    // Another kind of match, with a check of its own.
    Match other;
    Start(other, StillLoading);
    Leave(3, Loading);
    other.table[VirtualCheckTeams / 8] = reinterpret_cast<void*>(TitleCheck);
    other.players.resize(1);
    Begin();
    CHECK(other.checks == 0);
}

void AnotherBuildIsLeftAlone() {
    for (const u32 at : {LeaveAt + 24, BeginAt, Spare + 3}) {
        image[at] ^= 0x55;
        std::vector<u8> before(image + 0x378b000, image + 0x379d000);
        CHECK(!Apply({image, ImageSize}));
        CHECK(std::equal(before.begin(), before.end(), image + 0x378b000));
        image[at] ^= 0x55;
    }
    CHECK(!Apply({image, 0x1000}));
}

} // namespace

int main() {
    MakeImage();
    TheTitleAsItIsEndsTheMatch();
    AnotherBuildIsLeftAlone();
    CHECK(Apply({image, ImageSize}));
    WhoLeavesEarlyDecidesNothing();
    ATeamThatIsGoneLosesWhenTheMatchBegins();
    AfterTheBeginningItIsAsBefore();
    OtherMatchesAreLeftAlone();
    if (failures == 0) {
        std::printf("title checks passed\n");
    }
    return failures != 0;
}
