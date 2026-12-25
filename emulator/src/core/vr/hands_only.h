// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/types.h"

/// Hands only (SHADPS4_VR_HANDS_ONLY=1): the player's own body is drawn as two hands and wrists.
///
/// Every other bone is folded into a wrist, in the matrices the picture is drawn with and nowhere
/// else: a shot still meets the whole body, and the others see it. What a fold leaves of the skin
/// is a line from one wrist to the other, which has no area and is not drawn; at each wrist the
/// skin closes into the point it is folded to. It goes by the names of the bones, which all the
/// contractors share, whatever their gloves and sleeves are made of.
namespace Core::Vr::HandsOnly {

/// These and all that hangs from them stay: the hands, and the end of each forearm, which
/// carries the tablet.
constexpr std::array<std::string_view, 4> Kept{"l_hand_ue", "r_hand_ue", "l_loarm_1_twist_ue",
                                               "r_loarm_1_twist_ue"};
constexpr std::string_view LeftArm = "l_shoulder_ue";

/// For each bone the one whose place it is folded into, -1 for a bone that stays. Parents come
/// before their children. Empty when the skeleton is not one of a contractor.
inline std::vector<s16> Folds(std::span<const std::string> names, std::span<const s32> parents) {
    std::array<s32, Kept.size()> at{};
    for (size_t k = 0; k < Kept.size(); ++k) {
        const auto found = std::ranges::find(names, Kept[k]);
        if (found == names.end()) {
            return {};
        }
        at[k] = static_cast<s32>(found - names.begin());
    }
    std::vector<s16> folds(names.size());
    std::vector<bool> stays(names.size()), left(names.size());
    for (size_t i = 0; i < names.size(); ++i) {
        const s32 parent = parents[i];
        if (parent >= static_cast<s32>(i)) {
            return {};
        }
        stays[i] = std::ranges::find(at, static_cast<s32>(i)) != at.end() ||
                   (parent >= 0 && stays[parent]);
        left[i] = names[i] == LeftArm || (parent >= 0 && left[parent]);
        folds[i] = stays[i] ? s16{-1} : static_cast<s16>(left[i] ? at[2] : at[3]);
    }
    return folds;
}

constexpr size_t MatrixFloats = 16;    ///< four rows, the place in the last
constexpr size_t TransformFloats = 12; ///< turn, place, size, four floats each

/// `matrices`: what the skin is drawn with, one per bone; `transforms`: where the bones are.
inline void Fold(std::span<float> matrices, std::span<const float> transforms,
                 std::span<const s16> folds) {
    if (matrices.size() != folds.size() * MatrixFloats ||
        transforms.size() != folds.size() * TransformFloats) {
        return;
    }
    for (size_t i = 0; i < folds.size(); ++i) {
        if (folds[i] < 0) {
            continue;
        }
        float* m = matrices.data() + i * MatrixFloats;
        const float* place = transforms.data() + folds[i] * TransformFloats + 4;
        std::memset(m, 0, 12 * sizeof(float));
        std::memcpy(m + 12, place, 3 * sizeof(float));
        m[15] = 1.0f;
    }
}

} // namespace Core::Vr::HandsOnly
