#pragma once

#include <string_view>

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3::board
{

// Centralized LilyGO T-Deck Plus (ESP32-S3) board configuration constants.
// Keeps target-specific strings and hardware budgets out of bootloader app logic.

inline constexpr std::string_view kBoardVendorName = "Gearbox6";
inline constexpr std::string_view kBoardProductName = "T-Deck Plus";
inline constexpr std::string_view kBoardHardwareLabel = "Hardware: LilyGO T-Deck Plus";
inline constexpr usize kBoardNominalPsramBytes = 8u * 1024u * 1024u;
inline constexpr u32 kBootWatchdogTimeoutMs = 15000u;

} // namespace gbx::bootloader::esp32s3::board
