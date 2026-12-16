#pragma once
#include <cstdint>
#include <stdexcept>
#include <string_view>

enum class InternalResolution:uint32_t { HD720=720, FullHD1080=1080 };
struct InternalRenderSize {
 uint32_t width,height;
 constexpr uint32_t storage_rows()const{return (2048u*height+399u)/400u;}
 constexpr uint32_t storage_pixels()const{return width*storage_rows();}
 constexpr uint32_t yedge(uint32_t row)const{return uint64_t(row)*height/400u;}
 constexpr uint64_t buffer_capacity()const{return height==720?64ull*1024*1024:128ull*1024*1024;}
};
constexpr InternalRenderSize internal_render_size(InternalResolution mode){
 switch(mode){
  case InternalResolution::HD720:return {1280,720};
  case InternalResolution::FullHD1080:return {1920,1080};
 }
 throw std::invalid_argument("Internal rendering supports only 1280x720 or 1920x1080");
}
inline InternalResolution parse_internal_resolution(std::string_view text){
 if(text=="1280x720"||text=="720p")return InternalResolution::HD720;
 if(text=="1920x1080"||text=="1080p")return InternalResolution::FullHD1080;
 throw std::invalid_argument("Internal rendering supports only 1280x720 or 1920x1080");
}
constexpr std::string_view internal_resolution_name(InternalResolution mode){
 const auto size=internal_render_size(mode);
 return size.height==720?"1280x720":"1920x1080";
}
