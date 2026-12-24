// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "core/vr/hands_only.h"

namespace {

using namespace Core::Vr::HandsOnly;

// A contractor's skeleton, shortened.
const std::vector<std::string> Names{
    "root_ue",    "pelvis_ue",  "c_chest_ue",         "l_shoulder_ue",      "l_loarm_ue",
    "l_hand_ue",  "l_index_ue", "l_loarm_1_twist_ue", "c_head_ue",          "r_shoulder_ue",
    "r_loarm_ue", "r_hand_ue",  "r_weapon_ue",        "r_loarm_1_twist_ue", "l_foot_ue"};
const std::vector<s32> Parents{-1, 0, 1, 2, 3, 4, 5, 4, 2, 2, 9, 10, 11, 10, 1};

TEST(HandsOnly, KeepsHandsAndWristsAndFoldsTheRestIntoThem) {
    const std::vector<s16> expected{13, 13, 13, 7, 7, -1, -1, -1, 13, 13, 13, -1, -1, -1, 13};
    EXPECT_EQ(Folds(Names, Parents), expected);
}

TEST(HandsOnly, LeavesAnotherSkeletonAlone) {
    auto names = Names;
    names[13] = "tail";
    EXPECT_TRUE(Folds(names, Parents).empty());
    auto parents = Parents;
    parents[4] = 9;
    EXPECT_TRUE(Folds(Names, parents).empty());
}

TEST(HandsOnly, AFoldedBoneIsAPointAtTheWrist) {
    const auto folds = Folds(Names, Parents);
    std::vector<float> matrices(Names.size() * MatrixFloats, 2.0f);
    std::vector<float> transforms(Names.size() * TransformFloats);
    for (size_t i = 0; i < transforms.size(); ++i) {
        transforms[i] = static_cast<float>(i);
    }
    Fold(matrices, transforms, folds);
    for (size_t i = 0; i < Names.size(); ++i) {
        for (size_t f = 0; f < MatrixFloats; ++f) {
            const float place = static_cast<float>(folds[i] * 12 + 4 + (f - 12));
            const float expected = folds[i] < 0 ? 2.0f : f < 12 ? 0.0f : f < 15 ? place : 1.0f;
            EXPECT_EQ(matrices[i * MatrixFloats + f], expected) << i << " " << f;
        }
    }
}

TEST(HandsOnly, TouchesNothingWhenTheCountsDiffer) {
    const auto folds = Folds(Names, Parents);
    std::vector<float> matrices((Names.size() - 1) * MatrixFloats, 2.0f);
    const std::vector<float> transforms(Names.size() * TransformFloats);
    Fold(matrices, transforms, folds);
    EXPECT_EQ(matrices, std::vector<float>(matrices.size(), 2.0f));
}

} // namespace
