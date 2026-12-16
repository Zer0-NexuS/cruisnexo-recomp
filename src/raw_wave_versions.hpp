#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

// Copy-on-write resource storage only. Texture interpretation remains on GPU.
// Each draw epoch sees the exact Wave RAM bytes present when it was submitted.
struct RawWaveVersions {
 static constexpr uint32_t pages=4096,page_words=1024,wave_base=2*1024*1024;
 static constexpr uint32_t version_base=wave_base+pages*page_words,max_versions=2048;
 using Table=std::array<uint32_t,pages>;
 std::vector<Table> tables;
 std::vector<uint32_t> words;
 std::array<bool,pages> live_readers{};
 bool epoch_current=false;
 uint32_t draw_epoch(){
  if(!epoch_current){
   if(tables.size()>=256)throw std::runtime_error("Wave resource epoch capacity exceeded");
   auto& table=tables.emplace_back();
   for(uint32_t page=0;page<pages;++page)table[page]=wave_base+page*page_words;
   live_readers.fill(true);
   epoch_current=true;
  }
  return uint32_t(tables.size()-1);
 }
 bool needs_copy(uint32_t page)const{
  if(page>=pages)throw std::out_of_range("Wave resource page");
  return live_readers[page];
 }
 bool can_write(uint32_t page)const{return words.size()/page_words<max_versions||!needs_copy(page);}
 bool before_write(uint32_t page,std::span<const uint32_t> wave){
  if(wave.size()!=pages*page_words)throw std::invalid_argument("Wave resource size");
  epoch_current=false;
  if(!needs_copy(page))return false;
  if(!can_write(page))throw std::runtime_error("Wave resource versions require submission");
  const auto live=wave_base+page*page_words,version=version_base+uint32_t(words.size());
  const auto start=wave.begin()+page*page_words;
  words.insert(words.end(),start,start+page_words);
  for(auto& table:tables)if(table[page]==live)table[page]=version;
  live_readers[page]=false;
  return true;
 }
};
