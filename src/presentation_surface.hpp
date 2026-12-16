// Separate high-resolution color/depth storage. Guest framebuffer reads retain
// the original hardware layout and never consume this presentation surface.
#pragma once
#include "zeus_adapter.hpp"
#include <vector>
#include <fstream>
#include <filesystem>

class PresentationSurface {
public:
 static constexpr uint32_t native_pitch=512,native_height=400;
 static constexpr uint32_t native_rows=WAVERAM1_HEIGHT*2;
 static constexpr uint32_t width=1920,height=1080,display_width=1920;
 static constexpr uint32_t legacy_width=1440,side_extension=(width-legacy_width)/2;
 static constexpr uint32_t storage_rows=(native_rows*height+native_height-1)/native_height;
 std::vector<uint32_t> color;
 std::vector<int32_t> depth;
 uint64_t triangles=0,pixels=0,clears=0,writes=0;
 uint64_t world_draws=0,hud_draws=0,world_left_samples=0,world_right_samples=0;
 uint64_t backdrops=0;
 enum class Scene:uint8_t {Unknown,Menu,Race,Results=6};
 std::array<Scene,native_rows> scenes{};
 void note_scene(uint32_t base,bool menu,bool sky){
  if(base%native_pitch||base>=native_pitch*native_rows)throw GraphicsDependency("Invalid presentation scene origin");
  auto& value=scenes[base/native_pitch];
  if(menu)value=Scene::Menu;else if(sky&&value!=Scene::Menu&&value!=Scene::Results)value=Scene::Race;
 }
 void note_results(uint32_t base){auto& value=scenes.at(base/native_pitch);if(value!=Scene::Menu)value=Scene::Results;}
 Scene scene(uint32_t base)const{return scenes.at(base/native_pitch);}
 static uint32_t xedge(uint32_t x){return side_extension+uint64_t(x)*legacy_width/native_pitch;}
 static uint32_t yedge(uint32_t y){return uint64_t(y)*height/native_height;}
 static constexpr float scale_x=float(legacy_width)/native_pitch;
 static constexpr float scale_y=float(height)/native_height;

 // Full-width race clears meet the projected sky at a native row boundary.
 // The world zoom moves that boundary; retain the original clear and include
 // its world-space footprint so stale color/depth cannot survive between them.
 void expand_world_clear(uint32_t first,uint32_t last,uint32_t target,uint32_t& top,uint32_t& bottom)const{
  if(target%native_pitch||target>=native_pitch*native_rows||(uint8_t(scene(target))&2)==0)return;
  const uint32_t origin=target/native_pitch;
  if(first<origin||last>origin+native_height)return;
  auto edge=[&](uint32_t row){return int64_t(yedge(origin))+int64_t(row-origin)*height*4/(native_height*3)-int64_t(height)/3;};
  top=uint32_t(std::max<int64_t>(yedge(origin),std::min<int64_t>(top,edge(first))));
  bottom=uint32_t(std::min<int64_t>(yedge(origin)+height,std::max<int64_t>(bottom,edge(last))));
 }

 explicit PresentationSurface(const PortableZeus& state)
  :color(size_t(width)*storage_rows),depth(color.size(),0xffffff){
  // Seed explicit framebuffer uploads and uncleared regions. Subsequent
  // triangles are rasterized independently at the high-resolution pixel grid.
  for(uint32_t a=0;a<native_pitch*native_rows;++a)
   write(a,state.m_frameColor[a],state.m_frameDepth[a],3);
  writes=0;
 }
 void write(uint32_t address,uint32_t rgb,int32_t z,uint8_t channels){
  if(address>=native_pitch*native_rows)throw GraphicsDependency("Presentation framebuffer write out of bounds");
  const uint32_t x=address%native_pitch,y=address/native_pitch;
  const uint32_t x0=xedge(x),x1=xedge(x+1);
  for(uint32_t row=yedge(y);row<yedge(y+1);++row){
   size_t first=size_t(row)*width+x0,last=size_t(row)*width+x1;
   if(channels&1)std::fill(color.begin()+first,color.begin()+last,rgb);
   if(channels&2)std::fill(depth.begin()+first,depth.begin()+last,z);
  }
  ++writes;
 }
 void clear(uint32_t address,uint32_t count,uint32_t rgb,int32_t z,uint32_t target=~uint32_t(0)){
  if(uint64_t(address)+count>native_pitch*native_rows)
   throw GraphicsDependency("Presentation framebuffer clear out of bounds");
  if(count>=native_pitch*native_height){
   uint32_t first=(address+native_pitch-1)/native_pitch;
   uint32_t last=(address+count-native_pitch*native_height)/native_pitch;
   if(first<=last)std::fill(scenes.begin()+first,scenes.begin()+last+1,Scene::Unknown);
  }
  while(count){
   const uint32_t x=address%native_pitch,y=address/native_pitch;
   if(!x&&count>=native_pitch){
    const uint32_t rows=count/native_pitch;
    uint32_t top=yedge(y),bottom=yedge(y+rows);
    expand_world_clear(y,y+rows,target,top,bottom);
    size_t first=size_t(top)*width,last=size_t(bottom)*width;
    std::fill(color.begin()+first,color.begin()+last,rgb);
    std::fill(depth.begin()+first,depth.begin()+last,z);
    address+=rows*native_pitch;count-=rows*native_pitch;
   }else{
    const uint32_t n=std::min(count,native_pitch-x);
    for(uint32_t row=yedge(y);row<yedge(y+1);++row){
     size_t first=size_t(row)*width+xedge(x),last=size_t(row)*width+xedge(x+n);
     std::fill(color.begin()+first,color.begin()+last,rgb);
     std::fill(depth.begin()+first,depth.begin()+last,z);
    }
    address+=n;count-=n;
   }
  }
  ++clears;
 }
 uint64_t capture(const PortableZeus& state,const std::filesystem::path& path)const{
  if(state.display.width!=native_pitch||state.display.height!=native_height||state.m_yScale!=0)
   throw GraphicsDependency("Widescreen presentation requires the verified 512x400 hardware mode");
  auto base=const_cast<PortableZeus&>(state).frame_addr_from_xy(0,0,false);
  if(base%native_pitch||uint64_t(base)+native_pitch*native_height>native_pitch*native_rows)
   throw GraphicsDependency("Unsupported 1080p scanout origin");
  const uint32_t first_row=yedge(base/native_pitch);
  if(first_row+height>storage_rows)throw GraphicsDependency("1080p scanout exceeds presentation surface");
  std::vector<char> rgb(size_t(display_width)*height*3,0);
  uint64_t hash=14695981039346656037ULL;
  for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x){
   uint32_t p=color[size_t(first_row+y)*width+x];
   size_t i=(size_t(y)*display_width+x)*3;
   rgb[i]=char(p>>16);rgb[i+1]=char(p>>8);rgb[i+2]=char(p);
   hash=(hash^(p&0xffffff))*1099511628211ULL;
  }
  std::ofstream f(path,std::ios::binary);f<<"P6\n"<<display_width<<' '<<height<<"\n255\n";
  f.write(rgb.data(),rgb.size());
  if(!f)throw GraphicsDependency("1080p capture write failed");
  return hash;
 }
};
