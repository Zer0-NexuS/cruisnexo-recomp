#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace rhk::ui {
// An online invitation includes an HTTPS origin and a private room key.
// Keep input bounded while allowing the complete supported invitation.
inline constexpr std::size_t maximum_text_input_length=384;
using Color=std::uint32_t;
struct Size{float w=0,h=0;};
struct Theme {Color accent=0xffe7785d,text=0xfff0ede5,muted=0xff9fafbe,panel=0xee080c12,footer=0xee080c12;float options_width=1160,root_width=436;std::string title="RECOMP HOSTKIT",subtitle="GAME OVERLAY / ONLINE PLAY";};
enum class Key{Up,Down,Left,Right,Accept,Back,Home,PageUp,PageDown};
enum class Kind{Action,Toggle,Choice,Text,Label,Slider};
struct Row {
 std::string id,label,help;Kind kind=Kind::Action;
 std::function<std::string()> value;std::function<void()> activate;
 std::function<void(int)> adjust;std::function<bool()> enabled;
 std::function<std::string(std::string_view)> commit;std::size_t max_length=256;
 bool sensitive=false;
 std::function<float()> fraction;
 std::function<void(float)> set_fraction;
};
struct Page {std::string title,description;std::vector<Row> rows;bool root=false,cards=false;};
class Painter {
public:
 virtual ~Painter()=default;
 virtual Size extent()const=0;
 virtual float text_width(std::string_view,bool small=false)const=0;
 virtual void rect(float x,float y,float w,float h,Color)=0;
 virtual void gradient(float x,float y,float w,float h,unsigned alpha)=0;
 virtual void text(std::string_view,float x,float y,Color,bool small=false)=0;
 virtual std::optional<Size> brand_size()const=0;
 virtual void brand(float x,float y,float w,float h,unsigned alpha)=0;
};
class Menu {
 struct Level {std::string page,selected_id;int selected=0,scroll=0;};
 std::function<Page(std::string_view)> provider;std::vector<Level> levels;
 bool requested=false,editing_=false,select_all=true;float fade=0;
 std::string buffer,edit_id,notice_;Theme theme_;
 Page current();void synchronize(const Page&);float row_y(const Page&,int)const;
 void clear_edit();
public:
 explicit Menu(std::function<Page(std::string_view)>,Theme={});
 void open(bool immediate=false);void close(bool immediate=false);bool is_open()const{return requested;}
 bool active()const{return requested||fade>0;}bool editing()const{return editing_;}
 float opacity()const{return fade*fade*(3-2*fade);}void update(double seconds);
 void navigate(std::string page);void back();void key(Key);void select(int);
 void input(std::string_view);void erase();void select_text();void paste(std::string_view);
 void notice(std::string text){notice_=std::move(text);}const std::string& notice()const{return notice_;}
 std::string page()const{return levels.empty()?"root":levels.back().page;}
 int selection()const{return levels.empty()?0:levels.back().selected;}
 int hit(float x,float y);void draw(Painter&);
 bool slider_at(float x,float y);
 void clear_notice(){notice_.clear();}
};
}
