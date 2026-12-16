// Trace capture / strict AOT verification harness. Not a playable game.
#include "c32.hpp"
#include <fstream>
#include <iostream>
#include <memory>
#include <iomanip>
#include <filesystem>
#include <cstdlib>
#include <algorithm>

int main(int argc,char**argv){
 if(argc!=5){std::cerr<<"usage: bootstrap REGION_DIR TRACE.csv RESULT.json reference|aot\n";return 2;}
 try {
  BootstrapBus bus;bus.load(argv[1]);tms320c3x_device cpu(bus);
  const std::string mode=argv[4];if(mode!="reference"&&mode!="aot")throw std::runtime_error("Invalid mode");
  cpu.aot=mode=="aot";
  std::ofstream trace(argv[2]);if(!trace)throw std::runtime_error("Cannot create trace");
  trace<<"pc,opcode\n";
  std::set<std::pair<uint32_t,uint32_t>> seen;
  uint64_t execution_digest=14695981039346656037ULL;
  cpu.before_instruction=[&](uint32_t pc,uint32_t op){
   execution_digest=(execution_digest^pc)*1099511628211ULL;execution_digest=(execution_digest^op)*1099511628211ULL;
   if(seen.emplace(pc,op).second)trace<<std::hex<<pc<<','<<op<<'\n';
  };
  std::string reason="instruction_limit",detail;uint32_t boundary=0,value=0;bool write=false;
  try{while(cpu.instructions<500000000)cpu.step();}
  catch(const BusBoundary& b){reason="device_boundary";detail=b.what();boundary=b.address;value=b.value;write=b.write;}
  catch(const std::exception& e){reason=e.what();}
  std::ofstream result(argv[3]);if(!result)throw std::runtime_error("Cannot create result");
  result<<"{\n  \"mode\":\""<<mode<<"\",\n  \"stop\":"<<std::quoted(reason)<<",\n  \"detail\":"<<std::quoted(detail)<<",\n  \"instructions\":"<<cpu.instructions<<",\n  \"cycles\":"<<cpu.cycles
        <<",\n  \"unique_pc_opcodes\":"<<seen.size()<<",\n  \"pc\":"<<cpu.m_pc<<",\n  \"device_address\":"<<boundary<<",\n  \"device_value\":"<<value
        <<",\n  \"device_write\":"<<(write?"true":"false")
        <<",\n  \"display\":{\"width\":"<<bus.zeus.display.width<<",\"height\":"<<bus.zeus.display.height
        <<",\"htotal\":"<<bus.zeus.display.htotal<<",\"vtotal\":"<<bus.zeus.display.vtotal<<",\"pixel_clock_hz\":16666675}"
        <<",\n  \"dcs\":{\"instructions\":"<<bus.dcs.dsp.instructions<<",\"cycles\":"<<bus.dcs.now<<",\"pc\":"<<bus.dcs.dsp.m_pc
        <<",\"sample_frames\":"<<bus.dcs.sample_frames<<",\"sample_rate\":"<<bus.dcs.sample_rate<<"}"
        <<",\n  \"bus_reads\":"<<bus.reads<<",\n  \"bus_writes\":"<<bus.writes
        <<",\n  \"execution_trace_digest\":\""<<std::hex<<execution_digest<<"\",\n  \"bus_trace_digest\":\""<<bus.trace_digest
        <<"\",\n  \"cpu_digest\":\""<<cpu.digest()<<"\",\n  \"memory_digest\":\""<<bus.digest()<<"\"\n}\n";
  std::cout<<reason<<" pc="<<std::hex<<cpu.m_pc<<" address="<<boundary<<std::dec<<" instructions="<<cpu.instructions<<" cycles="<<cpu.cycles<<'\n';
  if(const char* capture=std::getenv("CRUISN_CAPTURE_DIR")){
   const std::filesystem::path dir(capture);std::filesystem::create_directories(dir);
   auto& z=bus.zeus;
   const unsigned w=z.display.width,h=z.display.height;
   if(w>2048||h>2048)throw std::runtime_error("Unexpected diagnostic framebuffer dimensions");
   std::ofstream ppm(dir/"Native_Framebuffer.ppm",std::ios::binary);ppm<<"P6\n"<<w<<' '<<h<<"\n255\n";
   unsigned nonblack=0;
   for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
    unsigned address=z.frame_addr_from_xy(x,y,false);
    uint32_t pixel=address<WAVERAM1_WIDTH*WAVERAM1_HEIGHT*2?z.m_frameColor[address]:0;
    char rgb[3]={char(pixel>>16),char(pixel>>8),char(pixel)};ppm.write(rgb,3);if(pixel&0xffffff)++nonblack;
   }
   std::ofstream pcm(dir/"Native_DCS_PCM.s16le",std::ios::binary);
   pcm.write(reinterpret_cast<const char*>(bus.dcs.pcm.data()),std::streamsize(bus.dcs.pcm.size()*2));
   int16_t low=0,high=0;unsigned nonzero=0;
   for(int16_t v:bus.dcs.pcm){low=std::min(low,v);high=std::max(high,v);if(v)++nonzero;}
   std::ofstream stats(dir/"capture_stats.json");
   stats<<"{\"width\":"<<w<<",\"height\":"<<h<<",\"nonblack_pixels\":"<<nonblack<<",\"pcm_samples\":"<<bus.dcs.pcm.size()
        <<",\"pcm_nonzero\":"<<nonzero<<",\"pcm_min\":"<<low<<",\"pcm_max\":"<<high<<",\"sample_rate\":"<<bus.dcs.sample_rate<<"}\n";
  }
  return reason=="device_boundary"||reason=="instruction_limit"?0:1;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 2;}
}
