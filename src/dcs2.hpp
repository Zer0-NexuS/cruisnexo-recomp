// DCS2/ADSP-2104 board adapter derived from MAME 0.289, BSD-3-Clause, Aaron Giles.
// This adapter is under integration; audio output and full-MAME comparison remain pending.
#pragma once
#include "adsp2104.hpp"
#include <array>
#include <functional>
#include <string>
#include <vector>

struct DcsDependency:std::runtime_error {explicit DcsDependency(const char* s):std::runtime_error(s){}};
class Dcs2 {
public:
 Adsp2104 dsp;
 std::vector<uint16_t> rom,sram;
 std::array<uint16_t,4> sdrc{};
 uint8_t security_seed=0;
 std::array<uint16_t,32> control{};
 uint16_t latch_control=0xc00,input=0,output=0,output_control=0,progflags=0;
 uint64_t now=0,output_control_read=0;
 std::function<void(bool)> input_empty,output_full;
 std::function<void(bool,uint32_t,uint32_t)> memory_trace;
 std::function<uint16_t()> fifo_read=[](){return uint16_t(0xffff);};
 std::function<uint16_t()> fifo_status=[](){return uint16_t(8);};
 bool timer_enabled=false;
 bool timer_ignored=false,reset_asserted=false;
 uint32_t timer_scale=1,timer_count=0,timer_period=0;
 uint64_t timer_epoch=0,timer_deadline=~uint64_t(0),sport0_deadline=~uint64_t(0);
 std::vector<int16_t> pcm;
 std::function<void(int16_t)> pcm_sink;
 uint64_t sample_frames=0,pcm_digest=14695981039346656037ULL;
 unsigned audio_ireg=0,audio_incs=0,audio_size=0,audio_base=0;
 uint64_t audio_deadline=~uint64_t(0),audio_period=0;
 unsigned sample_rate=31250;
 Dcs2();
 void load(const std::string& path);
 void board_reset();
 void reset_line(bool high);
 void advance_to(uint64_t cycles);
 uint32_t program_read(uint32_t address);
 void program_write(uint32_t address,uint32_t value);
 uint16_t data_read(uint32_t address);
 void data_write(uint32_t address,uint16_t value);
 uint16_t sdrc_read(unsigned offset);
 void sdrc_write(unsigned offset,uint16_t value);
 bool sram_enabled()const{return (sdrc[0]&0x800)!=0;}
 unsigned rom_page_size()const{return !(sdrc[0]&0x10)&&(sdrc[0]&3)!=0?4096:1024;}
 int rom_mapping(uint32_t address)const;
 int sram_mapping(uint32_t address)const;
 void timer_reset();
 void update_timer_count();
 void timer_enable(bool state);
 void audio_transmit(unsigned port,uint32_t value);
 void audio_tick();
 uint64_t digest()const;
 uint16_t host_control()const{return latch_control;}
 uint16_t host_extra()const{return output_control;}
 void host_write(uint16_t value);
 uint16_t host_read();
 void host_ack();
 void pulse_irq(unsigned line){dsp.execute_set_input(line,1);dsp.execute_set_input(line,0);}
};
