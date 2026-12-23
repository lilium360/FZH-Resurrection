// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Numbers in the packets between players, little endian.

#pragma once

#include <vector>

#include "common/types.h"

namespace Core::Net::P2P {

template <typename T>
void PutNumber(std::vector<u8>& out, T value) {
    for (size_t i = 0; i < sizeof(T); ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}
inline void Put16(std::vector<u8>& out, u16 value) {
    PutNumber(out, value);
}
inline void Put32(std::vector<u8>& out, u32 value) {
    PutNumber(out, value);
}
inline void Put64(std::vector<u8>& out, u64 value) {
    PutNumber(out, value);
}

inline u16 Get16(const u8* bytes) {
    return static_cast<u16>(bytes[0] | (bytes[1] << 8));
}
inline u32 Get32(const u8* bytes) {
    return bytes[0] | (bytes[1] << 8) | (bytes[2] << 16) | (static_cast<u32>(bytes[3]) << 24);
}
inline u64 Get64(const u8* bytes) {
    return Get32(bytes) | (static_cast<u64>(Get32(bytes + 4)) << 32);
}

} // namespace Core::Net::P2P
