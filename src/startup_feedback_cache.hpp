#pragma once
#include "host_cache_file.hpp"
#include <optional>
// Memoize only GPU-produced device feedback during deterministic startup.
// The translated initialization still executes every CPU/audio/device action.
// Every answer is chained to all raw graphics commands, palette inputs, dirty
// Wave RAM contents and preceding answers. A mismatch falls back to Vulkan.
class StartupFeedbackCache {
 struct Entry {std::string key;std::array<uint32_t,3> value;};
 std::filesystem::path path;std::string compatibility_key;AssetSha256 stream;
 std::vector<Entry> loaded,recorded;std::array<bool,4096> dirty{};std::vector<uint32_t> dirty_pages;
 std::string pending_key;bool active=false,replay=true,pending=false,saved=false,io_error=false;
 uint64_t hits=0,misses=0,hashed_bytes=0,loaded_bytes=0;
 static constexpr size_t maximum_entries=131072;
 void hash_bytes(std::span<const uint8_t> data){stream.update(data);}
 std::string current_key()const{auto copy=stream;return copy.finish();}
 void load(){
  auto b=host_cache::read(path,maximum_entries*76+256);if(b.size()<132)return;
  const size_t end=b.size()-64;auto body=std::span<const uint8_t>(b).first(end);
  if(std::string(reinterpret_cast<const char*>(b.data()),4)!="CEFB"||host_cache::read32(b,4)!=1||std::string(reinterpret_cast<const char*>(b.data()+8),64)!=compatibility_key||host_cache::digest(body)!=std::string(reinterpret_cast<const char*>(b.data()+end),64))return;
  const uint32_t n=host_cache::read32(b,72);if(n>maximum_entries||end!=76+size_t(n)*76)return;
  for(uint32_t i=0;i<n;++i){size_t at=76+size_t(i)*76;Entry e{std::string(reinterpret_cast<const char*>(b.data()+at),64),{host_cache::read32(b,at+64),host_cache::read32(b,at+68),host_cache::read32(b,at+72)}};loaded.push_back(std::move(e));}loaded_bytes=b.size();
 }
 void save(){
  std::vector<uint8_t> b{'C','E','F','B'};host_cache::append32(b,1);b.insert(b.end(),compatibility_key.begin(),compatibility_key.end());host_cache::append32(b,uint32_t(recorded.size()));
  for(const auto& e:recorded){b.insert(b.end(),e.key.begin(),e.key.end());for(auto v:e.value)host_cache::append32(b,v);}const auto checksum=host_cache::digest(b);b.insert(b.end(),checksum.begin(),checksum.end());saved=host_cache::write(path,b);io_error=!saved;
 }
public:
 bool enabled()const{return active;}
 void begin(const std::filesystem::path& directory,std::string key){
  if(active)throw std::logic_error("Startup cache already active");compatibility_key=std::move(key);if(compatibility_key.size()!=64)throw std::logic_error("Invalid startup compatibility key");
  path=directory/("startup_feedback_"+compatibility_key+".bin");stream=AssetSha256{};hash_bytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(compatibility_key.data()),compatibility_key.size()));
  try{load();}catch(...){loaded.clear();io_error=true;}
  dirty.fill(true);for(uint32_t i=0;i<4096;++i)dirty_pages.push_back(i);active=true;
 }
 void mark_dirty(uint32_t first,uint32_t last){if(!active)return;for(uint32_t p=first;p<=last;++p)if(!dirty.at(p)){dirty[p]=true;dirty_pages.push_back(p);}}
 void resources(std::span<const uint32_t> wave){
  if(!active||dirty_pages.empty())return;
  if(wave.size()!=4096*1024)throw std::logic_error("Unexpected Wave RAM size");
  std::sort(dirty_pages.begin(),dirty_pages.end());
  for(uint32_t page:dirty_pages){const std::array<uint32_t,2> header{0x57415645u,page};event(header);hash_bytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(wave.data()+size_t(page)*1024),4096));hashed_bytes+=4096;dirty[page]=false;}dirty_pages.clear();
 }
 void event(std::span<const uint32_t> words){if(active)hash_bytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(words.data()),words.size_bytes()));}
 std::optional<std::array<uint32_t,3>> lookup(uint32_t kind,uint32_t address){
  if(!active)return {};if(pending)throw std::logic_error("Nested startup query");const std::array<uint32_t,3> tag{0x51554552u,kind,address};event(tag);pending_key=current_key();pending=true;
  if(replay&&recorded.size()<loaded.size()&&loaded[recorded.size()].key==pending_key){++hits;return loaded[recorded.size()].value;}replay=false;++misses;return {};
 }
 void answer(std::array<uint32_t,3> value){
  if(!active)return;if(!pending)throw std::logic_error("Missing startup query");recorded.push_back({pending_key,value});event(value);pending=false;if(recorded.size()>maximum_entries){active=false;io_error=true;}
 }
 void finish(){
  if(!active)return;active=false;if(pending)throw std::logic_error("Incomplete startup query");
  if(hits==recorded.size()&&recorded.size()==loaded.size())return;
  try{save();}catch(...){io_error=true;}
 }
 void report(const std::filesystem::path& output)const{
  std::ofstream f(output);f<<"{\"schema\":1,\"strategy\":\"GPU_feedback_memoization_during_original_initialization\",\"queries\":"<<recorded.size()<<",\"cache_hits\":"<<hits<<",\"Vulkan_fallbacks\":"<<misses<<",\"loaded_bytes\":"<<loaded_bytes<<",\"resource_bytes_hashed\":"<<hashed_bytes<<",\"cache_saved\":"<<(saved?"true":"false")<<",\"cache_IO_error\":"<<(io_error?"true":"false")<<",\"original_CPU_audio_initialization_retained\":true,\"machine_snapshot_loaded\":false}\n";
 }
};
