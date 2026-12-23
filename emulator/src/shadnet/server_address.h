// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "common/types.h"

namespace ShadNet {

// "host[:port]" is on port 31313 unless it says otherwise, "ws://host[:port]" on port 80; the
// scheme stays in the returned host. Of the five ports an older launcher wrote the first counts,
// and what follows a '/' does not. Nothing for a port that is none.
inline std::optional<std::pair<std::string, u16>> ParseServerAddress(std::string_view address) {
    constexpr std::string_view Scheme = "ws://";
    const std::string_view scheme = address.starts_with(Scheme) ? Scheme : std::string_view{};
    address.remove_prefix(scheme.size());
    address = address.substr(0, address.find('/'));
    const auto colon = address.find(':');
    u16 port = scheme.empty() ? 31313 : 80;
    if (colon != std::string_view::npos) {
        std::string_view text = address.substr(colon + 1);
        text = text.substr(0, text.find(':'));
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), port);
        if (error != std::errc{} || end != text.data() + text.size() || port == 0) {
            return std::nullopt;
        }
    }
    const std::string_view host = address.substr(0, colon);
    if (host.empty()) {
        return std::nullopt;
    }
    return std::pair{std::string{scheme}.append(host), port};
}

} // namespace ShadNet
