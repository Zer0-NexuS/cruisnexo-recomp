#pragma once
#include "asset_sha256.hpp"
#include <chrono>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
namespace host_cache {
inline std::vector<uint8_t> read(const std::filesystem::path& p,size_t limit){
 std::ifstream f(p,std::ios::binary|std::ios::ate);const auto size=f.tellg();if(!f||size<0||uint64_t(size)>limit)return {};std::vector<uint8_t> bytes(static_cast<size_t>(size));f.seekg(0);f.read(reinterpret_cast<char*>(bytes.data()),bytes.size());return f?bytes:std::vector<uint8_t>{};
}
inline std::string digest(std::span<const uint8_t> bytes){AssetSha256 h;h.update(bytes);return h.finish();}
inline bool write(const std::filesystem::path& path,std::span<const uint8_t> bytes)noexcept{
 std::filesystem::path temporary;
 try{
  std::filesystem::create_directories(path.parent_path());temporary=path;temporary+=".tmp-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  {std::ofstream f(temporary,std::ios::binary|std::ios::trunc);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());f.close();if(!f)throw std::runtime_error("Cache write failed");}
#ifdef _WIN32
  if(!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("Cache commit failed");
#else
  std::filesystem::rename(temporary,path);
#endif
  return true;
 }catch(...){std::error_code error;if(!temporary.empty())std::filesystem::remove(temporary,error);return false;}
}
inline void append32(std::vector<uint8_t>& out,uint32_t value){for(unsigned i=0;i<4;++i)out.push_back(uint8_t(value>>(8*i)));}
inline uint32_t read32(std::span<const uint8_t> in,size_t at){if(at+4>in.size())throw std::runtime_error("Truncated cache");return uint32_t(in[at])|(uint32_t(in[at+1])<<8)|(uint32_t(in[at+2])<<16)|(uint32_t(in[at+3])<<24);}
}
