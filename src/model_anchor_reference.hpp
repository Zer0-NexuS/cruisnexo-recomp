#pragma once
#include "zeus_model_metadata.hpp"
#include <cmath>
// Independent diagnostic oracle. The Windows renderer uses the GPU equivalent.
inline float reference_model_anchor_x(const PortableZeus& z,float fallback){
 const auto m=zeus_model_metadata;if(!m.word_count)return fallback;
 if(m.word_count>2048||m.quad_words<10||m.quad_words>512||(m.quad_words&1))return 256;
 float lo=1e9f,hi=-1e9f;uint32_t used=0;auto word=[&](uint32_t i){return z.m_waveram[(m.word_offset+i)&4194303u];};
 float s=std::ldexp(1.f,int(z.m_zeusbase[0x66])-0x8e);
 while(used<m.word_count){uint32_t cmd=word(used)>>24;bool quad=cmd==0x38||cmd==0x2d||cmd==0xa7||cmd==0xaf;uint32_t size=quad?m.quad_words:2;
  if(used+size>m.word_count)return 256;if(cmd==0x36&&((word(used)>>16)&0x7f)==0x66)return 256;
  if(quad){if(cmd!=0x38&&cmd!=0x2d)return 256;
   for(uint32_t i=0;i<4;++i){uint32_t shift=(i&1)*16;float x=float(int16_t(word(used+(i<2?2:8))>>shift))*s,y=float(int16_t(word(used+(i<2?3:9))>>shift))*s,d=float(int16_t(word(used+(i<2?6:7))>>shift))*s;
    float tx=x*z.zeus_matrix[0][0]+y*z.zeus_matrix[0][1]+d*z.zeus_matrix[0][2]+z.zeus_trans[0],tz=x*z.zeus_matrix[2][0]+y*z.zeus_matrix[2][1]+d*z.zeus_matrix[2][2]+z.zeus_trans[2];if(tz!=0)return 256;float px=tx*(float(1u<<z.m_zeusbase[0x6c])/2.f)+std::bit_cast<float>(z.m_zeusbase[0x6a]);lo=std::min(lo,px);hi=std::max(hi,px);
   }
  }used+=size;
 }return lo<=hi?(lo+hi)*.5f:256.f;
}
