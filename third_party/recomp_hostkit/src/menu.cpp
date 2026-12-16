#include "recomp_hostkit/menu.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace rhk::ui {
namespace {Color alpha(Color c,float f){return (c&0xffffffu)|(Color(std::clamp(float(c>>24)*f,0.f,255.f))<<24);}std::string fit(Painter& p,std::string s,float width,bool small=false){if(width<=0)return {};while(!s.empty()&&p.text_width(s,small)>width){if(s.size()<=4)return {};s.erase(s.size()-4,1);if(!s.ends_with("..."))s+="...";}return s;}}
Menu::Menu(std::function<Page(std::string_view)> p,Theme theme):provider(std::move(p)),theme_(theme){if(!provider)throw std::invalid_argument("Menu page provider required");levels.push_back({"root"});}
Page Menu::current(){auto p=provider(page());if(p.rows.size()>128||p.title.size()>128||p.description.size()>256)throw std::runtime_error("Menu page exceeds limits");for(const auto& row:p.rows)if(row.id.empty()||row.id.size()>64||row.label.size()>128||row.help.size()>256||row.max_length>maximum_text_input_length)throw std::runtime_error("Invalid menu row");for(std::size_t i=0;i<p.rows.size();++i)for(std::size_t j=0;j<i;++j)if(p.rows[i].id==p.rows[j].id)throw std::runtime_error("Duplicate menu row id");synchronize(p);return p;}
void Menu::synchronize(const Page& p){auto& level=levels.back();if(p.rows.empty()){level.selected=level.scroll=0;level.selected_id.clear();return;}if(!level.selected_id.empty()){auto it=std::find_if(p.rows.begin(),p.rows.end(),[&](const Row& r){return r.id==level.selected_id;});if(it!=p.rows.end())level.selected=int(it-p.rows.begin());}level.selected=std::clamp(level.selected,0,int(p.rows.size())-1);level.selected_id=p.rows[level.selected].id;level.scroll=std::clamp(level.scroll,0,std::max(0,int(p.rows.size())-(p.cards?4:7)));if(level.selected<level.scroll)level.scroll=level.selected;if(level.selected>=level.scroll+(p.cards?4:7))level.scroll=level.selected-(p.cards?3:6);}
void Menu::open(bool immediate){clear_edit();requested=true;levels={{"root"}};notice_.clear();if(immediate)fade=1;}
void Menu::close(bool immediate){clear_edit();requested=false;if(immediate)fade=0;}
void Menu::update(double seconds){const float dt=float(std::clamp(std::isfinite(seconds)?seconds:0.,0.,.05));fade=std::clamp(fade+(requested?1:-1)*dt/.25f,0.f,1.f);}
void Menu::navigate(std::string page){if(levels.size()>=16)throw std::runtime_error("Menu navigation depth exceeded");clear_edit();levels.push_back({std::move(page)});notice_.clear();}
void Menu::back(){if(editing_){clear_edit();notice_="EDIT CANCELLED";return;}if(levels.size()>1){levels.pop_back();notice_.clear();}else close();}
void Menu::clear_edit(){std::fill(buffer.begin(),buffer.end(),'\0');buffer.clear();edit_id.clear();editing_=false;}
void Menu::key(Key k){if(k==Key::Home){if(requested)close();else open();return;}if(!requested)return;if(k==Key::Back){back();return;}auto p=current();if(p.rows.empty())return;
 if(editing_){if(k==Key::Accept){auto it=std::find_if(p.rows.begin(),p.rows.end(),[&](const Row& r){return r.id==edit_id;});if(it==p.rows.end()||!it->commit){clear_edit();return;}if(it->enabled&&!it->enabled()){notice_="OPTION IS LOCKED";return;}auto error=it->commit(buffer);if(error.empty()){clear_edit();notice_="SAVED";}else notice_=std::move(error);}return;}
 auto& level=levels.back();if(k==Key::Up||k==Key::Down||k==Key::PageUp||k==Key::PageDown){int delta=k==Key::Up?-1:k==Key::Down?1:k==Key::PageUp?-7:7;level.selected=(level.selected+delta+int(p.rows.size())*8)%int(p.rows.size());level.selected_id=p.rows[level.selected].id;synchronize(p);notice_.clear();return;}
 const auto row=p.rows[level.selected];if(row.enabled&&!row.enabled()){notice_=row.help.empty()?"OPTION IS LOCKED":row.help;return;}if(k==Key::Left||k==Key::Right){if(row.adjust)row.adjust(k==Key::Left?-1:1);return;}if(k!=Key::Accept)return;
 if(row.kind==Kind::Text&&row.commit){buffer=row.value?row.value():"";if(buffer.size()>row.max_length)buffer.resize(row.max_length);edit_id=row.id;editing_=true;select_all=true;notice_="TYPE OR PASTE   ENTER SAVES   ESC CANCELS";}
 else if(row.activate)row.activate();else if(row.adjust)row.adjust(1);
}
void Menu::select(int n){auto p=current();if(n<0||n>=int(p.rows.size()))return;levels.back().selected=n;levels.back().selected_id=p.rows[n].id;synchronize(p);}
bool Menu::slider_at(float x,float y){auto p=current();const int n=hit(x,y);if(n<0||x<430||x>790)return false;const auto& row=p.rows[n];if(row.kind!=Kind::Slider||!row.set_fraction||(row.enabled&&!row.enabled()))return false;select(n);row.set_fraction((x-430)/360);return true;}
void Menu::input(std::string_view s){if(!editing_||s.empty())return;auto p=current();const auto it=std::find_if(p.rows.begin(),p.rows.end(),[&](const Row& r){return r.id==edit_id;});if(it==p.rows.end()){clear_edit();return;}if(std::any_of(s.begin(),s.end(),[](unsigned char c){return c<32||c>126;})){notice_="USE ASCII LETTERS AND NUMBERS";return;}const auto available=it->max_length-(select_all?0:std::min(it->max_length,buffer.size()));if(s.size()>available){notice_="TEXT EXCEEDS LIMIT";return;}if(select_all){std::fill(buffer.begin(),buffer.end(),'\0');buffer.clear();select_all=false;}buffer+=s;}
void Menu::erase(){if(!editing_)return;if(select_all){std::fill(buffer.begin(),buffer.end(),'\0');buffer.clear();select_all=false;}else if(!buffer.empty())buffer.pop_back();}
void Menu::select_text(){if(editing_)select_all=true;}void Menu::paste(std::string_view s){while(!s.empty()&&(s.back()=='\r'||s.back()=='\n'))s.remove_suffix(1);input(s);}
float Menu::row_y(const Page& p,int index)const{return (p.root?574.f:474.f)+(index-levels.back().scroll)*(p.cards?102.f:p.root?75.f:66.f);}
int Menu::hit(float x,float y){auto p=current();const float width=p.root?theme_.root_width:theme_.options_width;if(x<0||x>width)return -1;for(int n=levels.back().scroll;n<std::min(int(p.rows.size()),levels.back().scroll+(p.cards?4:7));++n){const float top=row_y(p,n);if(y>=top-2&&y<top+(p.cards?96.f:63.f))return n;}return -1;}
void Menu::draw(Painter& painter){if(!active())return;auto p=current();const float a=opacity(),width=std::min(p.root?theme_.root_width:theme_.options_width,painter.extent().w),footer=painter.extent().h-104;
 painter.rect(0,0,width,footer,alpha(theme_.panel,a));painter.gradient(0,0,width,footer,unsigned(24*a));painter.rect(0,footer,painter.extent().w,104,alpha(theme_.footer,a));
 if(auto logo=painter.brand_size()){const auto factor=std::min(400.f/logo->w,270.f/logo->h);painter.brand((width-logo->w*factor)/2,348-logo->h*factor,logo->w*factor,logo->h*factor,unsigned(255*a));}
 else{painter.text(theme_.title,28,146,alpha(theme_.text,a));painter.text(theme_.subtitle,28,210,alpha(theme_.muted,a),true);}
 painter.text(p.title,28,p.root?474:376,alpha(theme_.accent,a));painter.rect(0,p.root?540:442,width,1,0x443c4550);
 const auto& level=levels.back();for(int n=level.scroll;n<std::min(int(p.rows.size()),level.scroll+(p.cards?4:7));++n){const auto& row=p.rows[n];const float y=row_y(p,n),height=p.cards?96.f:63.f;const bool selected=n==level.selected,enabled=!row.enabled||row.enabled();if(selected){painter.gradient(0,y-2,width-20,height,unsigned(76*a));painter.rect(0,y-2,4,height,alpha(theme_.accent,a));}const auto color=alpha(selected?theme_.text:theme_.muted,a*(enabled?1:.55f));painter.text(fit(painter,row.label,row.value?std::min(374.f,width-56):width-56),28,y+4,color);
  if(row.value){auto value=editing_&&row.id==edit_id?buffer:row.value();if(row.sensitive)value=value.empty()?"EMPTY":"[SET]";if(row.kind==Kind::Toggle||row.kind==Kind::Choice)value="< "+value+" >";
   float value_x=430;
   if(row.kind==Kind::Slider&&row.fraction){const float track=std::max(0.f,std::min(360.f,width-620.f)),fraction=std::clamp(row.fraction(),0.f,1.f);painter.rect(430,y+25,track,6,alpha(theme_.muted,a*.35f));painter.rect(430,y+25,track*fraction,6,alpha(theme_.accent,a));painter.rect(427+track*fraction,y+18,6,20,color);value_x+=track+24;}
   painter.text(fit(painter,value,std::max(0.f,width-value_x-28)),value_x,y+4,color);}
  if(p.cards&&!row.help.empty())painter.text(fit(painter,row.help,width-56,true),28,y+52,alpha(theme_.muted,a),true);
 }
 auto status=!notice_.empty()?notice_:(!p.rows.empty()&&!p.rows[level.selected].help.empty()?p.rows[level.selected].help:p.description);if(!status.empty())painter.text(fit(painter,status,width-56,true),28,footer-40,alpha(theme_.muted,a),true);
 painter.text(fit(painter,"ARROWS / D-PAD  MOVE    ENTER / A  SELECT    ESC / B  BACK    HOME / GUIDE  CLOSE",painter.extent().w-56,true),28,footer+8,alpha(theme_.muted,a),true);
}
}
