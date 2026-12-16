#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>

// Motor control only: never modifies the measured gameplay steering position.
// SDL/DirectInput defines a positive +X force as coming FROM +X (towards -X).
class CenteringController {
 int previous=0,velocity=0;std::uint64_t previous_ms=0;bool sampled=false;
public:
 static constexpr int neutral_band=64; // 0.20% of each calibrated half range
 void reset(){previous=velocity=0;previous_ms=0;sampled=false;}
 int sample(int position,int strength,std::uint64_t now){
  position=std::clamp(position,-32767,32767);strength=std::clamp(strength,0,100);
  const auto dt=sampled&&now>=previous_ms?now-previous_ms:0;
  if(!sampled||dt>250)velocity=0;
  else if(dt){const auto speed=std::clamp<std::int64_t>(std::int64_t(position-previous)*1000/std::int64_t(dt),-262136,262136);
   velocity+=int((speed-velocity)*std::int64_t(dt)/(40+std::int64_t(dt)));}
  previous=position;previous_ms=now;sampled=true;
  if(!strength||(std::abs(position)<=neutral_band&&std::abs(velocity)<256))return 0;
  const int sign=position<0?-1:1;
  int restoring=std::clamp(position*3+velocity,-32767,32767);
  // Brake motion through neutral; stop only once neutral is quiet.
  // Overcome static friction outside neutral, without a kick during return.
  if(std::abs(position)>neutral_band&&std::abs(velocity)<256&&restoring*sign>=0)restoring=sign*std::max(std::abs(restoring),4096);
  return restoring*strength/100;
 }
};
