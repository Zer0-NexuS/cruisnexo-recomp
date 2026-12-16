#pragma once
#include "zeus_adapter.hpp"
#include "zeus_model_metadata.hpp"

// Command/resource submission only. No vertex decoding, projection, clipping,
// material interpretation, scan conversion or pixel calculations run here.
namespace gpu_raw {
using Command=std::array<uint32_t,64>;
inline Command draw(PortableZeus& z,const uint32_t* packet,uint32_t descriptor){
 if(z.m_atlantis||z.m_yScale)throw GraphicsDependency("Unsupported raw Vulkan command layout");
 Command out{};std::copy_n(packet,10,out.begin());out[10]=zeus_model_metadata.word_offset;out[11]=zeus_model_metadata.word_count;out[12]=zeus_model_metadata.quad_words;out[14]=descriptor;
 out[15]=z.m_zeusbase[0x66];out[16]=z.m_zeusbase[0x68];out[17]=z.m_zeusbase[0x78];
 out[18]=z.m_zeusbase[0x6a];out[19]=z.m_zeusbase[0x6b];out[20]=z.m_zeusbase[0x6c];
 out[21]=z.m_useZOffset;out[22]=std::bit_cast<uint32_t>(z.zeus_light[2]);out[23]=std::bit_cast<uint32_t>(z.m_system==z.CRUSNEXO?2.0f:0.5f);
 for(unsigned y=0;y<3;++y)for(unsigned x=0;x<3;++x)out[24+y*3+x]=std::bit_cast<uint32_t>(z.zeus_matrix[y][x]);
 for(unsigned p=0;p<4;++p)out[33+p]=std::bit_cast<uint32_t>(z.zeus_trans[p]);
 out[37]=uint32_t(z.zeus_cliprect.min_x);out[38]=uint32_t(z.zeus_cliprect.max_x+1);out[39]=uint32_t(z.zeus_cliprect.min_y);out[40]=uint32_t(z.zeus_cliprect.max_y+1);
 out[43]=uint32_t(z.display.cycles);out[44]=uint32_t(z.display.cycles>>32);
 out[45]=z.m_renderRegs[0x40];out[46]=z.m_renderRegs[0xc];out[47]=z.m_renderRegs[0xd];out[48]=z.m_renderRegs[6];out[49]=z.m_renderRegs[0x14];out[50]=z.m_renderRegs[0x15];
 out[53]=z.frame_addr_from_xy(0,0,true);out[54]=512;return out;
}
inline Command fill(uint32_t address,uint32_t count,uint32_t color,int32_t depth,uint8_t channels,bool clear_event=false){
 if(!count||uint64_t(address)+count>WAVERAM1_WIDTH*WAVERAM1_HEIGHT*2ULL||(channels&~3u))throw GraphicsDependency("Invalid GPU framebuffer fill");
 Command out{};out[56]=1;out[57]=address;out[58]=count;out[59]=color;out[60]=uint32_t(depth);out[61]=channels;out[62]=clear_event?1:0;return out;
}
}
