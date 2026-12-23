// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include "shadnet/server_address.h"

using ShadNet::ParseServerAddress;

TEST(ServerAddress, EveryFormTheLauncherKnows) {
    const auto is = [](std::string_view address, std::string_view host, u16 port) {
        const auto parsed = ParseServerAddress(address);
        ASSERT_TRUE(parsed) << address;
        EXPECT_EQ(parsed->first, host) << address;
        EXPECT_EQ(parsed->second, port) << address;
    };
    is("play.example", "play.example", 31313);
    is("play.example:40001", "play.example", 40001);
    is("ws://play.example", "ws://play.example", 80);
    is("ws://play.example:8787", "ws://play.example", 8787);
    is("box.example:40001:40002:40003:40004:40005", "box.example", 40001);
    is("box.example:40001:40002:40003:40004:40005/eu.example:9000,us.example", "box.example",
       40001);
    is("play.example/relay.example:9000", "play.example", 31313);
}

TEST(ServerAddress, WhatIsNoAddress) {
    for (const auto* address : {"", "ws://", ":31313", "play.example:", "play.example:x",
                                "play.example:0", "play.example:70000", "play.example:80a"}) {
        EXPECT_FALSE(ParseServerAddress(address)) << address;
    }
}
