// license:BSD-3-Clause
// MAME sampling math: Aaron Giles, Vas Crabb, Ryan Holtz.
#ifndef ZEUS_SAMPLING_GLSL
#define ZEUS_SAMPLING_GLSL
#ifndef ZEUS_MATERIAL_WORD
#define ZEUS_MATERIAL_WORD(material,index) data[(material)+(index)]
#endif
#ifndef ZEUS_TEXTURE_WORD
#define ZEUS_TEXTURE_WORD(material,index) data[index]
#endif
#ifndef ZEUS_PALETTE_WORD
#define ZEUS_PALETTE_WORD(material,index) ZEUS_TEXTURE_WORD(material,ZEUS_MATERIAL_WORD(material,1)+(index))
#endif
uint read8(uint material,uint offset){uint word=ZEUS_TEXTURE_WORD(material,ZEUS_MATERIAL_WORD(material,0)+offset/4);return (word>>((offset&3)*8))&255;}
uint texel(uint material,uint mode,uint x,uint y,uint width){
 if(mode==0){uint offset=(y/4)*(width*4)+((x/4)<<3)+((y&3)<<1)+((x/2)&1);return (read8(material,offset)>>(4*(x&1)))&15;}
 if(mode==1)return read8(material,(y/2)*(width*2)+((x/4)<<3)+((y&1)<<2)+(x&3));
 if(mode==2)return read8(material,(y/4)*(width*4)+((x/2)<<3)+((y&3)<<1)+(x&1));
 uint offset=((y/2)*(width*2)+((x/2)<<2)+((y&1)<<1)+(x&1))*2;
 return read8(material,offset)|(read8(material,offset+1)<<8);
}
uint filter4(uint a,uint b,uint c,uint d,uint u,uint v){
 uint result=0;
 // Match the pinned SSE filter: horizontal sums lose one bit before the
 // vertical product. A single 16-bit bilinear sum has different rounding.
 for(uint channel=0;channel<4;channel++){
  uint shift=channel*8;
  uint top=((((a>>shift)&255)*(256-u)+((b>>shift)&255)*u)>>1);
  uint bottom=((((c>>shift)&255)*(256-u)+((d>>shift)&255)*u)>>1);
  result|=((top*(256-v)+bottom*v)>>15)<<shift;
 }
 return result;
}
uint scale_color(uint color,uint factor){
 uint result=0;for(uint c=0;c<4;c++)result|=((((color>>(c*8))&255)*factor)>>8)<<(c*8);return result;
}
uint add_saturated(uint a,uint b){
 uint result=0;for(uint c=0;c<4;c++)result|=min(((a>>(c*8))&255)+((b>>(c*8))&255),255u)<<(c*8);return result;
}

bool sample_material(uint material,int u,int v,uint background,out uint source){
 uint uf=uint(u)&255,vf=uint(v)&255;uint x=uint(max(u>>8,0)),y=uint(max(v>>8,0));
 uint width=ZEUS_MATERIAL_WORD(material,3),mode=ZEUS_MATERIAL_WORD(material,4),source_factor=ZEUS_MATERIAL_WORD(material,7),dest_factor=ZEUS_MATERIAL_WORD(material,8);
 bool keyed=ZEUS_MATERIAL_WORD(material,5)!=0,blend=ZEUS_MATERIAL_WORD(material,9)!=0;
 source=ZEUS_MATERIAL_WORD(material,10);uint coverage=256;
 if(blend&&source_factor==0&&mode!=3&&mode!=4){source=background;return false;}
 if(mode!=5){
  uint a=texel(material,mode,x,y,width);
  if(mode==4){uint rgb=((a&0x7c00)<<9)|((a&0x3e0)<<6)|((a&0x1f)<<3);source=rgb;return true;}
  uint b=texel(material,mode,x+1,y,width),c=texel(material,mode,x,y+1,width),d=texel(material,mode,x+1,y+1,width);
  if(mode==3){
   source_factor=(((a>>8)*(256-uf)+(b>>8)*uf)*(256-vf)+((c>>8)*(256-uf)+(d>>8)*uf)*vf)>>16;
   if(source_factor==0){source=background;return false;}
   dest_factor=256-source_factor;a&=255;b&=255;c&=255;d&=255;blend=true;
  }else if(keyed){
   if(ZEUS_MATERIAL_WORD(material,6)!=0){
    coverage=(((a!=0?256u:0u)*(256-uf)+(b!=0?256u:0u)*uf)*(256-vf)+((c!=0?256u:0u)*(256-uf)+(d!=0?256u:0u)*uf)*vf)>>16;
    if(coverage==0){source=background;return false;}
   }else if(a==0||b==0||c==0||d==0){source=background;return false;}
  }
  uint palette=ZEUS_MATERIAL_WORD(material,1);bool premult=keyed&&ZEUS_MATERIAL_WORD(material,6)!=0;
  source=filter4(premult&&a==0?0:ZEUS_PALETTE_WORD(material,a),premult&&b==0?0:ZEUS_PALETTE_WORD(material,b),premult&&c==0?0:ZEUS_PALETTE_WORD(material,c),premult&&d==0?0:ZEUS_PALETTE_WORD(material,d),uf,vf);
 }
 if(keyed&&ZEUS_MATERIAL_WORD(material,6)!=0){if(!blend){source_factor=256;dest_factor=0;}dest_factor=((dest_factor*coverage)>>8)+(256-coverage);blend=true;}
 if(blend)source=add_saturated(scale_color(source,source_factor),scale_color(background,dest_factor));
 return true;
}
#endif
