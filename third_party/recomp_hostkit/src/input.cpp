#include "recomp_hostkit/input.hpp"
#include <algorithm>
#include <fstream>
#include <atomic>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif
namespace rhk::ui {
namespace {
bool reserved(SDL_Scancode k){return k==SDL_SCANCODE_HOME||k==SDL_SCANCODE_ESCAPE||k==SDL_SCANCODE_F11;}
Binding axis_direction(unsigned d){return {d==0||d==2?PadKind::AxisNegative:PadKind::AxisPositive,unsigned(d<2?SDL_GAMEPAD_AXIS_LEFTY:SDL_GAMEPAD_AXIS_LEFTX)};}
unsigned dpad(unsigned d){constexpr unsigned b[]{SDL_GAMEPAD_BUTTON_DPAD_UP,SDL_GAMEPAD_BUTTON_DPAD_DOWN,SDL_GAMEPAD_BUTTON_DPAD_LEFT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT};return b[d];}
}
bool atomic_write(const std::filesystem::path& path,std::string_view text,std::string& error){
 if(text.size()>16384){error="Settings exceed size limit";return false;}try{if(path.has_parent_path())std::filesystem::create_directories(path.parent_path());auto temp=path;static std::atomic<std::uint64_t> sequence=0;
#ifdef _WIN32
 const auto process=GetCurrentProcessId();
#else
 const auto process=getpid();
#endif
 temp+=".tmp."+std::to_string(process)+"."+std::to_string(sequence.fetch_add(1));
 struct Cleanup{std::filesystem::path path;~Cleanup(){std::error_code ec;std::filesystem::remove(path,ec);}}cleanup{temp};{std::ofstream f(temp,std::ios::binary|std::ios::trunc);f.write(text.data(),std::streamsize(text.size()));f.flush();if(!f)throw std::runtime_error("Cannot write settings");}
#ifdef _WIN32
 if(!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("Cannot replace settings file");
#else
 std::filesystem::rename(temp,path);
#endif
 error.clear();return true;}catch(const std::exception& e){error=e.what();return false;}
}
InputMapper::InputMapper(std::vector<Action> a):actions(std::move(a)){if(actions.empty()||actions.size()>32)throw std::invalid_argument("Provide1..32 input actions");for(const auto& x:actions)if(x.id.empty()||x.id.size()>32||x.name.empty()||x.name.size()>64||!valid(x.pad))throw std::invalid_argument("Invalid action catalog");for(std::size_t i=0;i<actions.size();++i)for(std::size_t j=0;j<i;++j)if(actions[i].id==actions[j].id)throw std::invalid_argument("Duplicate action identifier");reset();refresh();}
InputMapper::~InputMapper(){for(auto& p:pads)SDL_CloseGamepad(p.pad);}
void InputMapper::refresh(){
 for(auto it=pads.begin();it!=pads.end();){if(!SDL_GamepadConnected(it->pad)){for(auto& id:assigned)if(id==it->id)id=0;SDL_CloseGamepad(it->pad);it=pads.erase(it);}else ++it;}
 int count=0;auto* ids=SDL_GetGamepads(&count);for(int i=0;i<count&&pads.size()<8;++i)if(std::none_of(pads.begin(),pads.end(),[&](const Open& p){return p.id==ids[i];}))if(auto* pad=SDL_OpenGamepad(ids[i])){pads.push_back({ids[i],pad});for(auto& slot:assigned)if(!slot){slot=ids[i];break;}}SDL_free(ids);
}
bool InputMapper::valid(Binding b)const{switch(b.kind){case PadKind::Button:return b.code<SDL_GAMEPAD_BUTTON_COUNT&&b.code!=SDL_GAMEPAD_BUTTON_GUIDE;case PadKind::AxisNegative:return b.code<SDL_GAMEPAD_AXIS_LEFT_TRIGGER;case PadKind::AxisPositive:return b.code<SDL_GAMEPAD_AXIS_COUNT;case PadKind::Direction:return b.code<4;case PadKind::None:return b.code==0;}return false;}
bool InputMapper::overlaps(Binding a,Binding b){if(a.kind==PadKind::None||b.kind==PadKind::None)return false;if(a==b)return true;if(a.kind==PadKind::Direction){if(b.kind==PadKind::Button&&b.code==dpad(a.code))return true;if(axis_direction(a.code)==b)return true;}if(b.kind==PadKind::Direction&&a.kind!=PadKind::Direction)return overlaps(b,a);return false;}
void InputMapper::reset(){for(unsigned p=0;p<2;++p){keys[p].clear();bindings[p].clear();for(const auto& a:actions){if(a.keys[p]<SDL_SCANCODE_UNKNOWN||a.keys[p]>=SDL_SCANCODE_COUNT||reserved(a.keys[p]))throw std::invalid_argument("Invalid default keyboard action");keys[p].push_back(a.keys[p]);bindings[p].push_back(a.pad);}for(unsigned i=0;i<actions.size();++i)for(unsigned j=0;j<i;++j)if((keys[p][i]!=SDL_SCANCODE_UNKNOWN&&keys[p][i]==keys[p][j])||overlaps(bindings[p][i],bindings[p][j]))throw std::invalid_argument("Overlapping default controls");}deadzone_=16000;cancel();}
const Action& InputMapper::action(unsigned i)const{return actions.at(i);}SDL_Scancode InputMapper::key(unsigned p,unsigned a)const{return keys.at(p).at(a);}Binding InputMapper::binding(unsigned p,unsigned a)const{return bindings.at(p).at(a);}
bool InputMapper::assign_key(unsigned p,unsigned a,SDL_Scancode k,std::string& error){if(p>=2||a>=actions.size()||k<SDL_SCANCODE_UNKNOWN||k>=SDL_SCANCODE_COUNT||reserved(k)){error="Reserved or invalid key";return false;}if(k!=SDL_SCANCODE_UNKNOWN)for(unsigned i=0;i<actions.size();++i)if(i!=a&&keys[p][i]==k){keys[p][i]=keys[p][a];break;}keys[p][a]=k;error.clear();return true;}
bool InputMapper::assign_pad(unsigned p,unsigned a,Binding b,std::string& error){if(p>=2||a>=actions.size()||!valid(b)){error="Reserved or invalid controller input";return false;}int conflict=-1;for(unsigned i=0;i<actions.size();++i)if(i!=a&&overlaps(bindings[p][i],b)){if(conflict>=0){error="Input overlaps several existing assignments";return false;}conflict=int(i);}if(conflict>=0)bindings[p][conflict]=bindings[p][a];bindings[p][a]=b;error.clear();return true;}
SDL_Gamepad* InputMapper::device(unsigned player)const{if(player>1)return nullptr;for(const auto& p:pads)if(p.id==assigned[player])return p.pad;return nullptr;}
std::vector<Device> InputMapper::devices()const{std::vector<Device> out;for(const auto& p:pads){const char* name=SDL_GetGamepadName(p.pad);out.push_back({p.id,name?std::string(name).substr(0,64):"GAMEPAD"});}return out;}
void InputMapper::select_device(unsigned player,SDL_JoystickID id){if(player>1)throw std::invalid_argument("Invalid player");if(id&&std::none_of(pads.begin(),pads.end(),[&](const Open& p){return p.id==id;}))throw std::invalid_argument("Controller is disconnected");if(id&&assigned[1-player]==id)assigned[1-player]=assigned[player];assigned[player]=id;}
std::string InputMapper::device_name(unsigned p)const{auto* pad=device(p);if(!pad)return "NO CONTROLLER";const auto* name=SDL_GetGamepadName(pad);return name?std::string(name).substr(0,64):"GAMEPAD";}
bool InputMapper::pressed(SDL_Gamepad* pad,Binding b)const{if(!pad)return false;switch(b.kind){case PadKind::Button:return SDL_GetGamepadButton(pad,SDL_GamepadButton(b.code));case PadKind::AxisNegative:return SDL_GetGamepadAxis(pad,SDL_GamepadAxis(b.code))<-deadzone_;case PadKind::AxisPositive:return SDL_GetGamepadAxis(pad,SDL_GamepadAxis(b.code))>deadzone_;case PadKind::Direction:return SDL_GetGamepadButton(pad,SDL_GamepadButton(dpad(b.code)))||pressed(pad,axis_direction(b.code));case PadKind::None:return false;}return false;}
std::uint64_t InputMapper::sample(unsigned p)const{if(p>1)return 0;int count=0;const bool* keyboard=SDL_GetKeyboardState(&count);auto* pad=device(p);std::uint64_t bits=0;for(unsigned a=0;a<actions.size();++a)if((keys[p][a]>0&&keys[p][a]<count&&keyboard[keys[p][a]])||pressed(pad,bindings[p][a]))bits|=std::uint64_t(1)<<a;return bits;}
std::string InputMapper::label(Binding b)const{if(b.kind==PadKind::None)return "UNBOUND";if(b.kind==PadKind::Direction){constexpr const char* n[]{"DPAD UP / LEFT STICK","DPAD DOWN / LEFT STICK","DPAD LEFT / LEFT STICK","DPAD RIGHT / LEFT STICK"};return n[b.code];}if(b.kind==PadKind::Button){const char* n=SDL_GetGamepadStringForButton(SDL_GamepadButton(b.code));return n?n:"BUTTON";}const char* n=SDL_GetGamepadStringForAxis(SDL_GamepadAxis(b.code));return std::string(n?n:"AXIS")+(b.kind==PadKind::AxisNegative?" -":" +");}
bool InputMapper::released(unsigned p,Capture type)const{if(type==Capture::Keyboard)return std::none_of(held_keys.begin(),held_keys.end(),[](bool b){return b;});auto* pad=device(p);if(!pad)return true;for(unsigned b=0;b<SDL_GAMEPAD_BUTTON_COUNT;++b)if(SDL_GetGamepadButton(pad,SDL_GamepadButton(b)))return false;for(unsigned a=0;a<SDL_GAMEPAD_AXIS_COUNT;++a){const auto v=SDL_GetGamepadAxis(pad,SDL_GamepadAxis(a));if(v>deadzone_||v<-deadzone_)return false;}return true;}
void InputMapper::capture(Capture kind,unsigned p,unsigned a){if(kind==Capture::None||p>1||a>=actions.size())throw std::invalid_argument("Invalid binding capture");if(kind==Capture::Gamepad&&!device(p)){notice_="CONNECT A CONTROLLER FIRST";return;}capture_=kind;capture_player=p;capture_action=a;armed=false;notice_="RELEASE HELD INPUTS, THEN PRESS THE NEW INPUT";}
void InputMapper::cancel(){capture_=Capture::None;armed=false;notice_.clear();}
InputEvent InputMapper::event(const SDL_Event& e){
 if(e.type==SDL_EVENT_GAMEPAD_ADDED||e.type==SDL_EVENT_GAMEPAD_REMOVED)refresh();if(e.type==SDL_EVENT_WINDOW_FOCUS_LOST)held_keys.fill(false);
 if((e.type==SDL_EVENT_KEY_DOWN||e.type==SDL_EVENT_KEY_UP)&&e.key.scancode>=0&&e.key.scancode<SDL_SCANCODE_COUNT)held_keys[e.key.scancode]=e.type==SDL_EVENT_KEY_DOWN;
 if(!capturing())return InputEvent::Ignored;
 if((e.type==SDL_EVENT_KEY_DOWN&&(e.key.scancode==SDL_SCANCODE_ESCAPE||e.key.scancode==SDL_SCANCODE_HOME))||(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN&&e.gbutton.button==SDL_GAMEPAD_BUTTON_GUIDE)){cancel();notice_="ASSIGNMENT CANCELLED";return InputEvent::Cancelled;}
 if(capture_==Capture::Gamepad&&!device(capture_player)){cancel();notice_="CONTROLLER DISCONNECTED";return InputEvent::Cancelled;}
 if(!armed){if(released(capture_player,capture_)){armed=true;notice_="PRESS THE NEW INPUT";}return InputEvent::Capturing;}
 std::string error;bool assigned_ok=false;
 if(capture_==Capture::Keyboard&&e.type==SDL_EVENT_KEY_DOWN&&!e.key.repeat)assigned_ok=assign_key(capture_player,capture_action,e.key.scancode,error);
 if(capture_==Capture::Gamepad){const auto id=assigned[capture_player];if(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN&&e.gbutton.which==id)assigned_ok=assign_pad(capture_player,capture_action,{PadKind::Button,e.gbutton.button},error);if(e.type==SDL_EVENT_GAMEPAD_AXIS_MOTION&&e.gaxis.which==id&&(e.gaxis.value>deadzone_||e.gaxis.value<-deadzone_))assigned_ok=assign_pad(capture_player,capture_action,{e.gaxis.value<0?PadKind::AxisNegative:PadKind::AxisPositive,e.gaxis.axis},error);}
 if(assigned_ok){cancel();notice_="ASSIGNMENT SAVED / DUPLICATES SWAPPED";return InputEvent::Changed;}if(!error.empty())notice_=error;return InputEvent::Capturing;
}
std::uint64_t InputMapper::schema()const{std::uint64_t hash=14695981039346656037ull;for(const auto& a:actions){for(unsigned char c:a.id){hash^=c;hash*=1099511628211ull;}hash^=0;hash*=1099511628211ull;}return hash;}
bool InputMapper::save(const std::filesystem::path& path,std::string& error)const{std::ostringstream f;f<<"RHK_INPUT 1\nSCHEMA "<<schema()<<"\nDEADZONE "<<deadzone_<<'\n';for(unsigned p=0;p<2;++p)for(unsigned a=0;a<actions.size();++a)f<<"BIND "<<p<<' '<<a<<' '<<unsigned(keys[p][a])<<' '<<unsigned(bindings[p][a].kind)<<' '<<bindings[p][a].code<<'\n';return atomic_write(path,f.str(),error);}
bool InputMapper::load(const std::filesystem::path& path,std::string& error){
 try{const auto size=std::filesystem::file_size(path);if(size>16384)throw std::runtime_error("Input profile exceeds limit");std::ifstream f(path,std::ios::binary);std::array<char,16385> buffer{};f.read(buffer.data(),buffer.size());const auto read=f.gcount();if(read<0||read>16384)throw std::runtime_error("Input profile exceeds limit");std::string text(buffer.data(),std::size_t(read));if(text.size()!=size)throw std::runtime_error("Cannot read input profile");std::istringstream input(text);std::string line,tag;unsigned version=0;std::getline(input,line);{std::istringstream s(line);if(!(s>>tag>>version)||tag!="RHK_INPUT"||version!=1||!(s>>std::ws).eof())throw std::runtime_error("Input profile version mismatch");}
  auto next_keys=keys;auto next_bindings=bindings;int dz=16000;bool has_schema=false,has_deadzone=false;std::array<std::vector<bool>,2> seen{std::vector<bool>(actions.size()),std::vector<bool>(actions.size())};
  while(std::getline(input,line)){std::istringstream s(line);if(!(s>>tag))continue;if(tag=="SCHEMA"){std::uint64_t value=0;if(has_schema||!(s>>value)||value!=schema())throw std::runtime_error("Input action schema mismatch");has_schema=true;}else if(tag=="DEADZONE"){if(has_deadzone||!(s>>dz)||dz<2000||dz>30000)throw std::runtime_error("Invalid deadzone");has_deadzone=true;}else if(tag=="BIND"){unsigned p,a,k,kind,code;if(!(s>>p>>a>>k>>kind>>code)||p>=2||a>=actions.size()||seen[p][a]||k>=SDL_SCANCODE_COUNT||reserved(SDL_Scancode(k))||kind>unsigned(PadKind::None)||!valid({PadKind(kind),code}))throw std::runtime_error("Invalid input profile binding");seen[p][a]=true;next_keys[p][a]=SDL_Scancode(k);next_bindings[p][a]={PadKind(kind),code};}else throw std::runtime_error("Unknown input profile field");if(!(s>>std::ws).eof())throw std::runtime_error("Trailing input profile data");}
  if(!has_schema||!has_deadzone)throw std::runtime_error("Incomplete input profile");for(unsigned p=0;p<2;++p)for(unsigned a=0;a<actions.size();++a){if(!seen[p][a])throw std::runtime_error("Missing input binding");for(unsigned b=0;b<a;++b)if((next_keys[p][a]!=SDL_SCANCODE_UNKNOWN&&next_keys[p][a]==next_keys[p][b])||overlaps(next_bindings[p][a],next_bindings[p][b]))throw std::runtime_error("Overlapping input bindings");}keys=std::move(next_keys);bindings=std::move(next_bindings);deadzone_=dz;error.clear();return true;
 }catch(const std::exception& e){error=e.what();return false;}
}
}
