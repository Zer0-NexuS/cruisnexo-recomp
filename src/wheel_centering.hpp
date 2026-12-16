#pragma once
#include <SDL3/SDL.h>
#include "centering_controller.hpp"
#include <algorithm>
#include <string>

struct WheelHaptics {
 virtual ~WheelHaptics()=default;
 virtual SDL_Haptic* open(SDL_Joystick* wheel){if(!(SDL_WasInit(SDL_INIT_HAPTIC)&SDL_INIT_HAPTIC)&&!SDL_InitSubSystem(SDL_INIT_HAPTIC))return nullptr;return SDL_OpenHapticFromJoystick(wheel);}
 virtual Uint64 ticks(){return SDL_GetTicks();}
 virtual Uint32 features(SDL_Haptic* h){return SDL_GetHapticFeatures(h);}
 virtual int create(SDL_Haptic* h,const SDL_HapticEffect& e){return SDL_CreateHapticEffect(h,&e);}
 virtual bool update(SDL_Haptic* h,int id,const SDL_HapticEffect&e){return SDL_UpdateHapticEffect(h,id,&e);}
 virtual bool run(SDL_Haptic*h,int id){return SDL_RunHapticEffect(h,id,1);}
 virtual void stop(SDL_Haptic*h,int id){SDL_StopHapticEffect(h,id);}
 virtual void destroy(SDL_Haptic*h,int id){SDL_DestroyHapticEffect(h,id);}
 virtual bool gain(SDL_Haptic*h,int value){return SDL_SetHapticGain(h,value);}
 virtual bool autocenter(SDL_Haptic*h,int value){return SDL_SetHapticAutocenter(h,value);}
 virtual void close(SDL_Haptic*h){SDL_CloseHaptic(h);}
};
class WheelCentering {
 WheelHaptics default_api;WheelHaptics* api;SDL_Haptic* haptic=nullptr;int effect=-1,last_strength=-1,last_center=0;Uint32 features_=0;bool running=false,retry_pending=false;Uint64 retry_after=0;
 std::string status_="NO FORCE FEEDBACK";
 CenteringController controller;bool feedback_active=false,feedback_failed=false;Uint64 next_feedback=0,feedback_retry=0;int commanded_level_=0;
 void clear_effect(){if(effect>=0){api->stop(haptic,effect);api->destroy(haptic,effect);}effect=-1;running=false;commanded_level_=0;}
 bool feedback(int strength,int position,Uint64 now){
  if(!feedback_active){
   // Disable the driver's independent spring before owning the motor torque.
   // A failed disable/gain call must fall back rather than stack two forces.
   if(((features_&SDL_HAPTIC_AUTOCENTER)&&!api->autocenter(haptic,0))||((features_&SDL_HAPTIC_GAIN)&&!api->gain(haptic,100)))return false;
   clear_effect();controller.reset();feedback_active=true;next_feedback=0;
  }
  // 50 Hz motor command ceiling. Game input retains its original polling rate.
  if(now<next_feedback)return true;next_feedback=now+20;
  const int level=controller.sample(position,strength,now);
  if(!level){if(running)api->stop(haptic,effect);running=false;commanded_level_=0;status_="POSITION CENTERING / NEUTRAL";return true;}
  const auto e=constant(level);
  if(effect<0)effect=api->create(haptic,e);
  else if(level!=commanded_level_&&!api->update(haptic,effect,e))return false;
  // Finite pulses expire within 100 ms if the input owner stalls or exits.
  if(effect<0||!api->run(haptic,effect))return false;
  running=true;commanded_level_=level;status_="POSITION CENTERING ACTIVE";return true;
 }

public:
 explicit WheelCentering(WheelHaptics* backend=nullptr):api(backend?backend:&default_api){}
 ~WheelCentering(){detach();}
 WheelCentering(const WheelCentering&)=delete;
 static SDL_HapticEffect constant(int level){SDL_HapticEffect e{};e.type=SDL_HAPTIC_CONSTANT;e.constant.type=SDL_HAPTIC_CONSTANT;e.constant.direction.type=SDL_HAPTIC_CARTESIAN;e.constant.direction.dir[0]=1;e.constant.length=100;e.constant.level=Sint16(std::clamp(level,-32767,32767));return e;}
 static SDL_HapticEffect spring(int strength,int center){SDL_HapticEffect e{};e.type=SDL_HAPTIC_SPRING;e.condition.type=SDL_HAPTIC_SPRING;e.condition.direction.type=SDL_HAPTIC_CARTESIAN;e.condition.direction.dir[0]=1;e.condition.length=SDL_HAPTIC_INFINITY;
  const int value=std::clamp(strength,0,100)*32767/100;e.condition.right_sat[0]=e.condition.left_sat[0]=Uint16(std::clamp(strength,0,100)*65535/100);e.condition.right_coeff[0]=e.condition.left_coeff[0]=Sint16(value);e.condition.center[0]=Sint16(std::clamp(center,-32768,32767));return e;}
 void attach(SDL_Joystick* wheel){detach();if(wheel)haptic=api->open(wheel);if(haptic)features_=api->features(haptic);status_=haptic?"CENTERING READY":"NO FORCE FEEDBACK";}
 void sync(bool enabled,int strength,int center,int position=0){
  strength=enabled?std::clamp(strength,0,100):0;center=std::clamp(center,-32768,32767);
  if(!haptic)return;
  const auto now=api->ticks();
  if(strength&&(features_&SDL_HAPTIC_CONSTANT)&&(!feedback_failed||now>=feedback_retry)){
   if(last_center!=center){controller.reset();next_feedback=0;}
   if(feedback(strength,position,now)){last_strength=strength;last_center=center;retry_pending=false;feedback_failed=false;return;}
   clear_effect();feedback_active=false;controller.reset();feedback_failed=true;feedback_retry=now+1000;last_strength=-1;
  }
  if(feedback_active){clear_effect();feedback_active=false;controller.reset();last_strength=-1;}
  if(last_strength==strength&&last_center==center&&(!retry_pending||api->ticks()<retry_after))return;last_strength=strength;last_center=center;retry_pending=false;
  if(!strength){if(effect>=0&&running)api->stop(haptic,effect);running=false;if(features_&SDL_HAPTIC_AUTOCENTER)api->autocenter(haptic,0);status_="CENTERING OFF";return;}
  // Fallback for devices without usable constant force: retain their spring/auto-center.
  if((features_&SDL_HAPTIC_AUTOCENTER)&&(!(features_&SDL_HAPTIC_GAIN)||api->gain(haptic,strength))&&api->autocenter(haptic,(features_&SDL_HAPTIC_GAIN)?100:strength)){
   if(effect>=0&&running)api->stop(haptic,effect);running=false;status_="DRIVER AUTO-CENTER ACTIVE";return;
  }
  if(features_&SDL_HAPTIC_SPRING){if(features_&SDL_HAPTIC_GAIN)api->gain(haptic,100);auto e=spring(strength,center);if(features_&SDL_HAPTIC_AUTOCENTER)api->autocenter(haptic,0);
   if(effect<0)effect=api->create(haptic,e);else if(!api->update(haptic,effect,e)){api->stop(haptic,effect);api->destroy(haptic,effect);effect=-1;running=false;}
   if(effect>=0&&(running||api->run(haptic,effect))){running=true;status_="CENTERING SPRING ACTIVE";return;}
  }
  status_="CENTERING UNSUPPORTED / UNAVAILABLE";if(features_&(SDL_HAPTIC_AUTOCENTER|SDL_HAPTIC_SPRING)){retry_pending=true;retry_after=api->ticks()+1000;}
 }
 void detach(){if(haptic){if(effect>=0){api->stop(haptic,effect);api->destroy(haptic,effect);}if(features_&SDL_HAPTIC_AUTOCENTER)api->autocenter(haptic,0);if(features_&SDL_HAPTIC_GAIN)api->gain(haptic,100);api->close(haptic);}haptic=nullptr;effect=-1;features_=0;running=false;retry_pending=false;retry_after=0;last_strength=-1;feedback_active=feedback_failed=false;next_feedback=feedback_retry=0;commanded_level_=0;controller.reset();status_="NO FORCE FEEDBACK";}
 int commanded_level()const{return commanded_level_;}
 Uint32 capabilities()const{return features_;}
 const std::string& status()const{return status_;}
};
