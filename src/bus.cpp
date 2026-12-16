// Bootstrap memory adapter. Stops on every device register until implemented.
#include "c32.hpp"
#include "cabinet_steering.hpp"
#include <fstream>

static bool pending_device(uint32_t a){
 return (a>=0x880000&&a<=0x88007f)||(a>=0x8a0000&&a<=0x8a00cf)
     ||(a>=0x990000&&a<=0x99000f)||(a>=0x9b0004&&a<=0x9b0007)
     ||(a>=0x9c0000&&a<=0x9c000f)||(a>=0x8d0009&&a<=0x8d000a);
}

static std::vector<uint32_t> image(const std::string& path){
 std::ifstream f(path,std::ios::binary|std::ios::ate);
 if(!f)throw std::runtime_error("Cannot open "+path);
 auto n=f.tellg();if(n<0||n%4)throw std::runtime_error("Invalid region size");
 std::vector<uint32_t> out(size_t(n)/4);f.seekg(0);
 f.read(reinterpret_cast<char*>(out.data()),n);
 if(!f)throw std::runtime_error("Short region read");return out;
}
void BootstrapBus::load(const std::string& path){
 dcs_worker.reset();
 static_assert(std::endian::native==std::endian::little);
 ram=image(path+"/reset_ram.bin");rom=image(path+"/maindata.bin");banked=image(path+"/bankeddata.bin");
 if(ram.size()!=0x40000||rom.size()!=0x200000||banked.size()!=0xc00000)throw std::runtime_error("Unexpected region layout");
 ram2.assign(0x40000,0);internal.assign(0x200,0);bank=0;
 control.fill(0);disk_jr.fill(0);disk.fill(0);timer_epoch.fill(0);
 control[0x64]=0x10f8;disk_jr[6]=0xa0;cpu_cycles=0;
 zpram.assign(0x20000,0xffffffff);timekeeper.reset();cmos_protected=true;
 firewire_irq=false;firewire_irq_enabled=false;
 fw.reset();
 fw.m_int_cb=[this](bool state){
  firewire_irq=state;
  if(zeus.irq_sink)zeus.irq_sink(3,firewire_irq&&firewire_irq_enabled);
 };
 ioasic.reset();
 zeus.reset();
 cabinet=CabinetIO{};
 dcs.input_empty=[this](bool empty){if(empty)ioasic.sound_irq_state|=0x80;else ioasic.sound_irq_state&=~0x80;ioasic.update_irq();};
 dcs.output_full=[this](bool full){if(full)ioasic.sound_irq_state|=0x40;else ioasic.sound_irq_state&=~0x40;ioasic.update_irq();};
 ioasic.sound_reset=[this](bool high){if(dcs_worker)dcs_worker->execute([high](Dcs2& d){d.reset_line(high);return 0;});else dcs.reset_line(high);};
 ioasic.sound_write=[this](uint16_t value){if(dcs_worker)dcs_worker->execute([value](Dcs2& d){d.host_write(value);return 0;});else dcs.host_write(value);};
 ioasic.sound_control=[this](){return dcs_worker?dcs_worker->synchronize().control:dcs.host_control();};
 ioasic.sound_data=[this](){return dcs_worker?uint16_t(dcs_worker->execute([](Dcs2& d){return d.host_read();})):dcs.host_read();};
 ioasic.sound_extra=[this](){return dcs_worker?dcs_worker->synchronize().extra:dcs.host_extra();};
 ioasic.sound_status=[this](){
  if(dcs_worker){const auto status=dcs_worker->synchronize();return Ioasic::combine_sound_status(status.control,status.extra);}
  return Ioasic::combine_sound_status(dcs.host_control(),dcs.host_extra());
 };
 ioasic.sound_ack=[this](){if(dcs_worker)dcs_worker->execute([](Dcs2& d){d.host_ack();return 0;});else dcs.host_ack();};
 dcs.load(path+"/dcs.bin");
}
void BootstrapBus::start_dcs_worker(DcsClockWorker::PcmConsumer pcm){
 if(dcs_worker)throw std::logic_error("DCS worker already started");
 dcs_worker=std::make_unique<DcsClockWorker>(dcs,std::move(pcm));
}
void BootstrapBus::synchronize_dcs()const{if(dcs_worker)dcs_worker->synchronize();}
DcsClockStats BootstrapBus::stop_dcs_worker(){
 if(!dcs_worker)return {};
 dcs_worker->synchronize();dcs_worker->stop();const auto result=dcs_worker->stats();dcs_worker.reset();return result;
}
void BootstrapBus::advance(){
 if(input_poll)input_poll(cpu_cycles);
 fw.advance(cpu_cycles);
 try{zeus.advance(cpu_cycles);}catch(const GraphicsDependency& e){throw BusBoundary(0x880000,0,false,e.what());}
 try{if(dcs_worker)dcs_worker->advance_to(cpu_cycles*8/15);else dcs.advance_to(cpu_cycles*8/15);}catch(const DcsDependency& e){throw BusBoundary(0x990000,0,false,e.what());}
}
uint32_t BootstrapBus::read(uint32_t a){
 ++reads;if(trace_enabled)trace_digest=(trace_digest^uint64_t(a&0xffffff))*1099511628211ULL;
 uint32_t value=read_impl(a);if(trace_enabled)trace_digest=(trace_digest^value)*1099511628211ULL;
 if(device_trace&&a>=0x880000&&a<0xa00000)device_trace(false,a,value);
 return value;
}
void BootstrapBus::write(uint32_t a,uint32_t v){
 ++writes;if(trace_enabled){trace_digest=(trace_digest^(uint64_t(a&0xffffff)|0x1000000))*1099511628211ULL;
 trace_digest=(trace_digest^v)*1099511628211ULL;}
 if(device_trace&&a>=0x880000&&a<0xa00000)device_trace(true,a,v);
 write_impl(a,v);
}
uint32_t BootstrapBus::read_impl(uint32_t a){
 a&=0xffffff;
 if(a<ram.size())return ram[a];
 if(a>=0x400000&&a<=0x43ffff)return ram2[a-0x400000];
 if(a>=0x87fe00&&a<=0x87ffff)return internal[a-0x87fe00];
 if(a>=0x808000&&a<=0x80807f){
  unsigned o=a-0x808000;
  if(o==0x24||o==0x34)return uint32_t((cpu_cycles-timer_epoch[(o>>4)&1])/3);
  return control[o];
 }
 if(a>=0x8d0000&&a<=0x8d0008)return disk_jr[a-0x8d0000];
 if(a>=0x8a0000&&a<=0x8a00cf)return fw.read(a-0x8a0000);
 if(a>=0x9d0000&&a<=0x9d000f){
  unsigned o=a-0x9d0000;
  if(o==0)return (disk[0]&0xffff00ff)|0x3300;
  if(o==1)return uint32_t(firewire_irq)<<9;
  return disk[o];
 }
 if(a>=0x900000&&a<=0x93ffff)return zpram[(a-0x900000)&0x1ffff]|0xffffff00;
 if(a>=0x9f0000&&a<=0x9f7fff)return timekeeper.read(a-0x9f0000,cpu_cycles)|0xffffff00;
 if(a>=0x990000&&a<=0x99000f){
  // Cabinet inputs have no sound-device dependency. Sound/status/IRQ ports
  // below still synchronize before observing or changing the audio board.
  if(a-0x990000>=4&&a!=0x99000a)synchronize_dcs();
  ioasic.inputs[3]=0xfff8|(cabinet.keypad_read()&7);
  try{return ioasic.read(a-0x990000,cpu_cycles);}catch(const AudioDependency& e){throw BusBoundary(a,0,false,e.what());}
 }
 if(a>=0x880000&&a<=0x88007f){
  try{zeus.advance(cpu_cycles);return zeus.zeus2_r(a-0x880000);}catch(const GraphicsDependency& e){throw BusBoundary(a,0,false,e.what());}
 }
 if(a==0x8d0009)return disk_jr[9];
 if(a>=0x9b0004&&a<=0x9b0007)return 0xffffffff;
 if(a>=0x9c0000&&a<=0x9c000f){
  const auto position=cabinet.analog[a&3];
  if(a==0x9c000b&&stabilize_pc_steering_center)
   return cabinet_steering::sample(position,ram[0x10d3],ram[0x0554],ram[0x0556],ram[0x0555]);
  return position;
 }
 if(a>=0xa00000&&a<=0xbfffff)return rom[a-0xa00000];
 if(a>=0xc00000){size_t off=size_t(bank)*0x400000+a-0xc00000;return off<banked.size()?banked[off]:0xffffffff;}
 if(pending_device(a))throw BusBoundary(a,0,false);
 return 0xffffffff; // zeus2_map.unmap_value_high()
}
void BootstrapBus::write_impl(uint32_t a,uint32_t v){
 a&=0xffffff;
 if(a<ram.size()){ram[a]=v;return;}
 if(a>=0x400000&&a<=0x43ffff){ram2[a-0x400000]=v;return;}
 if(a>=0x87fe00&&a<=0x87ffff){internal[a-0x87fe00]=v;return;}
 if(a>=0x808000&&a<=0x80807f){
  unsigned o=a-0x808000;
  if(o==0x64){
   // HOLD/HIZ transitions need the processor pin callback adapter.
   if((v^control[o])&6)throw BusBoundary(a,v,true);
   control[o]=(control[o]&~0x1ffe)|(v&0x1ffe);return;
  }
  control[o]=v;
  if((o==0x20||o==0x30)&&(v&0x40))timer_epoch[(o>>4)&1]=cpu_cycles;
  return;
 }
 if(a>=0x8d0000&&a<=0x8d0008){disk_jr[a-0x8d0000]=v;if(a==0x8d0005)bank=v&3;return;}
 if(a>=0x8a0000&&a<=0x8a00cf){fw.write(a-0x8a0000,v);return;}
 if(a>=0x9d0000&&a<=0x9d000f){
  if(a==0x9d0001){
   firewire_irq_enabled=(v&0x200)!=0;
   if(zeus.irq_sink)zeus.irq_sink(3,firewire_irq&&firewire_irq_enabled);
  }
  disk[a-0x9d0000]=v;return;
 }
 if(a==0x9e0000)return; // source driver explicitly maps this as nopw
 if(a>=0x900000&&a<=0x93ffff){if(disk_jr[2])zpram[(a-0x900000)&0x1ffff]=v;return;}
 if(a>=0x9f0000&&a<=0x9f7fff){
  if(disk_jr[2]&&!cmos_protected)timekeeper.write(a-0x9f0000,uint8_t(v),cpu_cycles);
  cmos_protected=true;return;
 }
 if(a==0x9f8000){cmos_protected=false;return;}
 if(a>=0x990000&&a<=0x99000f){
  synchronize_dcs();
  try{ioasic.write(a-0x990000,v,cpu_cycles);return;}catch(const AudioDependency& e){throw BusBoundary(a,v,true,e.what());}
 }
 if(a>=0x880000&&a<=0x88007f){
  try{zeus.advance(cpu_cycles);zeus.zeus2_w(a-0x880000,v);return;}catch(const GraphicsDependency& e){throw BusBoundary(a,v,true,e.what());}
 }
 if(a==0x8d0009)return;
 if(a==0x8d000a){cabinet.keypad_select=uint8_t(v);return;}
 if(a>=0x9b0004&&a<=0x9b0007){cabinet.leds_write(a-0x9b0004,v);return;}
 if(a>=0x9c0000&&a<=0x9c000f)return;
 if(pending_device(a))throw BusBoundary(a,v,true);
 // MAME's unmapped writes, including the documented 0x9e8000 access, are ignored.
}
uint64_t BootstrapBus::digest()const{
 synchronize_dcs();
 uint64_t h=14695981039346656037ULL;
 auto word=[&](uint64_t v){for(unsigned i=0;i<8;++i){h^=(v>>(i*8))&255;h*=1099511628211ULL;}};
 for(const auto* region:{&ram,&ram2,&internal,&zpram})for(uint32_t v:*region)word(v);
 for(uint32_t v:control)word(v);
 for(uint32_t v:disk_jr)word(v);
 for(uint32_t v:disk)word(v);
 for(uint64_t v:timer_epoch)word(v);
 for(uint8_t v:timekeeper.ram)word(v);
 for(uint8_t v:timekeeper.counter)word(v);
 for(uint32_t v:ioasic.reg)word(v);
 for(uint32_t v:ioasic.inputs)word(v);
 word(ioasic.unlocked);word(ioasic.irq);word(ioasic.sound_irq_state);
 for(uint8_t v:ioasic.pic.m_data)word(v);
 for(uint8_t v:ioasic.pic.m_buffer)word(v);
 for(uint8_t v:ioasic.pic.m_nvram)word(v);
 for(uint8_t v:ioasic.pic.m_time_buf)word(v);
 word(ioasic.pic.m_latch);word(ioasic.pic.m_state);word(ioasic.pic.m_index);word(ioasic.pic.m_total);
 word(ioasic.pic.m_nvram_addr);word(ioasic.pic.m_time_index);word(ioasic.pic.m_time_just_written);
 word(ioasic.pic.now);word(ioasic.pic.m_latch_expire_time);word(ioasic.pic.time_write_expires);word(ioasic.pic.seed);
 for(uint32_t v:zeus.m_zeusbase)word(v);
 for(uint32_t v:zeus.m_renderRegs)word(v);
 for(size_t i=0;i<WAVERAM0_WIDTH*WAVERAM0_HEIGHT*2;++i)word(zeus.m_waveram[i]);
 for(size_t i=0;i<WAVERAM1_WIDTH*WAVERAM1_HEIGHT*2;++i){word(zeus.m_frameColor[i]);word(uint32_t(zeus.m_frameDepth[i]));}
 for(uint32_t v:zeus.m_pal_table)word(v);
 for(uint32_t v:zeus.m_ucode)word(v);
 for(auto& row:zeus.zeus_matrix)for(float v:row)word(std::bit_cast<uint32_t>(v));
 for(float v:zeus.zeus_trans)word(std::bit_cast<uint32_t>(v));
 for(float v:zeus.zeus_light)word(std::bit_cast<uint32_t>(v));
 word(zeus.zeus_fifo_words);for(unsigned i=0;i<zeus.zeus_fifo_words;++i)word(zeus.zeus_fifo[i]);
 word(zeus.zeus_texbase);word(zeus.zeus_quad_size);word(zeus.m_curUCodeSrc);word(zeus.m_curPalTableSrc);
 word(zeus.m_fill_color);word(zeus.m_fill_depth);word(zeus.m_yScale);word(zeus.m_useZOffset);
 word(zeus.display.cycles);word(zeus.display.epoch);word(zeus.display.htotal);word(zeus.display.vtotal);word(zeus.display.width);word(zeus.display.height);
 word(zeus.display.frame_period);word(zeus.display.scan_period);word(zeus.display.pixel_period);word(zeus.display.blank_period);
 for(auto value:{zeus.display.blank_start,zeus.display.blank_end,zeus.display.next_start}){word(uint64_t(value));word(uint64_t(value>>64));}
 word(zeus.display.next_start_cycle);word(zeus.display.blank_end_cycle);
 word(zeus.fifo_timer.now);word(zeus.fifo_timer.deadline);word(zeus.blank_timer.deadline);
 word(zeus.blank_index);word(zeus.display_revision);word(zeus.irq0_clear);
 for(uint8_t v:cabinet.analog)word(v);
 for(uint8_t v:cabinet.digits)word(v);
 for(bool v:cabinet.leds)word(v);
 for(bool v:cabinet.lamps)word(v);
 word(cabinet.keypad);word(cabinet.keypad_select);word(cabinet.led_select);
 word(dcs.digest());
 word(fw.digest());
 word(timekeeper.next_tick);word(cmos_protected);word(cpu_cycles);word(bank);word(firewire_irq);word(firewire_irq_enabled);return h;
}
