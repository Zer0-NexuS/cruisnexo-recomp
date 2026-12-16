#pragma once
#include "menu.hpp"
#include <SDL3/SDL.h>
#include <array>
namespace rhk::ui {
class SdlOverlay final:public Painter {
 struct Glyph{int advance=0,width=0,bearing=0,left=0,top=0,right=0,bottom=0;SDL_FRect source{};};
 struct Font{SDL_Texture* texture=nullptr;int height=0;std::array<Glyph,95> glyphs{};};
 SDL_Renderer* renderer;std::array<Font,2> fonts{};SDL_Texture* ramp=nullptr;SDL_Texture* logo=nullptr;
 float scale_=1;int output_w=1920,output_h=1080;int held=-1;float repeat=0;
 void font(Font&,const unsigned char*,std::size_t);void geometry();void release();
public:
 explicit SdlOverlay(SDL_Renderer*);~SdlOverlay();SdlOverlay(const SdlOverlay&)=delete;SdlOverlay& operator=(const SdlOverlay&)=delete;
 void set_brand(SDL_Texture* borrowed){logo=borrowed;}
 bool event(const SDL_Event&,Menu&);void update(double seconds,Menu&);void draw(Menu&);
 void spectators(unsigned,const SDL_FRect& viewport);
 Size extent()const override;float text_width(std::string_view,bool small=false)const override;
 void rect(float,float,float,float,Color)override;void gradient(float,float,float,float,unsigned)override;
 void text(std::string_view,float,float,Color,bool small=false)override;
 std::optional<Size> brand_size()const override;void brand(float,float,float,float,unsigned)override;
};
}
