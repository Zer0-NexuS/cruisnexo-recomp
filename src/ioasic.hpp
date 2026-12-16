// Port of the standard-shuffle Midway I/O ASIC and second-generation serial PIC.
// Derived from Aaron Giles's BSD-3-Clause MAME 0.289 midwayic.cpp.
#pragma once
#include "timekeeper.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <functional>

struct AudioDependency:std::runtime_error {AudioDependency():std::runtime_error("DCS audio adapter required") {}};

class SerialPic2 {
public:
 uint8_t m_data[16]{},m_buffer[16]{},m_nvram[256]{},m_time_buf[8]{};
 uint16_t m_latch=0,m_yearoffs=99;
 uint8_t m_state=0,m_index=0,m_total=0,m_nvram_addr=0,m_time_index=0,m_time_just_written=0;
 uint64_t now=0,m_latch_expire_time=0,time_write_expires=0;
 unsigned serial_digit=6;
 uint32_t seed=0x4721999;
 unsigned serial_debug_breaks=0;
 void reset(){
  std::memset(m_data,0,sizeof(m_data));std::memset(m_buffer,0,sizeof(m_buffer));
  std::memset(m_nvram,255,sizeof(m_nvram));std::memset(m_time_buf,0,sizeof(m_time_buf));
  m_latch=0;m_state=m_index=m_total=m_nvram_addr=m_time_index=m_time_just_written=0;
  now=m_latch_expire_time=time_write_expires=0;seed=0x4721999;serial_debug_breaks=0;
  generate_serial_data(472);
 }
 uint8_t random_byte(){seed=seed*1664525u+1013904223u;return uint8_t(seed>>24);}
 void advance(uint64_t cycles){now=cycles;if(m_time_just_written&&now>=time_write_expires)m_time_just_written=0;}
 static uint8_t make_bcd(unsigned v){return Timekeeper::bcd(v);}
 void generate_serial_data(int upper);
 uint8_t read();
 uint8_t status_r();
 void write(uint8_t data);
};

struct Ioasic {
 std::array<uint32_t,16> reg{};
 std::array<uint32_t,4> inputs{0xffff,0xffff,0xffff,0xffff};
 SerialPic2 pic;
 bool unlocked=false,irq=false;
 uint16_t sound_irq_state=0x80;
 std::function<void(bool)> sound_reset;
 std::function<void(uint16_t)> sound_write;
 std::function<uint16_t()> sound_control,sound_data,sound_extra;
 // A threaded board can supply both status fields from one clock snapshot.
 std::function<uint16_t()> sound_status;
 std::function<void()> sound_ack;
 void reset(){
  reg.fill(0);reg[8]=1;unlocked=false;irq=false;sound_irq_state=0x80;pic.reset();update_irq();
 }
 void update_irq(){
  reg[14]=0x2001|(sound_irq_state&255)|(reg[6]&0x3f00)|8; // FIFO is empty before audio adapter integration
  irq=(reg[15]&1)&&(reg[14]&reg[15]&0x3ffe);
 }
 static uint16_t combine_sound_status(uint16_t control,uint16_t extra){
  return uint16_t((((control>>4)^0x40)&0xc0)|8|(extra&0xff00));
 }
 uint32_t read(unsigned offset,uint64_t cycles){
  offset&=15;pic.advance(cycles);
  uint32_t result=reg[offset];
  if(offset<4)return offset==0&&!unlocked?0x2001:inputs[offset];
  if(offset==6){reg[6]&=~0x1000;if((result&255)==13)reg[6]=0x300a;update_irq();}
  if(offset==10){
   if(sound_status)return sound_status();
   if(!sound_control||!sound_extra)throw AudioDependency();
   return combine_sound_status(sound_control(),sound_extra());
  }
  if(offset==11){if(!sound_data)throw AudioDependency();return sound_data();}
  if(offset==13)return pic.read()|(uint32_t(pic.status_r())<<8);
  return result;
 }
 void write(unsigned offset,uint32_t value,uint64_t cycles){
  offset&=15;pic.advance(cycles);
  if((offset==8&&!sound_reset)||(offset==9&&!sound_write)||(offset==11&&!sound_ack))throw AudioDependency();
  if(unlocked)reg[offset]=value;
  uint32_t current=reg[offset];
  switch(offset){
  case 0:if(value==0xe2){unlocked=true;reg[15]=reg[4]=0;}break;
  case 5:if(reg[4]&0x800)reg[6]=(current&255)|0x3000;else reg[6]|=0x2000;update_irq();break;
  case 8:sound_reset(current&1);break;
  case 9:sound_write(uint16_t(current));break;
  case 11:sound_ack();break;
  case 12:pic.write(uint8_t(current));break;
  case 15:update_irq();break;
  default:break;
  }
 }
};
