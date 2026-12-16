#pragma once
#include "asset_sha256.hpp"
#include "native_asset_manifest.hpp"
#include <chrono>
struct NativeAssetPreflight {uint32_t verified_files=0;uint64_t verified_bytes=0;double wall_seconds=0;};
inline NativeAssetPreflight verify_native_assets(const std::filesystem::path& directory){
 const auto start=std::chrono::steady_clock::now();NativeAssetPreflight result;
 for(const auto& asset:native_asset_manifest){
  const auto path=directory/asset.name;
  if(!std::filesystem::is_regular_file(path)||std::filesystem::file_size(path)!=asset.bytes)throw std::runtime_error(std::string("Missing or invalid game asset: ")+asset.name);
  if(AssetSha256::file(path)!=asset.sha256)throw std::runtime_error(std::string("Game asset integrity check failed: ")+asset.name);
  ++result.verified_files;result.verified_bytes+=asset.bytes;
 }
 result.wall_seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();return result;
}
