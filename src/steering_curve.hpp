#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
struct SteeringProfile {
 static constexpr int default_sensitivity = 130;
 static constexpr int default_deadzone = 300;
 int sensitivity=default_sensitivity,deadzone=default_deadzone,minimum=-32768,center=0,maximum=32767;bool inverted=false;
 bool valid()const{return sensitivity>=25&&sensitivity<=400&&deadzone>=0&&deadzone<=2500&&minimum>=-32768&&minimum<=32767&&maximum>=-32768&&maximum<=32767&&center>=-32768&&center<=32767&&center-minimum>=256&&maximum-center>=256;}
};
inline int steering_amplitude(int raw,const SteeringProfile& p){
 if(!p.valid())return 0;
 raw=std::clamp(raw,p.minimum,p.maximum);const bool left=raw<p.center;
 const int span=left?p.center-p.minimum:p.maximum-p.center;
 const int distance=left?p.center-raw:raw-p.center;
 const std::int64_t unit=32767;
 const auto normalized=(std::int64_t(distance)*unit+span/2)/span;
 const auto dz=(unit*p.deadzone+5000)/10000;
 if(normalized<=dz)return 0;
 const auto n=((normalized-dz)*unit+(unit-dz)/2)/(unit-dz);
 // k*x/(1+(k-1)*abs(x)): exact endpoints and centre, adjustable centre slope.
 const auto denominator=100*unit+(p.sensitivity-100)*n;
 const int result=int((n*p.sensitivity*unit+denominator/2)/denominator);
 return (left!=p.inverted)?-result:result;
}
inline std::uint8_t steering_pin(int amplitude){
 amplitude=std::clamp(amplitude,-32767,32767);
 return std::uint8_t(amplitude<0?128-(std::int64_t(-amplitude)*128+16383)/32767:128+(std::int64_t(amplitude)*127+16383)/32767);
}
inline std::uint8_t steering_map(int raw,const SteeringProfile& p){return steering_pin(steering_amplitude(raw,p));}
inline int steering_raw_for_pin(std::uint8_t pin,const SteeringProfile& p){
 if(!p.valid())throw std::invalid_argument("Invalid steering calibration");
 int lo=p.minimum,hi=p.maximum;
 while(lo<hi){const int m=lo+(hi-lo)/2;const auto out=steering_map(m,p);if(p.inverted?out>pin:out<pin)lo=m+1;else hi=m;}
 return lo;
}


// Digital steering starts with a small correction and tapers its approach
// to full lock over 400 ms of game time. Analog axes bypass this ramp.
class DigitalSteeringRamp {
    static constexpr int full_travel_cycles = 12000000;
    static constexpr int max_sample_cycles = 500000;
    std::uint64_t last_sample = 0;
    int travel = 0;

public:
    void reset(std::uint64_t cycles) {
        last_sample = cycles;
        travel = 0;
    }

    int update(int direction, std::uint64_t cycles) {
        if (!direction || cycles < last_sample) {
            reset(cycles);
            return 0;
        }
        const int step = int(std::min<std::uint64_t>(cycles - last_sample, max_sample_cycles));
        last_sample = cycles;
        if ((direction > 0 && travel < 0) || (direction < 0 && travel > 0))
            travel = 0;
        const int sign = direction > 0 ? 1 : -1;
        const int magnitude = std::min(sign * travel + step, full_travel_cycles);
        travel = sign * magnitude;
        // f(t) = 3t / (1 + 2t). Quicker taps, slower build-up near lock.
        const auto response = std::int64_t(magnitude) * 3 * 32767;
        return sign * int(response / (full_travel_cycles + 2 * magnitude));
    }
};
