// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

#include "core/vr/gun_touch.h"

namespace Core::Vr::FullVr {

/// Where the pieces are on every gun of the players, by the gun's class: measured by us on the
/// models as they are drawn (centimetres in the gun's own axes, see GunShape).
// clang-format off
inline constexpr std::array<GunShape, 47> GunShapes{{
    {u"BP_Weapon_AK47_C", true, false, false, false, {{16.7f, -2.5f, 0.0f}, {54.6f, 2.5f, 4.5f}}, true, {{9.1f, -1.3f, -17.7f}, {25.1f, 1.3f, -1.0f}}, true, {{10.1f, -1.3f, 4.9f}, {19.2f, 4.4f, 8.9f}}, {17.4f, 3.9f, 6.3f}, 24.5f, 34.5f, 0.0f},
    {u"BP_Weapon_AK47_Chrome_C", true, false, false, false, {{16.7f, -2.5f, 0.0f}, {54.6f, 2.5f, 4.5f}}, true, {{9.1f, -1.3f, -17.7f}, {25.1f, 1.3f, -1.0f}}, true, {{10.1f, -1.3f, 4.9f}, {19.2f, 4.4f, 8.9f}}, {17.4f, 3.9f, 6.3f}, 24.5f, 34.5f, 0.0f},
    {u"BP_Weapon_AK74u_C", true, false, false, false, {{10.6f, -2.5f, -3.0f}, {35.4f, 2.5f, 4.7f}}, true, {{10.8f, -1.5f, -8.2f}, {17.8f, 1.5f, -3.0f}}, true, {{8.9f, -0.9f, 4.0f}, {25.0f, 4.0f, 7.7f}}, {18.6f, 3.6f, 5.8f}, 25.5f, 28.5f, -1.0f},
    {u"BP_Weapon_AK74u_Nova_C", true, false, false, false, {{10.6f, -2.5f, -3.0f}, {35.4f, 2.5f, 4.7f}}, true, {{10.8f, -1.5f, -8.2f}, {17.8f, 1.5f, -3.0f}}, true, {{8.9f, -0.9f, 4.0f}, {25.0f, 4.0f, 7.7f}}, {18.6f, 3.6f, 5.8f}, 25.5f, 28.5f, -1.0f},
    {u"BP_Weapon_BerettaM12_C", true, false, true, false, {{6.7f, -2.5f, -0.9f}, {25.2f, 2.5f, 5.7f}}, true, {{8.4f, -0.8f, -9.8f}, {11.9f, 0.8f, -1.0f}}, true, {{0.8f, -3.4f, 4.1f}, {12.1f, 1.4f, 7.8f}}, {8.8f, -2.9f, 7.3f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_ClassicAug_C", true, false, true, false, {{9.0f, -2.5f, -4.3f}, {31.8f, 2.5f, 5.8f}}, true, {{-15.4f, -1.5f, -9.8f}, {-8.4f, 1.5f, -4.3f}}, true, {{2.5f, -4.4f, 4.5f}, {17.7f, -1.3f, 7.7f}}, {15.6f, -3.8f, 7.1f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_Colt1911_C", false, false, true, false, {{-5.0f, -2.5f, -8.2f}, {10.0f, 2.5f, 2.5f}}, false, {}, true, {{-3.2f, -1.4f, 1.4f}, {17.5f, 1.4f, 5.7f}}, {-0.7f, 0.0f, 4.7f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_DesertEagle_C", false, false, true, false, {{-5.0f, -2.5f, -6.4f}, {10.0f, 2.5f, 2.5f}}, false, {}, true, {{-4.4f, -1.7f, 2.5f}, {15.5f, 1.7f, 6.8f}}, {-1.9f, 0.0f, 5.8f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_DesertEagleGold_C", false, false, true, false, {{-5.0f, -2.5f, -6.4f}, {10.0f, 2.5f, 2.5f}}, false, {}, true, {{-4.4f, -1.7f, 2.5f}, {15.5f, 1.7f, 6.8f}}, {-1.9f, 0.0f, 5.8f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_FNP90_C", true, false, false, true, {{3.8f, -2.5f, -5.2f}, {20.5f, 2.5f, 4.2f}}, true, {{-14.9f, -2.4f, 4.8f}, {12.6f, 2.4f, 8.6f}}, true, {{2.7f, -2.9f, 2.4f}, {15.4f, 2.9f, 4.8f}}, {14.4f, 0.0f, 3.5f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_FamasG2_C", true, false, false, false, {{9.0f, -2.5f, 0.0f}, {41.5f, 2.5f, 5.9f}}, true, {{-15.1f, -1.0f, -7.5f}, {-9.6f, 1.0f, -1.0f}}, true, {{-19.3f, -0.4f, 5.8f}, {14.6f, 1.1f, 12.4f}}, {11.4f, 0.0f, 11.9f}, 19.5f, 24.5f, 0.0f},
    {u"BP_Weapon_G36k_Custom_C", true, false, false, false, {{15.8f, -2.5f, -4.2f}, {44.4f, 2.5f, 5.7f}}, true, {{8.8f, -1.5f, -9.2f}, {15.8f, 1.5f, -4.2f}}, true, {{18.0f, -0.7f, 8.0f}, {24.0f, 0.7f, 8.6f}}, {20.3f, 0.0f, 8.3f}, 31.5f, 32.5f, -0.4f},
    {u"BP_Weapon_G36k_C", true, false, false, false, {{13.4f, -2.5f, 0.0f}, {44.4f, 2.5f, 5.7f}}, true, {{8.8f, -1.5f, -9.2f}, {15.8f, 1.5f, -1.0f}}, true, {{17.9f, -0.7f, 8.0f}, {23.2f, 0.7f, 8.6f}}, {19.9f, 0.0f, 8.2f}, 21.5f, 24.5f, 0.0f},
    {u"BP_Weapon_Glock17_C", false, false, false, false, {{-5.0f, -2.5f, -6.5f}, {10.0f, 2.5f, 2.5f}}, false, {}, true, {{-3.4f, -1.2f, 1.9f}, {14.3f, 1.2f, 5.3f}}, {-0.9f, 0.0f, 4.3f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_GlockMicroRoni_C", true, false, false, false, {{3.3f, -2.5f, -3.9f}, {23.3f, 2.5f, 4.2f}}, true, {{-5.6f, -1.4f, -9.6f}, {3.6f, 1.4f, -3.9f}}, true, {{-5.9f, -4.5f, 3.4f}, {19.0f, 4.5f, 6.0f}}, {-3.4f, 0.0f, 5.0f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_HoneyBadger_C", true, false, false, false, {{16.4f, -2.5f, 0.0f}, {50.6f, 2.5f, 7.6f}}, true, {{8.9f, -1.7f, -12.4f}, {16.4f, 1.7f, -1.0f}}, true, {{-3.3f, -3.1f, 9.9f}, {9.1f, 3.1f, 10.7f}}, {-2.4f, 0.0f, 10.4f}, 22.5f, 33.5f, 0.0f},
    {u"BP_Weapon_KSG12_C", true, true, false, false, {{9.0f, -2.5f, -5.5f}, {44.5f, 2.5f, 9.2f}}, false, {}, true, {{7.8f, -3.4f, -10.5f}, {39.6f, 3.4f, 10.8f}}, {23.7f, 0.0f, -6.0f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_M15_C", true, false, true, false, {{15.3f, -2.5f, 0.0f}, {54.7f, 2.5f, 6.4f}}, true, {{8.7f, -1.0f, -12.8f}, {17.0f, 1.0f, -1.0f}}, true, {{-3.0f, -2.3f, 8.3f}, {10.8f, 2.4f, 9.4f}}, {-2.1f, -0.9f, 8.9f}, 20.5f, 35.5f, 0.0f},
    {u"BP_Weapon_M15CQB_C", true, false, true, false, {{15.2f, -2.5f, 0.0f}, {38.0f, 2.5f, 6.4f}}, true, {{8.7f, -1.0f, -12.8f}, {17.0f, 1.0f, -1.0f}}, true, {{-3.0f, -2.3f, 8.3f}, {10.8f, 2.4f, 9.4f}}, {-2.1f, -0.9f, 8.9f}, 20.5f, 33.5f, 0.0f},
    {u"BP_Weapon_M1A_C", true, false, true, false, {{22.0f, -2.5f, -2.2f}, {60.0f, 2.5f, 4.4f}}, true, {{13.6f, -1.2f, -6.2f}, {22.0f, 1.2f, -2.2f}}, true, {{16.0f, -3.2f, 1.8f}, {39.7f, 1.3f, 6.0f}}, {20.0f, -2.4f, 3.0f}, 27.5f, 46.5f, 0.2f},
    {u"BP_Weapon_M1A_Gold_C", true, false, true, false, {{22.0f, -2.5f, -2.2f}, {60.0f, 2.5f, 4.4f}}, true, {{13.6f, -1.2f, -6.2f}, {22.0f, 1.2f, -2.2f}}, true, {{16.0f, -3.2f, 1.8f}, {39.7f, 1.3f, 6.0f}}, {20.0f, -2.4f, 3.0f}, 27.5f, 46.5f, 0.2f},
    {u"BP_Weapon_MP5_C", true, false, false, false, {{9.5f, -2.5f, 0.0f}, {36.7f, 2.5f, 7.3f}}, true, {{11.0f, -1.3f, -11.5f}, {20.0f, 1.3f, -1.0f}}, true, {{20.0f, -2.3f, 9.1f}, {27.3f, 0.8f, 10.6f}}, {25.9f, -1.4f, 10.0f}, 23.5f, 30.5f, 2.2f},
    {u"BP_Weapon_MP5_Custom_C", true, false, false, false, {{20.0f, -2.5f, -3.1f}, {36.7f, 2.5f, 7.3f}}, true, {{11.0f, -1.3f, -11.5f}, {20.0f, 1.3f, -3.1f}}, true, {{20.0f, -2.3f, 9.1f}, {27.3f, 0.8f, 10.6f}}, {25.9f, -1.4f, 10.0f}, 23.5f, 30.5f, 0.0f},
    {u"BP_Weapon_MP9_C", true, false, true, false, {{7.1f, -2.5f, -4.4f}, {17.9f, 2.5f, 4.1f}}, true, {{-2.4f, -1.6f, -16.4f}, {1.4f, 1.6f, -4.4f}}, true, {{-6.1f, -3.5f, 3.3f}, {9.8f, 1.1f, 6.6f}}, {2.4f, -3.4f, 5.3f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_MeikoZS_C", true, false, false, false, {{9.5f, -2.5f, 0.0f}, {36.7f, 2.5f, 7.3f}}, true, {{11.0f, -1.3f, -11.5f}, {20.0f, 1.3f, -1.0f}}, true, {{20.0f, -2.3f, 9.1f}, {27.3f, 0.8f, 10.6f}}, {25.9f, -1.4f, 10.0f}, 23.5f, 30.5f, 2.2f},
    {u"BP_Weapon_OkoroVolkov_C", true, false, false, false, {{16.7f, -2.5f, 0.0f}, {54.6f, 2.5f, 4.5f}}, true, {{9.1f, -1.3f, -17.7f}, {25.1f, 1.3f, -1.0f}}, true, {{10.1f, -1.3f, 4.9f}, {19.2f, 4.4f, 8.9f}}, {17.4f, 3.9f, 6.3f}, 24.5f, 34.5f, 0.0f},
    {u"BP_Weapon_Python_C", false, false, true, false, {{-5.0f, -2.5f, -6.0f}, {10.0f, 2.5f, 2.5f}}, false, {}, false, {}, {}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_Python_Blue_C", false, false, true, false, {{-5.0f, -2.5f, -6.0f}, {10.0f, 2.5f, 2.5f}}, false, {}, false, {}, {}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_ReinaVector_C", true, false, true, false, {{9.8f, -2.5f, -6.3f}, {35.6f, 2.5f, -0.2f}}, true, {{11.3f, -1.5f, -14.5f}, {19.2f, 1.5f, -6.3f}}, true, {{20.7f, -3.8f, 1.2f}, {28.4f, -0.6f, 2.1f}}, {26.5f, -3.1f, 1.5f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_Remington_C", true, true, false, false, {{9.0f, -2.5f, -0.7f}, {60.0f, 2.5f, 5.8f}}, false, {}, true, {{20.2f, -2.7f, -0.1f}, {49.9f, 2.7f, 5.5f}}, {35.0f, 0.0f, 2.4f}, 32.5f, 45.5f, 0.0f},
    {u"BP_Weapon_SCAR_C", true, false, false, true, {{16.1f, -2.5f, 0.0f}, {59.2f, 2.5f, 7.4f}}, true, {{10.1f, -1.3f, -6.1f}, {17.1f, 1.3f, -1.0f}}, true, {{6.6f, -4.7f, 6.7f}, {34.7f, 4.7f, 11.5f}}, {21.7f, 0.0f, 10.4f}, 23.5f, 33.5f, 0.0f},
    {u"BP_Weapon_SE_FNP90_C", true, false, false, true, {{3.8f, -2.5f, -5.2f}, {25.5f, 2.5f, 4.2f}}, true, {{-14.9f, -2.4f, 4.8f}, {12.6f, 2.4f, 8.6f}}, true, {{2.9f, -3.2f, 2.2f}, {16.8f, 3.2f, 4.7f}}, {16.0f, 0.0f, 3.4f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_SPAS_C", true, true, false, false, {{9.0f, -2.5f, -0.1f}, {60.0f, 2.5f, 5.8f}}, false, {}, true, {{29.3f, -2.7f, -1.4f}, {57.8f, 2.7f, 6.2f}}, {43.5f, 0.0f, 1.1f}, 33.5f, 49.5f, 0.0f},
    {u"BP_Weapon_Saiga_C", true, false, false, false, {{18.0f, -2.5f, 0.0f}, {60.0f, 2.5f, 4.3f}}, true, {{12.3f, -1.5f, -10.9f}, {19.3f, 1.5f, -1.0f}}, true, {{10.8f, 0.0f, 4.7f}, {19.1f, 3.7f, 7.7f}}, {18.6f, 3.6f, 5.4f}, 25.5f, 35.5f, 0.0f},
    {u"BP_Weapon_SaulX-75CQB_C", true, false, true, false, {{15.2f, -2.5f, 0.0f}, {38.0f, 2.5f, 6.4f}}, true, {{7.6f, -1.3f, -14.6f}, {17.2f, 1.3f, -1.0f}}, true, {{-3.0f, -2.3f, 8.3f}, {6.4f, 2.4f, 9.4f}}, {-2.2f, -0.9f, 8.9f}, 21.5f, 33.5f, 0.0f},
    {u"BP_Weapon_SawedOff_C", true, true, false, false, {{9.0f, -2.5f, -6.7f}, {33.0f, 2.5f, 5.3f}}, false, {}, true, {{18.3f, -1.5f, -9.4f}, {29.9f, 1.5f, 6.8f}}, {24.1f, 0.0f, -4.9f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_Scorpion_C", true, false, false, false, {{10.6f, -2.5f, -0.6f}, {28.2f, 2.5f, 5.0f}}, true, {{7.6f, -1.5f, -8.0f}, {14.6f, 1.5f, -1.0f}}, true, {{21.3f, -2.4f, 7.2f}, {22.4f, 2.4f, 8.0f}}, {21.6f, 0.0f, 7.6f}, 19.5f, 21.5f, 0.0f},
    {u"BP_Weapon_Scorpion_Shdw_C", true, false, false, false, {{10.6f, -2.5f, -0.6f}, {34.6f, 2.5f, 5.0f}}, true, {{7.6f, -1.5f, -8.0f}, {14.6f, 1.5f, -1.0f}}, true, {{21.3f, -2.8f, 7.2f}, {22.4f, 2.8f, 8.0f}}, {21.8f, 0.0f, 7.6f}, 19.5f, 21.5f, 0.0f},
    {u"BP_Weapon_Sten_C", true, false, true, false, {{9.0f, -2.5f, 0.0f}, {46.8f, 2.5f, 6.8f}}, true, {{20.8f, -14.6f, 0.8f}, {27.8f, -11.6f, 12.8f}}, true, {{8.5f, -1.7f, 5.2f}, {27.1f, 3.5f, 9.2f}}, {17.1f, 3.1f, 8.7f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_Sten_Gold_C", true, false, true, false, {{9.0f, -2.5f, 0.0f}, {46.8f, 2.5f, 6.8f}}, true, {{20.8f, -14.6f, 0.8f}, {27.8f, -11.6f, 12.8f}}, true, {{8.5f, -1.7f, 5.2f}, {27.1f, 3.5f, 9.2f}}, {17.1f, 3.1f, 8.7f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_Steyr_C", true, false, true, false, {{5.6f, -2.5f, -2.1f}, {35.5f, 2.5f, 5.1f}}, true, {{-16.4f, -1.5f, -10.7f}, {-9.4f, 1.5f, -2.1f}}, true, {{4.1f, -4.4f, 4.2f}, {17.7f, -0.9f, 7.4f}}, {15.7f, -3.9f, 6.7f}, 15.5f, 31.5f, 1.3f},
    {u"BP_Weapon_TC1_C", true, false, false, false, {{9.0f, -2.5f, -4.7f}, {49.0f, 2.5f, 4.3f}}, true, {{6.7f, -1.1f, 7.4f}, {25.2f, 1.1f, 11.8f}}, false, {}, {}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_TC1_Blue_C", true, false, false, false, {{9.0f, -2.5f, -4.7f}, {49.0f, 2.5f, 4.3f}}, true, {{6.7f, -1.1f, 7.4f}, {25.2f, 1.1f, 11.8f}}, false, {}, {}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_USP_C", false, false, true, false, {{-5.0f, -2.5f, -6.4f}, {10.0f, 2.5f, 2.5f}}, false, {}, true, {{-4.8f, -1.6f, 1.5f}, {18.0f, 1.7f, 5.8f}}, {-2.3f, 0.0f, 4.8f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_USP_Chrome_C", false, false, true, false, {{-5.0f, -2.5f, -6.4f}, {10.0f, 2.5f, 2.5f}}, false, {}, true, {{-4.8f, -1.6f, 1.5f}, {18.0f, 1.7f, 5.8f}}, {-2.3f, 0.0f, 4.8f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_Vector_C", true, false, true, false, {{9.8f, -2.5f, -6.3f}, {35.6f, 2.5f, -0.2f}}, true, {{11.3f, -1.5f, -14.5f}, {19.2f, 1.5f, -6.3f}}, true, {{20.7f, -3.8f, 1.2f}, {28.4f, -0.6f, 2.1f}}, {26.5f, -3.1f, 1.5f}, 0.0f, 0.0f, 0.0f},
    {u"BP_Weapon_Vector_Gold_C", true, false, true, false, {{9.8f, -2.5f, -6.3f}, {35.6f, 2.5f, -0.2f}}, true, {{11.3f, -1.5f, -14.5f}, {19.2f, 1.5f, -6.3f}}, true, {{20.7f, -3.8f, 1.2f}, {28.4f, -0.6f, 2.1f}}, {26.5f, -3.1f, 1.5f}, 0.0f, 0.0f, 0.0f},
}};
// clang-format on

} // namespace Core::Vr::FullVr
