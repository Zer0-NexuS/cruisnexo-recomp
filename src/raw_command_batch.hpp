#pragma once
#include "gpu_raw_commands.hpp"
#include "vulkan_transfer.hpp"
#include "raw_wave_versions.hpp"
#include <array>
struct RawCommandBatch {
 struct Patch {uint32_t gpu_offset,source_offset,count;};
 std::vector<uint32_t> input,resource_words;
 std::vector<Patch> patches;
 std::vector<VulkanInputPatch> resources()const{
  std::vector<VulkanInputPatch> out;out.reserve(patches.size());
  for(auto p:patches)out.push_back({p.gpu_offset,std::span<const uint32_t>(resource_words).subspan(p.source_offset,p.count)});
  return out;
 }
};
// Packages raw packets/resources only. Geometry, palette decoding and graphics
// computations remain GPU kernels. The caller holds Wave RAM read-only until
// this task completes; the returned batch owns every submitted byte.
inline RawCommandBatch pack_raw_commands(std::vector<gpu_raw::Command> commands,std::vector<std::array<uint32_t,512>> palettes,std::array<bool,4096> dirty,std::span<const uint32_t> wave,bool initialized,RawWaveVersions versions={}){
 constexpr uint32_t wave_base=2*1024*1024;
 if(commands.empty()||commands.size()>256||wave.size()!=4096*1024)throw GraphicsDependency("Invalid raw packing input");
 RawCommandBatch out;out.input.resize(16);out.input.reserve(16+commands.size()*64+palettes.size()*512);
 out.input[0]=uint32_t(commands.size());out.input[2]=initialized?0xffffffffu:0u;out.input[5]=initialized?1:0;out.input[6]=2048;out.input[7]=initialized?1:0;
 const uint32_t palette_base=16+uint32_t(commands.size())*64;
 const uint32_t table_base=palette_base+uint32_t(palettes.size())*512;
 for(auto command:commands){
  if(command[56]==0&&command[52]>=palettes.size())throw GraphicsDependency("Missing raw palette resource");
  if(command[56]==0&&(command[13]&2u)){
   if(command[54]>=versions.tables.size())throw GraphicsDependency("Missing Wave RAM epoch");
   command[54]=table_base+command[54]*RawWaveVersions::pages;
  }
  command[52]=palette_base+command[52]*512;out.input.insert(out.input.end(),command.begin(),command.end());
 }
 for(const auto& palette:palettes)out.input.insert(out.input.end(),palette.begin(),palette.end());
 for(const auto& table:versions.tables)out.input.insert(out.input.end(),table.begin(),table.end());
 if(out.input.size()>wave_base)throw GraphicsDependency("Raw Vulkan command arena exhausted");
 for(size_t page=0;page<dirty.size();){
  if(!dirty[page]){++page;continue;}const size_t first=page;while(page<dirty.size()&&dirty[page])++page;
  const auto begin=uint32_t(first*1024),count=uint32_t((page-first)*1024),source=uint32_t(out.resource_words.size());
  out.resource_words.insert(out.resource_words.end(),wave.begin()+begin,wave.begin()+begin+count);
  out.patches.push_back({wave_base+begin,source,count});
 }
 if(!versions.words.empty()){
  if(versions.words.size()>RawWaveVersions::max_versions*RawWaveVersions::page_words)throw GraphicsDependency("Wave resource version arena exhausted");
  const auto source=uint32_t(out.resource_words.size());
  out.resource_words.insert(out.resource_words.end(),versions.words.begin(),versions.words.end());
  out.patches.push_back({RawWaveVersions::version_base,source,uint32_t(versions.words.size())});
 }
 return out;
}
