// Diagnostic-only driving inputs inferred from visible lane paint.
// Reads the original scanout, writes ordinary cabinet analog values, never RAM.
#pragma once
#include "zeus_adapter.hpp"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <vector>
#include <cmath>

class RoadInputProbe {
 struct Point {float x,y;};
 PortableZeus& zeus;
 std::ofstream timeline,observations;
 uint64_t next=1500000000ULL,generated=0;
 float last_lane=240,last_error=0,wheel=128;
 unsigned missing=0;
public:
 RoadInputProbe(PortableZeus& z,const std::filesystem::path& path):zeus(z){
  std::filesystem::create_directories(path);
  timeline.open(path/"inputs.csv");observations.open(path/"lane_observations.csv");
  if(!timeline||!observations)throw std::runtime_error("Cannot create driving-probe logs");
  timeline<<"# Physical input replay captured from lane-following diagnostic\n";
  observations<<"seconds,lane_x,rows,error,wheel,gas,brake\n";
 }
 void record(uint64_t cycles,uint16_t system,uint16_t buttons,uint8_t steer,uint8_t gas,uint8_t brake){
  // The fractional quarter-cycle ensures decimal -> double -> integer parsing
  // selects this exact cycle despite a floating-point representation boundary.
  timeline<<std::setprecision(17)<<(double(cycles)+.25)/30000000<<",0x"<<std::hex<<system<<",0x"<<buttons<<std::dec
          <<','<<unsigned(steer)<<','<<unsigned(gas)<<','<<unsigned(brake)<<'\n'<<std::flush;
 }
 bool update(uint64_t cycles,uint16_t system,uint16_t buttons,uint8_t& steer,uint8_t& gas,uint8_t& brake){
  if(cycles<next)return false;
  next=cycles+3000000;
  std::vector<Point> points;
  const uint32_t base=zeus.frame_addr_from_xy(0,0,false);
  if(zeus.display.width!=512||zeus.display.height!=400||base+512*400>WAVERAM1_WIDTH*WAVERAM1_HEIGHT*2)
   throw std::runtime_error("Driving probe requires original 512x400 scanout");
  for(int y=205;y<=240;y+=5){
   int begin=-1;
   auto accept=[&](int end){if(begin>=20&&end-begin>=1&&end-begin<=14)points.push_back({float(begin+end-1)*.5f,float(y)});begin=-1;};
   for(int x=20;x<490;++x){
    uint32_t c=zeus.m_frameColor[base+y*512+x];int r=(c>>16)&255,g=(c>>8)&255,b=c&255;
    const bool yellow=r>65&&g>55&&b*2<g&&std::abs(r-g)*4<r;
    if(yellow){if(begin<0)begin=x;}else accept(x);
   }
   accept(490);
  }
  float best=-1e9f,lane=last_lane;unsigned rows=0;
  for(size_t i=0;i<points.size();++i)for(size_t j=i+1;j<points.size();++j){
   const auto a=points[i],b=points[j];if(std::abs(a.y-b.y)<15)continue;
   const float slope=(b.x-a.x)/(b.y-a.y);if(std::abs(slope)>4)continue;
   const float intercept=a.x-slope*a.y,prediction=slope*215+intercept;
   if(prediction<20||prediction>490)continue;
   unsigned mask=0,count=0;float error=0;
   for(auto p:points){float distance=std::abs(p.x-(slope*p.y+intercept));if(distance<=5){mask|=1u<<unsigned((p.y-205)/5);++count;error+=distance;}}
   const unsigned n=std::popcount(mask);const float score=n*100+count*2-error-.1f*std::abs(prediction-last_lane);
   if(score>best){best=score;lane=prediction;rows=n;}
  }
  float error=last_error;
  if(rows>=4){
   missing=0;last_lane=lane;error=lane+28-256;
   const float target=std::clamp(128+1.4f*error+.45f*(error-last_error),24.f,232.f);
   wheel=.55f*wheel+.45f*target;
  }else{
   ++missing;
   if(missing>12)wheel=.9f*wheel+12.8f;
  }
  last_error=error;
  steer=uint8_t(std::clamp(int(std::lround(wheel)),0,255));
  gas=missing>30?160:255;brake=missing>30?35:std::abs(error)>65?20:0;
  record(cycles,system,buttons,steer,gas,brake);++generated;
  observations<<std::setprecision(12)<<double(cycles)/30000000<<','<<lane<<','<<rows<<','<<error<<','<<unsigned(steer)<<','<<unsigned(gas)<<','<<unsigned(brake)<<'\n'<<std::flush;
  return true;
 }
 uint64_t generated_events()const{return generated;}
};
