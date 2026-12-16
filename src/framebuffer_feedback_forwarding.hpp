#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <span>
// Hardware bus write forwarding only. Retains literal register writes and
// previously observed GPU words. It never decodes geometry, shades pixels,
// reads a displayed frame, or supplies the presentation image.
class FramebufferFeedbackForwarding {
 static constexpr uint32_t page_words=64;
 struct Page {
  std::array<uint32_t,page_words> words{};
  uint64_t known=0,epoch=0;uint32_t uniform=0;bool all_uniform=false;
 };
 uint32_t size,pages;uint64_t epoch=1;
 std::unique_ptr<Page[]> color,depth;
 void check(uint32_t first,uint32_t count)const{if(!count||uint64_t(first)+count>size)throw std::out_of_range("Framebuffer feedback range");}
 void write(Page* plane,uint32_t first,uint32_t count,uint32_t value){
  while(count){uint32_t offset=first%page_words,n=std::min(count,page_words-offset);auto& p=plane[first/page_words];
   if(offset==0&&n==page_words){p.epoch=epoch;p.all_uniform=true;p.uniform=value;p.known=~uint64_t(0);}
   else {
    if(p.epoch!=epoch){p.epoch=epoch;p.known=0;p.all_uniform=false;}
    if(!p.all_uniform||p.uniform!=value){
     if(p.all_uniform){p.words.fill(p.uniform);p.all_uniform=false;}
     std::fill_n(p.words.begin()+offset,n,value);
     p.known|=(n==64?~uint64_t(0):((uint64_t(1)<<n)-1)<<offset);
    }
   }
   first+=n;count-=n;
  }
 }
 std::optional<uint32_t> read(const Page* plane,uint32_t address)const{
  const auto& p=plane[address/page_words];if(p.epoch!=epoch||!(p.known&(uint64_t(1)<<(address%page_words))))return {};
  return p.all_uniform?p.uniform:p.words[address%page_words];
 }
 void observed_words(Page* plane,uint32_t first,std::span<const uint32_t> words){
  while(!words.empty()){uint32_t offset=first%page_words,n=std::min<uint32_t>(words.size(),page_words-offset);auto& p=plane[first/page_words];
   if(p.epoch!=epoch){p.epoch=epoch;p.known=0;p.all_uniform=false;}
   if(p.all_uniform){p.words.fill(p.uniform);p.all_uniform=false;}
   std::copy_n(words.begin(),n,p.words.begin()+offset);
   p.known|=(n==64?~uint64_t(0):((uint64_t(1)<<n)-1)<<offset);first+=n;words=words.subspan(n);
  }
 }
public:
 explicit FramebufferFeedbackForwarding(uint32_t words=512*2048):size(words),pages((words+page_words-1)/page_words),color(std::make_unique<Page[]>(pages)),depth(std::make_unique<Page[]>(pages)){if(words<2)throw std::invalid_argument("Framebuffer feedback size");}
 void invalidate(){
  if(++epoch==0){for(uint32_t i=0;i<pages;++i){color[i].epoch=0;depth[i].epoch=0;}epoch=1;}
 }
 void literal_write(uint32_t address,uint32_t count,uint32_t value,int32_t z,uint8_t channels){
  check(address,count);if(channels&~3u)throw std::invalid_argument("Framebuffer feedback channels");
  if(channels&1)write(color.get(),address,count,value);if(channels&2)write(depth.get(),address,count,uint32_t(z));
 }
 std::optional<std::array<uint32_t,3>> lookup(uint32_t address)const{
  check(address,2);auto a=read(color.get(),address),b=read(color.get(),address+1),z=read(depth.get(),address);
  if(!a||!b||!z)return {};return std::array<uint32_t,3>{*a,*b,*z};
 }
 void observe(uint32_t address,const std::array<uint32_t,3>& values){
  check(address,2);write(color.get(),address,1,values[0]);write(color.get(),address+1,1,values[1]);write(depth.get(),address,1,values[2]);
 }
 void observe_range(uint32_t address,std::span<const uint32_t> colors,std::span<const uint32_t> depths){
  if(colors.size()!=depths.size()||colors.size()>size)throw std::out_of_range("Framebuffer feedback observation size");
  check(address,uint32_t(colors.size()));observed_words(color.get(),address,colors);observed_words(depth.get(),address,depths);
 }
 uint64_t memory_bytes()const{return uint64_t(pages)*sizeof(Page)*2;}
};
