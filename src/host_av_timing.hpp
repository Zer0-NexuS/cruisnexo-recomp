#pragma once
#include <cstdint>
// Host output scheduling only. Guest CPU, DSP and display clocks stay native.
namespace host_av {
inline constexpr uint64_t maximum_catchup_ns=50000000;
inline constexpr uint64_t maximum_audio_queue_ms=100;
struct Pace {uint64_t wait=0,late=0,rebase=0;};
inline Pace pace(uint64_t target,uint64_t now){
 if(target>=now)return {target-now,0,0};
 const auto late=now-target;return {0,late,late>maximum_catchup_ns?late:0};
}
inline uint64_t audio_byte_limit(unsigned rate){return uint64_t(rate)*4*maximum_audio_queue_ms/1000;}
inline bool reset_audio_queue(uint64_t queued,uint64_t next,unsigned rate){return rate&&queued+next>audio_byte_limit(rate);}
}
