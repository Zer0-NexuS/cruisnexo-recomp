#pragma once
#include "game.hpp"
#include <algorithm>
#include <limits>
namespace rhk {
struct TickRate {
 net::u32 numerator=60,denominator=1;
 void validate()const{if(!numerator||numerator>1000000||!denominator||denominator>10000||net::u64(numerator)>1000ull*denominator)throw std::invalid_argument("Tick rate must be positive and at most1000Hz");}
 net::u64 time_ns(net::u64 frame)const{
  validate();const net::u64 d=1000000000ull*denominator,q=frame/numerator;
  if(q>std::numeric_limits<net::u64>::max()/d)throw std::overflow_error("Clock range exceeded");return q*d+(frame%numerator)*d/numerator;
 }
 net::u64 frame_at(net::u64 ns)const{validate();const net::u64 d=1000000000ull*denominator;return (ns/d)*numerator+(ns%d)*numerator/d;}
};
struct Deadline{net::u64 target;bool stalled;};
inline Deadline deadline(TickRate rate,net::u64 now,net::u64& epoch,net::u64 frame,unsigned max_catchup=8){
 auto target=rate.frame_at(now>=epoch?now-epoch:0);if(target>frame&&target-frame>max_catchup){const auto t=rate.time_ns(frame);epoch=now>=t?now-t:0;return {frame,true};}return {target,false};
}
}
