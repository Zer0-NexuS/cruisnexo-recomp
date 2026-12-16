// M48T35 adapter derived from MAME 0.289 timekpr.cpp (BSD-3-Clause).
// Original copyright holders: Aaron Giles, smf.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

struct Timekeeper {
 std::array<uint8_t,0x8000> ram{};
 // Control, second, minute, hour, weekday, date, month, year.
 std::array<uint8_t,8> counter{};
 uint64_t next_tick=30000000;
 static constexpr uint64_t cycles_per_second=30000000;
 static uint8_t bcd(unsigned v){return uint8_t((v/10)*16+v%10);}
 static unsigned decimal(uint8_t v){return (v>>4)*10+(v&15);}
 void reset(){
  ram.fill(255);
  // Deterministic fixture: 2026-12-07, Monday, 00:00:00 UTC.
  counter={0,0,0,0,2,7,0x12,0x26};next_tick=cycles_per_second;publish();
 }
 void publish(){for(std::size_t i=0;i<8;++i)ram[0x7ff8+i]=counter[i];}
 void capture(){for(std::size_t i=0;i<8;++i)counter[i]=ram[0x7ff8+i];}
 static bool increment(uint8_t& v,uint8_t mask,uint8_t low,uint8_t high){
  uint8_t b=v&mask;++b;if((b&15)>9)b+=6;
  bool carry=b>high;if(carry)b=low;v=(v&~mask)|(b&mask);return carry;
 }
 void tick(){
  if((counter[1]&0x80)||(counter[0]&0x80))return;
  bool carry=increment(counter[1],0x7f,0,0x59);
  if(carry)carry=increment(counter[2],0x7f,0,0x59);
  if(carry)carry=increment(counter[3],0x3f,0,0x23);
  if(carry){
   increment(counter[4],7,1,7);
   constexpr uint8_t days[]={0x31,0x28,0x31,0x30,0x31,0x30,0x31,0x31,0x30,0x31,0x30,0x31};
   unsigned month=decimal(counter[6]),year=decimal(counter[7]);
   uint8_t max=month==2&&year%4==0?0x29:(month>=1&&month<=12?days[month-1]:0x31);
   carry=increment(counter[5],0x3f,1,max);
  }
  if(carry)carry=increment(counter[6],0x1f,1,0x12);
  if(carry)carry=increment(counter[7],0xff,0,0x99);
  if(carry&&(counter[4]&0x20))counter[4]^=0x10;
  if(!(counter[0]&0x40))publish();
 }
 void advance(uint64_t cycles){
  while(cycles>=next_tick){tick();next_tick+=cycles_per_second;}
 }
 uint8_t read(unsigned address,uint64_t cycles){
  if(address>=ram.size())throw std::out_of_range("M48T35 address");advance(cycles);return ram[address];
 }
 void write(unsigned address,uint8_t value,uint64_t cycles){
  if(address>=ram.size())throw std::out_of_range("M48T35 address");advance(cycles);
  if(address==0x7ff8){
   if((counter[0]&0x80)&&!(value&0x80))capture();
   if((counter[0]&0x40)&&!(value&0x80))publish();
   counter[0]=value;
  }else if(address==0x7ffc)counter[4]=(counter[4]&~0x20)|(value&0x20);
  ram[address]=value;
 }
};
