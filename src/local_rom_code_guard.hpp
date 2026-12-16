#pragma once
#include "asset_sha256.hpp"
#include <array>
#include <vector>
// Only hashes are distributed. Exact guard words are copied from validated
// local ROM/RAM on the first successful match, then compared without hashing.
template<size_t N> inline bool local_rom_code_matches(const std::vector<uint32_t>& ram,size_t address,const char* sha256){
 struct Local {bool ready=false;std::array<uint32_t,N> words{};};
 static thread_local Local local;
 if(address>ram.size()||N>ram.size()-address)return false;
 if(!local.ready){AssetSha256 h;h.update(std::span(reinterpret_cast<const uint8_t*>(ram.data()+address),N*4));if(h.finish()!=sha256)return false;std::copy_n(ram.data()+address,N,local.words.data());local.ready=true;}
 return std::equal(local.words.begin(),local.words.end(),ram.begin()+address);
}
