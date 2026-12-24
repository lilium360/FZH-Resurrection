// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <vector>

#include <gtest/gtest.h>

#include "core/firewall_shop_list.h"

namespace {

using namespace Core::KnownTitle::FirewallShop;

std::vector<u8> Title() {
    std::vector<u8> image(0x4b7d000, 0);
    for (const Screen& s : Screens) {
        std::ranges::copy(Lea(s), image.begin() + s.at);
    }
    return image;
}

std::vector<u8> At(const std::vector<u8>& image, u32 at, size_t size) {
    return {image.begin() + at, image.begin() + at + size};
}

// The bytes that were tried in the running game on 24 December 2026: the message did not come up
// with a list on its way, and did with none.
TEST(FirewallShopList, WritesWhatWasTriedInTheGame) {
    auto image = Title();
    ASSERT_TRUE(Apply(image));
    EXPECT_EQ(At(image, 0x38e60e7, 7), (std::vector<u8>{0xe9, 0x14, 0x63, 0x29, 0x01, 0x90, 0x90}));
    EXPECT_EQ(At(image, 0x4b7c400, 27),
              (std::vector<u8>{0x66, 0x41, 0x83, 0xbd, 0x3a, 0x06, 0x00, 0x00, 0x00,
                               0x0f, 0x85, 0x99, 0xa3, 0xd6, 0xfe, 0x49, 0x8d, 0xbd,
                               0xc8, 0x02, 0x00, 0x00, 0xe9, 0xd3, 0x9c, 0xd6, 0xfe}));
    EXPECT_EQ(At(image, 0x38df476, 7), (std::vector<u8>{0xe9, 0xc5, 0xcf, 0x29, 0x01, 0x90, 0x90}));
    EXPECT_EQ(At(image, 0x4b7c440, 27),
              (std::vector<u8>{0x66, 0x41, 0x83, 0xbf, 0x3a, 0x06, 0x00, 0x00, 0x00,
                               0x0f, 0x85, 0xfb, 0x2f, 0xd6, 0xfe, 0x49, 0x8d, 0xbf,
                               0xc8, 0x02, 0x00, 0x00, 0xe9, 0x22, 0x30, 0xd6, 0xfe}));
}

TEST(FirewallShopList, LeavesAnotherBuildAlone) {
    for (const u32 other : {Screens[0].at, Screens[1].at + 3, Screens[1].spare + 26}) {
        auto image = Title();
        image[other] ^= 0x55;
        const auto before = image;
        EXPECT_FALSE(Apply(image));
        EXPECT_EQ(image, before);
    }
    std::vector<u8> small(0x1000);
    EXPECT_FALSE(Apply(small));
}

} // namespace
