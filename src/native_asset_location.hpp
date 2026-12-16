#pragma once
#include "native_assets.hpp"
#include <optional>
// Portable development packages may carry verified regions beside the EXE.
// ROM-free packages have no such directory and retain first-run ROM import.
inline std::optional<std::filesystem::path> bundled_native_asset_location(const std::filesystem::path& executable_directory){
 const auto regions=executable_directory/"regions";
 if(!std::filesystem::exists(regions))return std::nullopt;
 verify_native_assets(regions);
 return regions;
}
