#include "recomp_hostkit/overlay_sdl.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace rhk::ui {
namespace {
#include "../assets/menu_fonts.inc"
struct Restore {
 struct State {
  SDL_Rect viewport{},clip{};float sx=1,sy=1;bool clipped=false,view=false;
  int lw=0,lh=0;SDL_RendererLogicalPresentation logical=SDL_LOGICAL_PRESENTATION_DISABLED;
  void read(SDL_Renderer* r){view=SDL_RenderViewportSet(r);SDL_GetRenderViewport(r,&viewport);clipped=SDL_RenderClipEnabled(r);SDL_GetRenderClipRect(r,&clip);SDL_GetRenderScale(r,&sx,&sy);SDL_GetRenderLogicalPresentation(r,&lw,&lh,&logical);}
  void apply(SDL_Renderer* r){SDL_SetRenderLogicalPresentation(r,lw,lh,logical);SDL_SetRenderScale(r,sx,sy);SDL_SetRenderViewport(r,view?&viewport:nullptr);SDL_SetRenderClipRect(r,clipped?&clip:nullptr);}
 } previous,window;
 SDL_Renderer* r;SDL_Texture* target;SDL_BlendMode blend{};Uint8 red=0,green=0,blue=0,alpha=0;
 explicit Restore(SDL_Renderer* rr):r(rr),target(SDL_GetRenderTarget(r)){
  previous.read(r);SDL_GetRenderDrawColor(r,&red,&green,&blue,&alpha);SDL_GetRenderDrawBlendMode(r,&blend);
  SDL_SetRenderTarget(r,nullptr);window.read(r);SDL_SetRenderLogicalPresentation(r,0,0,SDL_LOGICAL_PRESENTATION_DISABLED);SDL_SetRenderScale(r,1,1);SDL_SetRenderViewport(r,nullptr);SDL_SetRenderClipRect(r,nullptr);
 }
 ~Restore(){window.apply(r);SDL_SetRenderTarget(r,target);previous.apply(r);SDL_SetRenderDrawColor(r,red,green,blue,alpha);SDL_SetRenderDrawBlendMode(r,blend);}
};
}
SdlOverlay::SdlOverlay(SDL_Renderer* r):renderer(r){if(!r)throw std::invalid_argument("Overlay renderer required");try{font(fonts[0],menu_font_large,sizeof(menu_font_large));font(fonts[1],menu_font_small,sizeof(menu_font_small));std::array<std::uint32_t,512> pixels{};for(unsigned i=0;i<512;++i)pixels[i]=((255*(511-i)/511)<<24)|0xffffff;ramp=SDL_CreateTexture(r,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STATIC,512,1);if(!ramp||!SDL_UpdateTexture(ramp,nullptr,pixels.data(),512*4))throw std::runtime_error(SDL_GetError());SDL_SetTextureBlendMode(ramp,SDL_BLENDMODE_BLEND);SDL_SetTextureScaleMode(ramp,SDL_SCALEMODE_LINEAR);}catch(...){release();throw;}}
SdlOverlay::~SdlOverlay(){release();}void SdlOverlay::release(){for(auto& f:fonts){SDL_DestroyTexture(f.texture);f.texture=nullptr;}SDL_DestroyTexture(ramp);ramp=nullptr;}
void SdlOverlay::font(Font& f,const unsigned char* bytes,std::size_t size){
 std::size_t at=0;auto word=[&](){if(at+2>size)throw std::runtime_error("Truncated menu font");unsigned n=(unsigned(bytes[at])<<8)|bytes[at+1];at+=2;return n;};f.height=int(word());if(f.height<1||f.height>96)throw std::runtime_error("Invalid font height");int cell=0;std::array<std::size_t,95> offsets{};
 for(unsigned i=0;i<95;++i){auto& g=f.glyphs[i];g.advance=int(word());g.width=int(word());g.bearing=std::int16_t(word());if(g.advance<1||g.advance>96||g.width>96||at+std::size_t(g.width)*f.height>size)throw std::runtime_error("Invalid menu glyph");offsets[i]=at;at+=std::size_t(g.width)*f.height;cell=std::max(cell,g.width);}if(at!=size)throw std::runtime_error("Trailing font bytes");
 const int w=cell*16,h=f.height*6;std::vector<std::uint32_t> pixels(std::size_t(w)*h);
 for(unsigned i=0;i<95;++i){auto& g=f.glyphs[i];const int x=int(i%16)*cell,y=int(i/16)*f.height;g.source={float(x),float(y),float(g.width),float(f.height)};g.left=g.width;g.top=f.height;for(int row=0;row<f.height;++row)for(int col=0;col<g.width;++col){const auto a=bytes[offsets[i]+std::size_t(row)*g.width+col];pixels[std::size_t(y+row)*w+x+col]=(std::uint32_t(a)<<24)|0xffffff;if(a){g.left=std::min(g.left,col);g.top=std::min(g.top,row);g.right=std::max(g.right,col+1);g.bottom=std::max(g.bottom,row+1);}}}
 f.texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STATIC,w,h);if(!f.texture||!SDL_UpdateTexture(f.texture,nullptr,pixels.data(),w*4))throw std::runtime_error(SDL_GetError());SDL_SetTextureBlendMode(f.texture,SDL_BLENDMODE_BLEND);SDL_SetTextureScaleMode(f.texture,SDL_SCALEMODE_LINEAR);
}
void SdlOverlay::geometry(){if(!SDL_GetRenderOutputSize(renderer,&output_w,&output_h))throw std::runtime_error(SDL_GetError());scale_=std::max(.001f,std::min(output_w/1920.f,output_h/1080.f));}
Size SdlOverlay::extent()const{return {output_w/scale_,output_h/scale_};}
float SdlOverlay::text_width(std::string_view s,bool small)const{float width=0;for(unsigned char c:s)width+=fonts[small].glyphs[c>=32&&c<=126?c-32:'?'-32].advance;return width;}
void SdlOverlay::rect(float x,float y,float w,float h,Color c){SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);SDL_SetRenderDrawColor(renderer,Uint8(c>>16),Uint8(c>>8),Uint8(c),Uint8(c>>24));SDL_FRect r{x*scale_,y*scale_,w*scale_,h*scale_};SDL_RenderFillRect(renderer,&r);}
void SdlOverlay::gradient(float x,float y,float w,float h,unsigned a){SDL_SetTextureAlphaMod(ramp,Uint8(std::min(a,255u)));SDL_FRect r{x*scale_,y*scale_,w*scale_,h*scale_};SDL_RenderTexture(renderer,ramp,nullptr,&r);}
void SdlOverlay::text(std::string_view value,float x,float y,Color color,bool small){auto& f=fonts[small];SDL_SetTextureColorMod(f.texture,Uint8(color>>16),Uint8(color>>8),Uint8(color));SDL_SetTextureAlphaMod(f.texture,Uint8(color>>24));for(unsigned char c:value){auto& g=f.glyphs[c>=32&&c<=126?c-32:'?'-32];if((c=='<'||c=='>')&&g.right>g.left){const float l=x+g.bearing+g.left,r=x+g.bearing+g.right,t=y+g.top,b=y+g.bottom,back=c=='<'?r:l,tip=c=='<'?l:r,a=float(color>>24)/255;SDL_Vertex points[3]={{{back*scale_,t*scale_},{1,.878f,.188f,a},{}},{{back*scale_,b*scale_},{1,.537f,0,a},{}},{{tip*scale_,(t+b)*.5f*scale_},{1,.71f,.094f,a},{}}};SDL_RenderGeometry(renderer,nullptr,points,3,nullptr,0);}else if(c!=' '){SDL_FRect dest{(x+g.bearing)*scale_,y*scale_,g.width*scale_,f.height*scale_};SDL_RenderTexture(renderer,f.texture,&g.source,&dest);}x+=g.advance;}}
std::optional<Size> SdlOverlay::brand_size()const{if(!logo)return {};float w=0,h=0;if(!SDL_GetTextureSize(logo,&w,&h)||w<=0||h<=0)return {};return Size{w,h};}
void SdlOverlay::brand(float x,float y,float w,float h,unsigned a){if(!logo)return;Uint8 previous=255;SDL_GetTextureAlphaMod(logo,&previous);SDL_SetTextureAlphaMod(logo,Uint8(std::min(a,255u)));SDL_FRect rect{x*scale_,y*scale_,w*scale_,h*scale_};SDL_RenderTexture(renderer,logo,nullptr,&rect);SDL_SetTextureAlphaMod(logo,previous);}
bool SdlOverlay::event(const SDL_Event& e,Menu& menu){
 if(e.type==SDL_EVENT_KEY_DOWN&&e.key.scancode==SDL_SCANCODE_HOME&&!e.key.repeat){menu.key(Key::Home);return true;}
 if(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN&&e.gbutton.button==SDL_GAMEPAD_BUTTON_GUIDE){menu.key(Key::Home);return true;}
 if(!menu.is_open()){held=-1;return false;}
 if(e.type==SDL_EVENT_TEXT_INPUT){menu.input(e.text.text);return true;}
 if(e.type==SDL_EVENT_KEY_DOWN){const auto k=e.key.scancode;if(menu.editing()&&(e.key.mod&SDL_KMOD_CTRL)){
   if(k==SDL_SCANCODE_A){menu.select_text();return true;}if(k==SDL_SCANCODE_V){char* raw=SDL_GetClipboardText();if(raw){std::size_t n=0;while(n<=256&&raw[n])++n;if(n<=256)menu.paste({raw,n});else menu.notice("PASTED TEXT EXCEEDS LIMIT");SDL_free(raw);}return true;}}
  if(menu.editing()&&(k==SDL_SCANCODE_BACKSPACE||k==SDL_SCANCODE_DELETE)){menu.erase();return true;}
  switch(k){case SDL_SCANCODE_UP:menu.key(Key::Up);break;case SDL_SCANCODE_DOWN:menu.key(Key::Down);break;case SDL_SCANCODE_LEFT:menu.key(Key::Left);break;case SDL_SCANCODE_RIGHT:menu.key(Key::Right);break;case SDL_SCANCODE_RETURN:case SDL_SCANCODE_KP_ENTER:menu.key(Key::Accept);break;case SDL_SCANCODE_ESCAPE:menu.key(Key::Back);break;case SDL_SCANCODE_PAGEUP:menu.key(Key::PageUp);break;case SDL_SCANCODE_PAGEDOWN:menu.key(Key::PageDown);break;default:break;}return true;
 }
 if(e.type==SDL_EVENT_GAMEPAD_BUTTON_UP){if(e.gbutton.button==held)held=-1;return true;}
 if(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN){const int b=e.gbutton.button;std::optional<Key> key;if(b==SDL_GAMEPAD_BUTTON_DPAD_UP)key=Key::Up;else if(b==SDL_GAMEPAD_BUTTON_DPAD_DOWN)key=Key::Down;else if(b==SDL_GAMEPAD_BUTTON_DPAD_LEFT)key=Key::Left;else if(b==SDL_GAMEPAD_BUTTON_DPAD_RIGHT)key=Key::Right;else if(b==SDL_GAMEPAD_BUTTON_SOUTH)key=Key::Accept;else if(b==SDL_GAMEPAD_BUTTON_EAST)key=Key::Back;if(key){menu.key(*key);if(b>=SDL_GAMEPAD_BUTTON_DPAD_UP&&b<=SDL_GAMEPAD_BUTTON_DPAD_RIGHT){held=b;repeat=.35f;}}return true;}
 if(e.type==SDL_EVENT_MOUSE_MOTION||e.type==SDL_EVENT_MOUSE_BUTTON_DOWN){geometry();float x=e.type==SDL_EVENT_MOUSE_MOTION?e.motion.x:e.button.x,y=e.type==SDL_EVENT_MOUSE_MOTION?e.motion.y:e.button.y;if(auto* window=SDL_GetRenderWindow(renderer)){int w=0,h=0;SDL_GetWindowSize(window,&w,&h);if(w>0&&h>0){x*=float(output_w)/w;y*=float(output_h)/h;}}const int row=menu.hit(x/scale_,y/scale_);if(row>=0){menu.select(row);const bool pressed=e.type==SDL_EVENT_MOUSE_BUTTON_DOWN&&e.button.button==SDL_BUTTON_LEFT;const bool dragging=e.type==SDL_EVENT_MOUSE_MOTION&&(e.motion.state&SDL_BUTTON_LMASK);if((pressed||dragging)&&menu.slider_at(x/scale_,y/scale_))return true;if(pressed)menu.key(Key::Accept);}return true;}
 if(e.type==SDL_EVENT_MOUSE_WHEEL){if(e.wheel.y)menu.key(e.wheel.y>0?Key::Up:Key::Down);return true;}return false;
}
void SdlOverlay::update(double dt,Menu& menu){menu.update(dt);if(!menu.is_open()){held=-1;return;}if(held>=0){repeat-=float(std::clamp(dt,0.,.05));if(repeat<=0){repeat+=.08f;menu.key(held==SDL_GAMEPAD_BUTTON_DPAD_UP?Key::Up:held==SDL_GAMEPAD_BUTTON_DPAD_DOWN?Key::Down:held==SDL_GAMEPAD_BUTTON_DPAD_LEFT?Key::Left:Key::Right);}}const auto window=SDL_GetRenderWindow(renderer);if(menu.editing()){if(!SDL_TextInputActive(window))SDL_StartTextInput(window);}else if(SDL_TextInputActive(window))SDL_StopTextInput(window);}
void SdlOverlay::draw(Menu& menu){Restore state(renderer);geometry();menu.draw(*this);}
void SdlOverlay::spectators(unsigned count,const SDL_FRect& v){Restore state(renderer);count=std::min(count,8u);const float factor=v.h/1080.f;if(factor<=0)return;const auto label=std::to_string(count);const float width=(38+text_width(label,true))*factor,x=v.x+(v.w-width)/2,y=v.y+v.h-40*factor;
 SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);SDL_SetRenderDrawColor(renderer,0,0,0,144);SDL_FRect backing{x-9*factor,y-4*factor,width+18*factor,36*factor};SDL_RenderFillRect(renderer,&backing);SDL_SetRenderDrawColor(renderer,240,237,229,255);SDL_FPoint eye[33];for(unsigned i=0;i<=16;++i){float t=i/16.f;eye[i]={x+28*t*factor,y+(16-28*t*(1-t))*factor};}for(unsigned i=1;i<=16;++i){float t=1-i/16.f;eye[16+i]={x+28*t*factor,y+(16+28*t*(1-t))*factor};}SDL_RenderLines(renderer,eye,33);
 SDL_Vertex pupil[18];pupil[0]={{x+14*factor,y+16*factor},{.941f,.929f,.898f,1},{}};for(unsigned i=0;i<=16;++i){const float a=6.2831853f*i/16;pupil[i+1]={{x+(14+3.5f*std::cos(a))*factor,y+(16+3.5f*std::sin(a))*factor},{.941f,.929f,.898f,1},{}};}int indices[48];for(unsigned i=0;i<16;++i){indices[i*3]=0;indices[i*3+1]=i+1;indices[i*3+2]=i+2;}SDL_RenderGeometry(renderer,nullptr,pupil,18,indices,48);
 const float before=scale_;scale_=factor;text(label,x/factor+38,y/factor,0xfff0ede5,true);scale_=before;
}
}
