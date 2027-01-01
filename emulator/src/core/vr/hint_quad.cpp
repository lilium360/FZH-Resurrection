// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <cstring>

#include <cmrc/cmrc.hpp>
#include <zlib.h>

#include "common/logging/log.h"
#include "core/emulator_settings.h"
#include "core/vr/full_vr_controls.h"
#include "core/vr/hint_quad.h"

CMRC_DECLARE(res);

namespace Core::Vr {

namespace {

constexpr u32 Width = 323;
constexpr u32 Height = 306;
constexpr u32 Bar = 9;
constexpr u32 PictureTop = 20;
constexpr u32 WordsTop = 213;
constexpr std::array<u8, 3> Board{118, 115, 110};
constexpr std::array<u8, 3> Edge{172, 205, 211};
constexpr std::array<u8, 3> Ink{242, 242, 242};

/// The game's language, by the console's, as the words are named: those the game has texts in.
std::string Language() {
    switch (EmulatorSettings.GetConsoleLanguage()) {
    case 0:
        return "ja";
    case 2:
    case 22:
        return "fr";
    case 3:
        return "es";
    case 4:
        return "de";
    case 5:
        return "it";
    case 7:
        return "pt";
    case 8:
        return "ru";
    case 9:
        return "ko";
    case 10:
        return "zh-Hant";
    case 16:
        return "pl";
    case 17:
        return "pt-BR";
    case 18:
        return "en-GB";
    case 20:
        return "es-419";
    default:
        return "en";
    }
}

} // namespace

bool HintQuad::Read() {
    const auto resources = cmrc::res::get_filesystem();
    const auto file = resources.open("src/resources/hint-cards.bin");
    constexpr std::string_view Magic = "FZHCARD1";
    if (file.size() < Magic.size() || std::memcmp(file.begin(), Magic.data(), Magic.size()) != 0) {
        return false;
    }
    std::vector<u8> all;
    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) {
        return false;
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(file.begin() + Magic.size()));
    stream.avail_in = static_cast<uInt>(file.size() - Magic.size());
    int result = Z_OK;
    while (result == Z_OK && all.size() < 64u << 20) {
        const size_t had = all.size();
        all.resize(had + (1u << 20));
        stream.next_out = all.data() + had;
        stream.avail_out = 1u << 20;
        result = inflate(&stream, Z_NO_FLUSH);
        all.resize(all.size() - stream.avail_out);
    }
    inflateEnd(&stream);
    if (result != Z_STREAM_END || all.size() < 4) {
        return false;
    }
    u32 count = 0;
    std::memcpy(&count, all.data(), 4);
    size_t at = 4;
    for (u32 i = 0; i < count; ++i) {
        if (at + 1 > all.size() || at + 1 + all[at] + 5 > all.size()) {
            return false;
        }
        std::string name{reinterpret_cast<const char*>(&all[at + 1]), all[at]};
        at += 1 + name.size();
        u16 size[2];
        std::memcpy(size, &all[at], 4);
        Piece piece{size[0], size[1], all[at + 4], {}};
        at += 5;
        const size_t bytes = size_t{piece.width} * piece.height * piece.channels;
        if (at + bytes > all.size()) {
            return false;
        }
        // (Only this language's words are kept.)
        if (name.starts_with("p/") || name.starts_with("w/" + language + "/")) {
            piece.bytes.assign(all.begin() + at, all.begin() + at + bytes);
            pieces.emplace(std::move(name), std::move(piece));
        }
        at += bytes;
    }
    return true;
}

bool HintQuad::Compose(const Shown& shown) {
    const auto picture =
        pieces.find(fmt::format("p/{}-{}", shown.card.picture, shown.left_gun ? "r" : "l"));
    const auto words = pieces.find(fmt::format("w/{}/{}", language, shown.card.words));
    if (picture == pieces.end() || words == pieces.end() || picture->second.channels != 4 ||
        words->second.channels != 1 || words->second.width != Width) {
        return false;
    }
    const auto put = [this](u32 x, u32 y, const std::array<u8, 3>& c, u32 cover) {
        u8* p = mapped + (size_t{y} * Width + x) * 4;
        for (u32 k = 0; k < 3; ++k) {
            u8& to = p[bgra ? 2 - k : k];
            to = static_cast<u8>((to * (255 - cover) + c[k] * cover) / 255);
        }
        p[3] = 255;
    };
    for (u32 y = 0; y < Height; ++y) {
        for (u32 x = 0; x < Width; ++x) {
            put(x, y, y < Bar ? Edge : Board, 255);
        }
    }
    const Piece& p = picture->second;
    for (u32 y = 0; y < p.height && y + PictureTop < Height; ++y) {
        for (u32 x = 0; x < p.width; ++x) {
            const u8* from = &p.bytes[(size_t{y} * p.width + x) * 4];
            put(x + (Width - p.width) / 2, y + PictureTop, {from[0], from[1], from[2]}, from[3]);
        }
    }
    const Piece& w = words->second;
    for (u32 y = 0; y < w.height && y + WordsTop < Height; ++y) {
        for (u32 x = 0; x < Width; ++x) {
            put(x, y + WordsTop, Ink, w.bytes[size_t{y} * Width + x]);
        }
    }
    return true;
}

const XrCompositionLayerBaseHeader* HintQuad::Layer(XrSession session, XrSpace space,
                                                    const OpenXrHost::Graphics& graphics,
                                                    std::mutex& queue_mutex, double now,
                                                    const std::optional<Shown>& shown) {
    const double dt = std::clamp(now - last, 0.0, 0.1);
    last = now;
    if (failed || !shown || space == XR_NULL_HANDLE) {
        if (!on_show.empty()) {
            LOG_INFO(Core_Vr, "Hint card: gone");
            on_show.clear();
        }
        place.reset();
        return nullptr;
    }
    if (swapchain == XR_NULL_HANDLE) {
        language = Language();
        if ((pieces.empty() && !Read()) ||
            !Create(session, graphics, queue_mutex, Width, Height, "Hint cards")) {
            Destroy(graphics, queue_mutex);
            failed = true;
            LOG_ERROR(Core_Vr, "The hint cards cannot be shown: they are left out for this run");
            return nullptr;
        }
    }
    if (submitted) {
        if (graphics.device.getFenceStatus(fence) != vk::Result::eSuccess) {
            return uploaded ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer)
                            : nullptr;
        }
        submitted = false;
    }
    const std::string name =
        fmt::format("{}, {}{}", shown->card.words, language, shown->left_gun ? ", left" : "");
    if (name != on_show || !uploaded) {
        if (!Compose(*shown) || !Upload(graphics, queue_mutex)) {
            return nullptr;
        }
        uploaded = true;
        on_show = name;
        LOG_INFO(Core_Vr, "Hint card: {} at ({:.2f} {:.2f} {:.2f}), {:.2f} m from the eyes", name,
                 shown->at.x, shown->at.y, shown->at.z, FullVr::Distance(shown->at, shown->eyes));
    }
    // It comes after the gun without shaking with it.
    const float k = place ? static_cast<float>(1.0 - std::exp(-dt / 0.08)) : 1.0f;
    place = place ? FullVr::Plus(*place, FullVr::Times(FullVr::Minus(shown->at, *place), k))
                  : shown->at;
    // A quad is seen from its +Z: that looks at the eyes, upright.
    const Vec3 to_eyes = FullVr::Minus(shown->eyes, *place);
    const float yaw = std::atan2(to_eyes.x, to_eyes.z);
    const float pitch = -std::atan2(to_eyes.y, std::hypot(to_eyes.x, to_eyes.z));
    const Quat turn = FullVr::Product({0.0f, std::sin(yaw / 2), 0.0f, std::cos(yaw / 2)},
                                      {std::sin(pitch / 2), 0.0f, 0.0f, std::cos(pitch / 2)});
    layer.layerFlags = 0;
    layer.space = space;
    layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    layer.subImage.swapchain = swapchain;
    layer.subImage.imageRect = {{0, 0},
                                {static_cast<int32_t>(Width), static_cast<int32_t>(Height)}};
    layer.subImage.imageArrayIndex = 0;
    layer.pose.orientation = {turn.x, turn.y, turn.z, turn.w};
    layer.pose.position = {place->x, place->y, place->z};
    layer.size = {shown->width, shown->width * Height / Width};
    return reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer);
}

} // namespace Core::Vr
