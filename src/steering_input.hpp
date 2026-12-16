#pragma once
#include "steering_curve.hpp"
#include "wheel_centering.hpp"
#include "recomp_hostkit/input.hpp"
#include <SDL3/SDL.h>
#include <fstream>
#include <sstream>
#include <map>

// SDL access stays on the existing main/input owner thread. No timer, smoothing,
// speed-dependent scaling or floating-point curve is inserted into gameplay.
class SteeringInput {
 SDL_Joystick* wheel_=nullptr;std::string requested_guid_;
 static std::string guid(SDL_JoystickID id){char value[33]{};SDL_GUIDToString(SDL_GetJoystickGUIDForID(id),value,sizeof(value));return value;}
public:
 enum class Mode {Auto,Gamepad,Wheel};
 WheelCentering centering;int centering_strength=35;
 SteeringProfile gamepad,wheel;Mode mode=Mode::Auto;int axis=0,gas_axis=-1,brake_axis=-1;bool gas_invert=false,brake_invert=false;
 explicit SteeringInput(WheelHaptics* backend=nullptr):centering(backend){wheel.deadzone=50;}
 ~SteeringInput(){centering.detach();if(wheel_)SDL_CloseJoystick(wheel_);}
 SteeringInput(const SteeringInput&)=delete;
 std::vector<rhk::ui::Device> devices()const{int n=0;auto ids=SDL_GetJoysticks(&n);std::vector<rhk::ui::Device> out;for(int i=0;i<n&&out.size()<16;++i){auto name=SDL_GetJoystickNameForID(ids[i]);out.push_back({ids[i],name?std::string(name).substr(0,64):"JOYSTICK"});}SDL_free(ids);return out;}
 SDL_JoystickID device_id()const{return wheel_?SDL_GetJoystickID(wheel_):0;}
 std::string device_name()const{auto n=wheel_?SDL_GetJoystickName(wheel_):nullptr;return n?std::string(n).substr(0,64):"CONNECT / SELECT WHEEL";}
 int axes()const{return wheel_?std::clamp(SDL_GetNumJoystickAxes(wheel_),0,64):0;}
 bool connected()const{return wheel_&&SDL_JoystickConnected(wheel_);}
 bool active(bool gamepad_connected=false)const{return connected()&&(mode==Mode::Wheel||(mode==Mode::Auto&&!gamepad_connected));}
 std::uint8_t resolve(int gamepad_amplitude,bool gamepad_connected,bool blocked=false)const{
  if(blocked)return 128;
  if(mode==Mode::Wheel)return connected()?pin():128;
  return active(gamepad_connected)?pin():steering_pin(gamepad_amplitude);
 }
 void select(SDL_JoystickID id){
  if(id==device_id())return;
  SDL_Joystick* next=id?SDL_OpenJoystick(id):nullptr;if(id&&!next)throw std::runtime_error(SDL_GetError());
  const auto next_guid=id?guid(id):std::string{};
  if(next_guid!=requested_guid_){wheel.minimum=-32768;wheel.center=0;wheel.maximum=32767;axis=0;gas_axis=brake_axis=-1;}
  centering.detach();if(wheel_)SDL_CloseJoystick(wheel_);wheel_=next;requested_guid_=next_guid;centering.attach(wheel_);
 }
 void refresh(){
  if(wheel_&&!SDL_JoystickConnected(wheel_)){centering.detach();SDL_CloseJoystick(wheel_);wheel_=nullptr;}
  if(wheel_)return;for(const auto& d:devices())if((!requested_guid_.empty()&&guid(d.id)==requested_guid_)||(requested_guid_.empty()&&SDL_GetJoystickTypeForID(d.id)==SDL_JOYSTICK_TYPE_WHEEL)){select(d.id);return;}
 }
 void refresh_centering(){centering.attach(connected()?wheel_:nullptr);}
 void sync_centering(bool focused){
  auto physical=wheel;physical.sensitivity=100;physical.deadzone=0;physical.inverted=false;
  centering.sync(focused&&connected()&&axis>=0&&axis<axes(),centering_strength,wheel.center,steering_amplitude(raw(),physical));
 }
 int raw()const{return connected()&&axis>=0&&axis<axes()?SDL_GetJoystickAxis(wheel_,axis):wheel.center;}
 std::uint8_t pin()const{return steering_map(raw(),wheel);}
 int pedal(int selected,bool invert)const{if(!connected()||selected<0||selected>=axes())return -1;const int raw=SDL_GetJoystickAxis(wheel_,selected);const int value=invert?32767-raw:raw+32768;return (std::int64_t(value)*255+32767)/65535;}
 void change_axis(int direction){const int n=axes();if(!n)return;axis=(axis+direction+n)%n;wheel.minimum=-32768;wheel.center=0;wheel.maximum=32767;}
 static void calibrate(SteeringProfile& p,int which,int raw){
  if(which<0||which>2||raw< -32768||raw>32767)throw std::invalid_argument("Invalid calibration sample");
  auto next=p;if(which==1)next.center=raw;
  else {if(raw==p.center)throw std::invalid_argument("Turn fully to the requested end stop first");
   if(raw<p.center)next.minimum=raw;else next.maximum=raw;
   next.inverted=which==0?raw>p.center:raw<p.center;}
  if(!next.valid())throw std::invalid_argument("Move fully to that position; keep centre between both end stops");p=next;
 }
 std::string serialize()const{
  std::ostringstream s;s<<"CEX_STEERING 3\nMODE "<<int(mode)<<"\nDEVICE "<<(requested_guid_.empty()?"NONE":requested_guid_)<<"\nAXES "<<axis<<' '<<gas_axis<<' '<<brake_axis<<' '<<gas_invert<<' '<<brake_invert<<'\n';
  auto profile=[&](const char* name,const SteeringProfile& p){s<<name<<' '<<p.sensitivity<<' '<<p.deadzone<<' '<<p.minimum<<' '<<p.center<<' '<<p.maximum<<' '<<p.inverted<<'\n';};profile("GAMEPAD",gamepad);profile("WHEEL",wheel);s<<"CENTERING "<<centering_strength<<'\n';return s.str();
 }
 bool legacy_profile=false;
 void parse(std::string_view text){
  if(text.size()>4096)throw std::invalid_argument("Steering profile exceeds limit");std::istringstream f{std::string(text)};std::string line,tag;int version=0;
  std::getline(f,line);{std::istringstream h(line);if(!(h>>tag>>version)||tag!="CEX_STEERING"||(version<1||version>3)||!(h>>std::ws).eof())throw std::invalid_argument("Invalid steering profile");}
  auto stick=gamepad,w=wheel;int mode_value=0,a=0,g=-1,b=-1,gi=0,bi=0,spring=35;std::string device;unsigned mask=0;
  while(std::getline(f,line)){std::istringstream row(line);if(!(row>>tag))continue;unsigned bit=0;
   if(tag=="MODE"){bit=1;if(!(row>>mode_value)||mode_value<0||mode_value>2)throw std::invalid_argument("Invalid steering mode");}
   else if(tag=="DEVICE"){bit=2;if(!(row>>device)||(device!="NONE"&&(device.size()!=32||device.find_first_not_of("0123456789abcdef")!=std::string::npos)))throw std::invalid_argument("Invalid wheel identity");}
   else if(tag=="CENTERING"){bit=32;if(!(row>>spring)||spring<0||spring>100)throw std::invalid_argument("Invalid centering strength");}
   else if(tag=="AXES"){bit=4;if(!(row>>a>>g>>b>>gi>>bi)||a<0||a>63||g< -1||g>63||b< -1||b>63||gi<0||gi>1||bi<0||bi>1)throw std::invalid_argument("Invalid wheel axes");}
   else if(tag=="GAMEPAD"||tag=="WHEEL"){bit=tag=="GAMEPAD"?8:16;auto& p=tag=="GAMEPAD"?stick:w;int inverted=0;if(!(row>>p.sensitivity>>p.deadzone>>p.minimum>>p.center>>p.maximum>>inverted)||inverted<0||inverted>1||!p.valid())throw std::invalid_argument("Invalid steering curve");p.inverted=inverted;}
   else throw std::invalid_argument("Unknown steering setting");if((mask&bit)||!(row>>std::ws).eof())throw std::invalid_argument("Duplicate or trailing steering settings");mask|=bit;
  }
  if((mask&31)!=31)throw std::invalid_argument("Incomplete steering settings");
  if(version==2){
   if(stick.sensitivity==100)stick.sensitivity=SteeringProfile::default_sensitivity;
   if(w.sensitivity==100)w.sensitivity=SteeringProfile::default_sensitivity;
   if(stick.deadzone==500)stick.deadzone=SteeringProfile::default_deadzone;
  }
  legacy_profile=version==1;gamepad=stick;wheel=w;centering_strength=spring;mode=Mode(mode_value);axis=a;gas_axis=g;brake_axis=b;gas_invert=gi;brake_invert=bi;requested_guid_=device=="NONE"?"":device;
 }
 void load(const std::filesystem::path& path){if(!std::filesystem::exists(path))return;if(std::filesystem::file_size(path)>4096)throw std::invalid_argument("Steering profile exceeds limit");std::ifstream f(path);std::ostringstream data;data<<f.rdbuf();parse(data.str());if(legacy_profile){
  // D20 could capture calibration while its incorrect centering effect was active.
  // Keep a recoverable original, then initialize the corrected source policy.
  auto backup=path;backup+=".D20.bak";if(!std::filesystem::exists(backup))std::filesystem::copy_file(path,backup);
  gamepad=SteeringProfile{};wheel=SteeringProfile{};wheel.deadzone=50;mode=Mode::Auto;centering_strength=35;legacy_profile=false;save(path);
 }}
 void save(const std::filesystem::path& path)const{std::string error;if(!rhk::ui::atomic_write(path,serialize(),error))throw std::runtime_error(error);}
};
