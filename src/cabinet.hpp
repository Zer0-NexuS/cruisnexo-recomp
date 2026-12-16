// Cruis'n Exotica cabinet ports, from Aaron Giles's BSD MAME midzeus.cpp.
#pragma once
#include <array>
#include <cstdint>
struct CabinetIO {
 std::array<uint8_t,4> analog{0,0,0,0x80};
 uint16_t keypad=0x7777;
 uint8_t keypad_select=0,led_select=0;
 std::array<uint8_t,7> digits{};
 std::array<bool,32> leds{};
 std::array<bool,8> lamps{};
 uint32_t keypad_read()const{
  uint32_t bits=keypad;uint8_t select=keypad_select;
  while(select&1){select>>=1;bits>>=4;}return bits;
 }
 void leds_write(unsigned offset,uint32_t data){
  if(offset==1)for(unsigned bit=0;bit<8;++bit)lamps[bit]=(data>>bit)&1;
  if(offset==3)led_select=uint8_t(data);
  if(offset!=2)return;
  for(unsigned bit=4;bit<7;++bit)if(!(led_select&(1<<bit)))digits[bit]=uint8_t(~data);
  for(unsigned bit=0;bit<3;++bit)if(!(led_select&(1<<bit)))for(unsigned led=0;led<8;++led)leds[bit*8+led]=((~data)>>led)&1;
 }
};
