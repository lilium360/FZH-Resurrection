// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// This PC's own addresses, for players who may reach it without passing a router: those at home over
// IPv4, anybody over IPv6.

#pragma once

#include <string>
#include <vector>

#include "common/types.h"

namespace Libraries::Net {

// "192.168.1.2:3658", the network that leads to the internet first. Private addresses only.
std::vector<std::string> LocalIPv4Addresses(u16 port);
// "[2001:db8::1]:3658". Global ones only, those made to be used outside first.
std::vector<std::string> LocalIPv6Addresses(u16 port);

// The routers of the networks this PC is on: "192.168.1.1".
std::vector<std::string> Gateways();

} // namespace Libraries::Net
