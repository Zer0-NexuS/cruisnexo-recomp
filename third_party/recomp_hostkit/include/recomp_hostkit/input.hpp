#pragma once
#include <SDL3/SDL.h>
#include <array>
#include <algorithm>
#include <string_view>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
namespace rhk::ui {
enum class PadKind:unsigned{Button,AxisNegative,AxisPositive,Direction,None};
struct Binding {PadKind kind=PadKind::None;unsigned code=0;bool operator==(const Binding&)const=default;};
struct Action {std::string id,name;std::array<SDL_Scancode,2> keys{};Binding pad{};};
struct Device {SDL_JoystickID id=0;std::string name;};
enum class Capture {None,Keyboard,Gamepad};
enum class InputEvent {Ignored,Capturing,Changed,Cancelled};
class InputMapper {
 struct Open {SDL_JoystickID id=0;SDL_Gamepad* pad=nullptr;};
 std::vector<Action> actions;std::vector<Open> pads;std::array<SDL_JoystickID,2> assigned{};
 std::array<std::vector<SDL_Scancode>,2> keys;std::array<std::vector<Binding>,2> bindings;
 std::array<bool,SDL_SCANCODE_COUNT> held_keys{};Capture capture_=Capture::None;unsigned capture_player=0,capture_action=0;bool armed=false;
 int deadzone_=16000;std::string notice_;
 bool released(unsigned,Capture)const;bool pressed(SDL_Gamepad*,Binding)const;bool valid(Binding)const;
 static bool overlaps(Binding,Binding);std::uint64_t schema()const;void refresh();
public:
 explicit InputMapper(std::vector<Action>);~InputMapper();InputMapper(const InputMapper&)=delete;InputMapper& operator=(const InputMapper&)=delete;
 std::size_t count()const{return actions.size();}const Action& action(unsigned)const;
 SDL_Scancode key(unsigned player,unsigned action)const;Binding binding(unsigned player,unsigned action)const;
 bool assign_key(unsigned,unsigned,SDL_Scancode,std::string&);bool assign_pad(unsigned,unsigned,Binding,std::string&);
 void reset();bool load(const std::filesystem::path&,std::string&);bool save(const std::filesystem::path&,std::string&)const;
 std::uint64_t sample(unsigned player)const;SDL_Gamepad* device(unsigned)const;
 std::vector<Device> devices()const;void select_device(unsigned,SDL_JoystickID);
 std::string device_name(unsigned)const;std::string label(Binding)const;
 void deadzone(int value){deadzone_=std::clamp(value,2000,30000);}int deadzone()const{return deadzone_;}
 void capture(Capture,unsigned player,unsigned action);void cancel();bool capturing()const{return capture_!=Capture::None;}
 InputEvent event(const SDL_Event&);const std::string& notice()const{return notice_;}
};
bool atomic_write(const std::filesystem::path&,std::string_view,std::string& error);
}
