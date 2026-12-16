#pragma once
#include <cstdint>
// Original active-low cabinet system pins: Test, Volume Down, Volume Up.
inline uint16_t service_system_pins(uint16_t pins,bool test,bool down,bool up,bool credit=false){
 if(test)pins&=~uint16_t(0x0010);if(down)pins&=~uint16_t(0x0800);if(up)pins&=~uint16_t(0x1000);if(credit)pins&=~uint16_t(0x0040);return pins;
}
