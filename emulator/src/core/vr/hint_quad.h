// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/vr/hint_cards.h"
#include "core/vr/openxr_banner_quad.h"

namespace Core::Vr {

/// A hint card (HintCards) in the headset: a small quad layer at a place in the room, turned to the
/// eyes. Its picture and words are in resources/hint-cards.bin, the words already drawn in every
/// language of the game. What goes wrong here costs the cards, never a frame.
class HintQuad : public QuadPicture {
public:
    struct Shown {
        HintCards::Card card;
        /// The gun is in the left hand: the pictures are turned, their button is Y.
        bool left_gun{};
        Vec3 at;
        Vec3 eyes;
        /// How wide it is, metres.
        float width{0.11f};
    };

    const XrCompositionLayerBaseHeader* Layer(XrSession session, XrSpace space,
                                              const OpenXrHost::Graphics& graphics,
                                              std::mutex& queue_mutex, double now,
                                              const std::optional<Shown>& shown);

private:
    struct Piece {
        u32 width{};
        u32 height{};
        u32 channels{};
        std::vector<u8> bytes;
    };

    bool Read();
    bool Compose(const Shown& shown);

    std::map<std::string, Piece, std::less<>> pieces;
    std::string language;
    std::string on_show;
    std::optional<Vec3> place;
    double last{};
};

} // namespace Core::Vr
