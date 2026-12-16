#include "dcs2.hpp"
#include <algorithm>
#include <fstream>
#include <limits>

Dcs2::Dcs2():sram(0x10000,0){
 dsp.program_reader=[this](uint32_t a){return program_read(a);};
 dsp.program_writer=[this](uint32_t a,uint32_t v){program_write(a,v);};
 dsp.data_reader=[this](uint32_t a){uint16_t v=data_read(a);if(memory_trace)memory_trace(false,a,v);return v;};
 dsp.data_writer=[this](uint32_t a,uint16_t v){if(memory_trace)memory_trace(true,a,v);data_write(a,v);};
 dsp.m_timer_fired_cb=[this](bool value){timer_enable(value);};
 dsp.m_sport_tx_cb=[this](unsigned p,uint32_t v,uint32_t){audio_transmit(p,v);};
}
void Dcs2::load(const std::string& path){
 std::ifstream f(path,std::ios::binary|std::ios::ate);
 if(!f||f.tellg()!=0xc00000)throw std::runtime_error("Invalid DCS ROM region");
 rom.resize(0x600000);f.seekg(0);f.read(reinterpret_cast<char*>(rom.data()),0xc00000);
 if(!f)throw std::runtime_error("Short DCS ROM read");
 now=0;dsp.total_cycles=0;reset_asserted=false;board_reset();dsp.halted=false;
}
void Dcs2::board_reset(){
 sdrc.fill(0);control.fill(0);latch_control=0xc00;
 timer_enabled=false;timer_ignored=false;timer_scale=1;timer_count=timer_period=0;
 timer_epoch=now;timer_deadline=sport0_deadline=audio_deadline=~uint64_t(0);
 audio_size=audio_incs=audio_ireg=0;
 if(input_empty)input_empty(true);if(output_full)output_full(false);
 if(rom.empty())throw DcsDependency("DCS ROM has not been loaded");
 std::array<uint8_t,0x1000> boot{};
 for(unsigned i=0;i<boot.size();++i)boot[i]=uint8_t(rom[i]);
 dsp.boot(boot.data(),boot.size());
}
void Dcs2::reset_line(bool high){
 if(!high){board_reset();dsp.halted=true;reset_asserted=true;}
 else if(reset_asserted){dsp.device_reset();dsp.halted=false;reset_asserted=false;}
}
int Dcs2::rom_mapping(uint32_t a)const{
 unsigned st=sdrc[0]&3;
 if(!(sdrc[0]&0x20)||st==3)return -1;
 uint32_t base=st==0?0:(st==1?0x3000:0x3400);
 unsigned page=rom_page_size();
 if(a<base||a>=base+page)return -1;
 if(!sram_enabled())throw DcsDependency("DCS ROM mapping before SRAM enable requires validation");
 return int(((sdrc[2]&0x1fff)*page+a-base)%rom.size());
}
int Dcs2::sram_mapping(uint32_t a)const{
 if(!sram_enabled()||a<0x800||a>0x37ff)return -1;
 if(a<0x1800)return (sdrc[0]&0x1000)?-1:int(a-0x800);
 if(a<0x2800)return int(((sdrc[0]&0x1000)?0x3000:0x1000)+a-0x1800);
 return int(0x2000+a-0x2800);
}
uint32_t Dcs2::program_read(uint32_t a){
 if(a<0x200)return dsp.program[a];
 if(a>=0x800&&sram_enabled()){
  unsigned off=0x4800+(a-0x800)*2;
  return (uint32_t(sram[off])|(uint32_t(sram[off+1])<<16))&0xffffff;
 }
 return 0xffffff;
}
void Dcs2::program_write(uint32_t a,uint32_t v){
 v&=0xffffff;
 if(a<0x200){dsp.program[a]=v;return;}
 if(a>=0x800&&sram_enabled()){
  unsigned off=0x4800+(a-0x800)*2;sram[off]=uint16_t(v);sram[off+1]=uint16_t(v>>16);
 }
}
uint16_t Dcs2::sdrc_read(unsigned o){
 if(o!=3)return sdrc[o];
 unsigned mode=sdrc[0]>>13;
 constexpr uint16_t fixed[]={0x5a81,0x5aa4,0,0x5ab9,0x5a03,0x5a69,0x5a20,0x5aff};
 return mode==2?uint16_t(0x5a00|((security_seed&0x3f)<<1)):fixed[mode];
}
void Dcs2::sdrc_write(unsigned o,uint16_t v){
 if(o!=3){sdrc[o]=v;return;}
 switch(sdrc[0]>>13){
 case 1:security_seed=uint8_t(v);break;
 case 3:security_seed=uint8_t((security_seed<<1)|1);break;
 case 4:security_seed=uint8_t(security_seed+(security_seed>>1));break;
 case 5:security_seed=uint8_t(security_seed^((security_seed<<1)|1));break;
 case 6:security_seed=uint8_t((((security_seed<<7)^(security_seed<<5)^(security_seed<<4)^(security_seed<<3))&0x80)|(security_seed>>1));break;
 case 7:security_seed=uint8_t(~security_seed);break;
 default:break;
 }
}
uint16_t Dcs2::data_read(uint32_t a){
 // SDRC installs ROM after SRAM, so a mapped ROM page wins.
 int r=rom_mapping(a);if(r>=0)return rom[size_t(r)];
 unsigned dram_start=sdrc[1]&3;
 if(dram_start){unsigned base=dram_start==1?0:(dram_start==2?0x3000:0x3400);if(a>=base&&a<base+0x400)throw DcsDependency("DCS DRAM window on ROM board");}
 int s=sram_mapping(a);if(s>=0)return sram[size_t(s)];
 if(a>=0x3800&&a<=0x39ff)return dsp.data[a];
 if(a==0x400)return input;
 if(a==0x402){output_control_read=now;return output_control;}
 if(a==0x403)return uint16_t((!(latch_control&0x800)?0x80:0)|((latch_control&0x400)?0x40:0)|(fifo_status()&0x38));
 if(a>=0x404&&a<=0x407)return fifo_read();
 if(a>=0x480&&a<=0x483)return sdrc_read(a-0x480);
 if(a>=0x3fe0){
  unsigned o=a-0x3fe0;
  if(o==5){uint16_t value=(control[6]&control[5])|(progflags&~control[6]);progflags^=6;return value;}
  if(o==0)return 0xffff;
  if(o==28)update_timer_count();
  return control[o];
 }
 return 0xffff;
}
void Dcs2::data_write(uint32_t a,uint16_t v){
 int s=sram_mapping(a);if(s>=0){sram[size_t(s)]=v;return;}
 if(a>=0x3800&&a<=0x39ff){dsp.data[a]=v;return;}
 if(a==0x400){latch_control|=0x800;dsp.execute_set_input(2,0);if(input_empty)input_empty(true);return;}
 if(a==0x401){output=v;latch_control&=~0x400;if(output_full)output_full(true);return;}
 if(a==0x402){output_control=v;output_control_read=0;return;}
 if(a>=0x480&&a<=0x483){sdrc_write(a-0x480,v);return;}
 if(a<0x3fe0)return;
 unsigned o=a-0x3fe0;control[o]=v;
 if(o==31){
  if(v&0x200){
   std::array<uint8_t,0x1000> boot{};unsigned page=(sdrc[2]&0x1fff)*0x1000;
   for(unsigned i=0;i<boot.size();++i)boot[i]=uint8_t(rom[(page+i)%rom.size()]);
   dsp.boot(boot.data(),boot.size());control[31]=0;
  }
  if(!(v&0x800))audio_deadline=~uint64_t(0);
  sport0_deadline=(v&0x1000)?now+160:~uint64_t(0);
 }else if(o==15){if(!(v&2))audio_deadline=~uint64_t(0);}
 else if(o==27){update_timer_count();timer_scale=(v&255)+1;timer_reset();}
 else if(o==28){timer_count=v;timer_reset();}
 else if(o==29){update_timer_count();timer_period=v;timer_reset();}
}
void Dcs2::update_timer_count(){
 if(!timer_enabled)return;
 uint64_t elapsed=(now-timer_epoch)/timer_scale;
 if(elapsed<uint64_t(timer_count)+1)control[28]=uint16_t(timer_count-elapsed);
 else control[28]=uint16_t(timer_period-(elapsed-timer_count-1)%(uint64_t(timer_period)+1));
}
void Dcs2::timer_reset(){
 timer_epoch=now;
 // Native equivalent of the pinned driver's DRAM-refresh interrupt bypass.
 // The exact five-word routine only rewrites the current SDRC page.
 if(program_read(0x18)==0x0c0030&&program_read(0x19)==0x804828&&program_read(0x1a)==0x904828&&program_read(0x1b)==0x0c0020&&program_read(0x1c)==0x0a001f)timer_ignored=true;
 timer_deadline=timer_enabled&&!timer_ignored?now+uint64_t(timer_scale)*(uint64_t(timer_count)+1):~uint64_t(0);
}
void Dcs2::timer_enable(bool v){
 if(!v){update_timer_count();timer_count=control[28];}
 timer_enabled=v;timer_reset();
}
void Dcs2::host_write(uint16_t v){
 input=v;latch_control&=~0x800;dsp.execute_set_input(2,1);if(input_empty)input_empty(false);
}
uint16_t Dcs2::host_read(){if(output_full)output_full(false);return output;}
void Dcs2::host_ack(){latch_control|=0x400;}
void Dcs2::audio_transmit(unsigned port,uint32_t){
 if(port!=1)return;
 if(!(control[31]&0x800)||!(control[15]&2)){audio_deadline=~uint64_t(0);return;}
 audio_ireg=(control[15]>>9)&7;unsigned mreg=((control[15]>>7)&3)|(audio_ireg&4);
 audio_incs=uint16_t(dsp.m_m[mreg]);audio_size=dsp.m_l[audio_ireg];
 audio_base=dsp.m_i[audio_ireg]&~15u;dsp.set_i(audio_ireg,audio_base);
 if(!audio_incs||audio_incs>audio_size)throw DcsDependency("Invalid DCS audio autobuffer increment");
 // Period in 16 MHz ADSP cycles, two interleaved channels, half-buffer DMA.
 uint64_t sample_cycles=(control[18]&0x4000)?uint64_t(2)*(control[17]+1)*32:512;
 sample_rate=unsigned(16000000/sample_cycles);
 audio_period=sample_cycles*audio_size/(4*audio_incs);
 if(!audio_period)throw DcsDependency("Invalid DCS audio DMA period");
 audio_deadline=now+audio_period;
}
void Dcs2::audio_tick(){
 unsigned count=audio_size/(2*audio_incs);unsigned address=dsp.m_i[audio_ireg];
 if(count>0x800)throw DcsDependency("DCS audio autobuffer exceeds validated capacity");
 for(unsigned i=0;i<count;++i){
  int16_t sample=int16_t(data_read(address&0x3fff));address+=audio_incs;
  pcm_digest=(pcm_digest^uint16_t(sample))*1099511628211ULL;
  if(pcm.size()<262144)pcm.push_back(sample);
  if(pcm_sink)pcm_sink(sample);
 }
 sample_frames+=count/2;
 audio_base=dsp.m_base[audio_ireg];
 if(address>=audio_base+audio_size){address=audio_base;pulse_irq(1);}
 dsp.set_i(audio_ireg,address);audio_deadline+=audio_period;
}
void Dcs2::advance_to(uint64_t target){
 if(target<now)throw std::runtime_error("DCS clock moved backwards");
 while(now<target){
  if(now>=timer_deadline){pulse_irq(5);timer_deadline+=uint64_t(timer_scale)*(uint64_t(timer_period)+1);}
  if(now>=sport0_deadline){if(now-output_control_read>5)pulse_irq(3);sport0_deadline+=16000;}
  if(now>=audio_deadline)audio_tick();
  dsp.run(1);++now;
 }
}
uint64_t Dcs2::digest()const{
 uint64_t h=dsp.digest();auto word=[&](uint64_t v){h=(h^v)*1099511628211ULL;};
 for(uint16_t v:sram)word(v);for(uint16_t v:sdrc)word(v);for(uint16_t v:control)word(v);
 for(uint64_t v:{uint64_t(security_seed),uint64_t(latch_control),uint64_t(input),uint64_t(output),uint64_t(output_control),uint64_t(progflags),now,output_control_read,uint64_t(timer_enabled),uint64_t(timer_ignored),uint64_t(reset_asserted),uint64_t(timer_scale),uint64_t(timer_count),uint64_t(timer_period),timer_epoch,timer_deadline,sport0_deadline,sample_frames,pcm_digest,uint64_t(audio_ireg),uint64_t(audio_incs),uint64_t(audio_size),uint64_t(audio_base),audio_deadline,audio_period,uint64_t(sample_rate)})word(v);
 return h;
}
