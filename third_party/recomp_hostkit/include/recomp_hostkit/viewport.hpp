#pragma once
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace rhk {
inline SDL_FRect fit_viewport(int width,int height,int aspect_width=16,int aspect_height=9){if(width<1||height<1||aspect_width<1||aspect_height<1)throw std::invalid_argument("Invalid viewport");const float scale=std::min(float(width)/aspect_width,float(height)/aspect_height);const float w=aspect_width*scale,h=aspect_height*scale;return {(width-w)/2,(height-h)/2,w,h};}
// Draw opaque or transparent bezel artwork only outside the game aperture.
// Called after game filtering, before spectator/menu overlays. The artwork's
// center may be black; it can never cover the actual game.
inline void draw_bezel(SDL_Renderer* renderer,SDL_Texture* bezel,SDL_FRect game,int width,int height){
 if(!bezel)return;if(width<1||height<1||!std::isfinite(game.x)||!std::isfinite(game.y)||!std::isfinite(game.w)||!std::isfinite(game.h)||game.w<0||game.h<0)throw std::invalid_argument("Invalid bezel viewport");
 const bool clipped=SDL_RenderClipEnabled(renderer);SDL_Rect old{};SDL_GetRenderClipRect(renderer,&old);struct Restore{SDL_Renderer* r;bool active;SDL_Rect clip;~Restore(){SDL_SetRenderClipRect(r,active?&clip:nullptr);}}restore{renderer,clipped,old};
 const int left=std::clamp(int(std::floor(game.x)),0,width),top=std::clamp(int(std::floor(game.y)),0,height),right=std::clamp(int(std::ceil(game.x+game.w)),0,width),bottom=std::clamp(int(std::ceil(game.y+game.h)),0,height);
 const SDL_Rect outside[]={{0,0,width,top},{0,bottom,width,height-bottom},{0,top,left,bottom-top},{right,top,width-right,bottom-top}};SDL_FRect full{0,0,float(width),float(height)};
 for(auto area:outside){if(area.w<=0||area.h<=0)continue;if(clipped){SDL_Rect intersection{};if(!SDL_GetRectIntersection(&area,&old,&intersection))continue;area=intersection;}SDL_SetRenderClipRect(renderer,&area);SDL_RenderTexture(renderer,bezel,nullptr,&full);}
}
}
