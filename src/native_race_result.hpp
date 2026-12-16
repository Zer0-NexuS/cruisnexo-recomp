#pragma once

#include <cstdint>
#include <optional>
#include <span>

struct NativeRaceResult {
 unsigned track;
 unsigned place;
 unsigned time_centiseconds;
};

class NativeRaceResultReader {
 bool raced=false;
public:
 std::optional<NativeRaceResult> sample(std::span<const uint32_t> ram,unsigned roster=1) {
  if(ram.size()<=0x10af)return std::nullopt;

  // The 2.4 race code arms 0x76 before results and sets 0x10af after the
  // initial results sprites are created. Attract and time-expired states
  // do not set the successful-finish flag used by the time sprite.
  // The native enumeration publishes its actual participation mask at 0xa1.
  // Never rank a race that fell back to fewer cabinets or ran in attract.
  if(ram[0xa1]!=roster||!ram[0x1041])return std::nullopt;
  if(!ram[0x10af]){
   raced|=ram[0x76]==1&&ram[0x1078]!=0;
   return std::nullopt;
  }
  if(!raced)return std::nullopt;

  // The results screen reads the one-based place at 0x1077 and course at
  // 0xe9. Its time formatter uses 57 clock ticks per displayed second.
  const auto track=ram[0xe9],place=ram[0x1077],ticks=ram[0x1078];
  if(track>12||place<1||place>10||ticks<570||ticks>51300)return std::nullopt;
  return NativeRaceResult{track,place,ram[0x1040]?ticks*100/57:0};
 }
};
