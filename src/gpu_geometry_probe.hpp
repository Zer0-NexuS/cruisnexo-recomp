#pragma once
#include "reference_rasterizer.hpp"
#include "zeus_model_metadata.hpp"

// Records raw inputs and independently computed reference geometry. Diagnostic
// only: callbacks observe existing calculations and never alter machine state.
class GpuGeometryProbe {
 ReferenceRasterizer& raster;
 size_t current=size_t(-1);
 uint64_t sampled_attempts=0;
 std::vector<std::pair<uint64_t,uint64_t>> windows;
 size_t per_window=128;
 unsigned stride=1;
 std::vector<size_t> window_counts;
 size_t selected_window=0;
 bool high=false;
 static uint32_t bits(float value){return std::bit_cast<uint32_t>(value);}
 void raw(const uint32_t* packet,uint32_t descriptor){
  current=size_t(-1);
  if(!windows.empty()){
   const auto now=raster.m_state->display.cycles;
   auto it=std::find_if(windows.begin(),windows.end(),[&](auto range){return now>=range.first&&now<range.second;});
   if(it==windows.end())return;
   selected_window=size_t(it-windows.begin());
   if(window_counts[selected_window]>=per_window||sampled_attempts++%stride)return;
   ++window_counts[selected_window];
  }
  auto& z=*raster.m_state;
  if(z.m_atlantis)throw std::runtime_error("Geometry probe targets Cruis'n Exotica packets");
  current=expected.size()/256;
  const auto start=input.size();input.resize(start+64);expected.resize(expected.size()+256);
  auto* out=input.data()+start;
  std::copy_n(packet,10,out);out[10]=zeus_model_metadata.word_offset;out[11]=zeus_model_metadata.word_count;out[12]=zeus_model_metadata.quad_words;out[14]=descriptor;out[15]=z.m_zeusbase[0x66];out[16]=z.m_zeusbase[0x68];
  out[17]=z.m_zeusbase[0x78];out[18]=z.m_zeusbase[0x6a];out[19]=z.m_zeusbase[0x6b];out[20]=z.m_zeusbase[0x6c];
  out[21]=z.m_useZOffset;out[22]=bits(z.zeus_light[2]);out[23]=bits(z.m_system==z.CRUSNEXO?2.0f:0.5f);
  for(unsigned y=0;y<3;++y)for(unsigned x=0;x<3;++x)out[24+y*3+x]=bits(z.zeus_matrix[y][x]);
  for(unsigned p=0;p<4;++p)out[33+p]=bits(z.zeus_trans[p]);
  out[37]=uint32_t(z.zeus_cliprect.min_x);out[38]=uint32_t(z.zeus_cliprect.max_x+1);
  out[39]=uint32_t(z.zeus_cliprect.min_y);out[40]=uint32_t(z.zeus_cliprect.max_y+1);
  out[42]=uint32_t(selected_window);out[43]=uint32_t(z.display.cycles);out[44]=uint32_t(z.display.cycles>>32);
  out[45]=z.m_renderRegs[0x40];out[46]=z.m_renderRegs[0xc];out[47]=z.m_renderRegs[0xd];
  out[48]=z.m_renderRegs[6];out[49]=z.m_renderRegs[0x14];out[50]=z.m_renderRegs[0x15];
  if(high&&raster.presentation)out[55]=uint32_t(raster.presentation->scene(z.frame_addr_from_xy(0,0,true)));
  input[0]=uint32_t(expected.size()/256);
 }
 void projected(int count,const ReferenceVertex* vertices){
  if(current==size_t(-1))return;
  auto* out=expected.data()+current*256;out[0]=uint32_t(count);
  for(int i=0;i<count;++i){
   out[4+i*6]=bits(vertices[i].x);out[5+i*6]=bits(vertices[i].y);
   for(unsigned p=0;p<4;++p)out[6+i*6+p]=bits(vertices[i].p[p]);
  }
 }
 void triangle(const ReferenceTriangle& t){
  if(current==size_t(-1))return;
  auto* record=expected.data()+current*256;auto index=record[1]++;
  if(index>=6)throw std::runtime_error("Geometry probe triangle capacity exceeded");
  auto* out=record+64+index*32;
  out[0]=uint32_t(t.ymin);out[1]=uint32_t(t.ymax);out[2]=uint32_t(t.xmin);out[3]=uint32_t(t.xmax);out[4]=1;
  out[5]=bits(t.x1);out[6]=bits(t.y1);out[7]=bits(t.x2);out[8]=bits(t.y2);out[9]=bits(t.dx12);out[10]=bits(t.dx13);out[11]=bits(t.dx23);
  for(unsigned p=0;p<4;++p){out[12+p*3]=bits(t.start[p]);out[13+p*3]=bits(t.dx[p]);out[14+p*3]=bits(t.dy[p]);}
 }
public:
 std::vector<uint32_t> input=std::vector<uint32_t>(16,0),expected;
 explicit GpuGeometryProbe(ReferenceRasterizer& r,std::vector<std::pair<uint64_t,uint64_t>> selected={},size_t limit=128,unsigned sample_stride=1,bool hd=false):raster(r),windows(std::move(selected)),per_window(limit),stride(sample_stride),window_counts(windows.size()),high(hd){
  if(!stride||r.raw_geometry_probe||r.projected_geometry_probe||r.prepared_geometry_probe)throw std::invalid_argument("Geometry probe already active or invalid stride");
  r.raw_geometry_probe=[this](const uint32_t* p,uint32_t d){raw(p,d);};
  if(high){
   input[1]=1;r.high_geometry_probe=[this](int n,const ReferenceVertex* v){projected(n,v);};r.prepared_high_geometry_probe=[this](const ReferenceTriangle& t){triangle(t);};
  }else{
   r.projected_geometry_probe=[this](int n,const ReferenceVertex* v){projected(n,v);};r.prepared_geometry_probe=[this](const ReferenceTriangle& t){triangle(t);};
  }
 }
 ~GpuGeometryProbe(){raster.raw_geometry_probe={};raster.projected_geometry_probe={};raster.prepared_geometry_probe={};raster.high_geometry_probe={};raster.prepared_high_geometry_probe={};}
 void save(const std::filesystem::path& path){
  std::filesystem::create_directories(path);
  auto write=[&](const char* name,const auto& data){std::ofstream f(path/name,std::ios::binary);f.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()*4));if(!f)throw std::runtime_error("Geometry probe write failed");};
  write("input.bin",input);write("expected.bin",expected);
  std::ofstream metadata(path/"capture.json");metadata<<"{\"quads\":"<<input[0]<<",\"input_words\":"<<input.size()<<",\"expected_words\":"<<expected.size()<<",\"input_stride\":64,\"output_stride\":256,\"read_only_diagnostic\":true,\"window_counts\":[";
  for(size_t i=0;i<window_counts.size();++i){if(i)metadata<<',';metadata<<window_counts[i];}metadata<<"]}\n";
  if(!metadata)throw std::runtime_error("Geometry probe metadata write failed");
 }
};
