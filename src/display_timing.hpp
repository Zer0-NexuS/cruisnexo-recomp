// Screen timing adapted from MAME screen.cpp (BSD-3-Clause, MAME contributors).
// Keep the last VBLANK origin across a mode write, as screen_device::configure
// does. Absolute attoseconds avoid accumulating a rounded CPU-cycle period.
#pragma once
struct DisplaySeam {
 using wide_time=__int128;
 static constexpr uint64_t atto_second=1000000000000000000ULL;
 static constexpr uint64_t cpu_hz=30000000, pixel_hz=16666675;
 uint64_t cycles=0,epoch=0,revision=0;
 uint32_t htotal=666,vtotal=438,width=512,height=400;
 uint64_t partial_updates=0;
 uint64_t frame_period=(atto_second/pixel_hz)*666*438;
 uint64_t scan_period=frame_period/438,pixel_period=frame_period/(666*438);
 uint64_t blank_period=scan_period*38;
 wide_time blank_start=0,blank_end=blank_period,next_start=frame_period;
 uint64_t next_start_cycle=to_cycles_ceil(next_start),blank_end_cycle=to_cycles_ceil(blank_end);

 static wide_time to_time(uint64_t value){return wide_time(value)*atto_second/cpu_hz;}
 static uint64_t to_cycles_ceil(wide_time value){return uint64_t((value*cpu_hz+atto_second-1)/atto_second);}
 void configure(int h,int v,rectangle area){
  if(h<=0||v<=0||area.min_x<0||area.min_y!=0||area.max_x<area.min_x||area.max_y<0||area.max_y>=v)
   throw GraphicsDependency("Invalid Zeus display timing");
  htotal=h;vtotal=v;width=area.max_x+1;height=area.max_y+1;
  // Match the pinned Zeus driver's HZ_TO_ATTOSECONDS(double) conversion.
  frame_period=uint64_t(double(atto_second)/(double(pixel_hz)/(double(h)*v)));
  scan_period=frame_period/vtotal;pixel_period=frame_period/(uint64_t(htotal)*vtotal);
  blank_period=scan_period*(vtotal-height);
  wide_time now=to_time(cycles);
  next_start=(now-blank_start>=frame_period)?now:blank_start+frame_period;
  next_start_cycle=to_cycles_ceil(next_start);
  ++revision;
 }
 void begin_blank(){
  blank_start=next_start;blank_end=blank_start+blank_period;
  epoch=uint64_t(blank_start*cpu_hz/atto_second);
  next_start=blank_start+frame_period;
  next_start_cycle=to_cycles_ceil(next_start);blank_end_cycle=to_cycles_ceil(blank_end);
 }
 uint32_t vpos()const {
  int64_t delta=int64_t(to_time(cycles)-blank_start)+int64_t(pixel_period/2);
  return uint32_t((height+delta/int64_t(scan_period))%vtotal);
 }
 bool vblank()const{return cycles<blank_end_cycle;}
 void update_partial(unsigned){++partial_updates;}
};
