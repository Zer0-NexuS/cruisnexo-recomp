// Strict DSP boot probe. Stops at the first device requiring a DCS board adapter.
#include "adsp2104.hpp"
#include <fstream>
#include <iostream>
#include <vector>
struct DspDeviceBoundary:std::runtime_error {
 uint32_t address,value;bool write;
 DspDeviceBoundary(uint32_t a,uint32_t v,bool w):std::runtime_error("DCS device adapter required"),address(a),value(v),write(w){}
};
int main(int argc,char** argv){
 if(argc!=2){std::cerr<<"usage: dsp_bootstrap dcs.bin\n";return 2;}
 try{
  std::ifstream f(argv[1],std::ios::binary|std::ios::ate);
  if(!f||f.tellg()!=0xc00000)throw std::runtime_error("Invalid DCS ROM region");
  f.seekg(0);std::vector<uint8_t> raw(0x2000),boot(0x1000);
  f.read(reinterpret_cast<char*>(raw.data()),raw.size());if(!f)throw std::runtime_error("Short DCS boot region");
  for(unsigned i=0;i<boot.size();++i)boot[i]=raw[i*2];
  Adsp2104 dsp;dsp.boot(boot.data(),boot.size());
  unsigned boot_words=(unsigned(boot[3])+1)*8;
  dsp.program_reader=[&](uint32_t a){
   if(a<0x200)return dsp.program[a];
   throw DspDeviceBoundary(a,0,false);
  };
  dsp.program_writer=[&](uint32_t a,uint32_t v){
   if(a<0x200){dsp.program[a]=v;return;}
   throw DspDeviceBoundary(a,v,true);
  };
  auto mapped=[](uint32_t a){return (a>=0x400&&a<=0x407)||(a>=0x480&&a<=0x483)||a>=0x3fe0;};
  dsp.data_reader=[&](uint32_t a){
   if(a>=0x3800&&a<=0x39ff)return dsp.data[a];
   if(mapped(a))throw DspDeviceBoundary(a,0,false);
   return uint16_t(0xffff);
  };
  dsp.data_writer=[&](uint32_t a,uint16_t v){
   if(a>=0x3800&&a<=0x39ff){dsp.data[a]=v;return;}
   if(mapped(a))throw DspDeviceBoundary(a,v,true);
  };
  try{while(dsp.instructions<1000000)dsp.run(1);}
  catch(const DspDeviceBoundary& b){
   std::cout<<"{\"status\":\"device_boundary\",\"boot_words\":"<<boot_words<<",\"instructions\":"<<dsp.instructions
     <<",\"pc\":"<<dsp.m_pc<<",\"address\":"<<b.address<<",\"value\":"<<b.value<<",\"write\":"<<(b.write?"true":"false")<<"}\n";return 0;
  }
  throw std::runtime_error("DSP probe reached its instruction limit");
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
