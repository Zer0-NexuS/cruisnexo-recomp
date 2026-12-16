// Isolate corrupt car-select floor palettes for original gray palette sampling.
// Identify the complete material/asset signature on GPU. Other floor palettes,
// car assets, track graphics and native hardware-feedback pixels are retained.
bool corrupt_floor_overlay(uint source){
 if(data[1]==0u||(data[source+14]&0xffffu)!=0x1du||data[source+45]!=0x020204u||data[source+49]!=0x4000u||data[source+47]!=96u)return false;
 const uint texture=2097152u+112640u;
 if(data[source+51]!=texture)return false;
 const uint green[8]=uint[8](0x080008u,0x080808u,0x081008u,0x081808u,0x082008u,0x082808u,0x083008u,0x083808u);
 const uint white[8]=uint[8](0u,0u,0x080808u,0x080808u,0x101010u,0x181818u,0x181818u,0x202020u);
 bool is_green=true,is_white=true;
 for(uint i=0u;i<8u;++i){uint c=palette_color(source,i);is_green=is_green&&c==green[i];is_white=is_white&&c==white[i];}
 if(!is_green&&!is_white)return false;
 // The address alone is insufficient: Wave RAM is reused for other assets.
 const uint offsets[8]=uint[8](0u,1u,17u,255u,512u,4095u,8191u,16383u);
 const uint signature[8]=uint[8](0x0f0f100fu,0x0808090fu,0x0f0f1b1fu,0x1018100fu,0x1818181fu,0x1f1b1b1bu,0x0e0e111bu,0x080f0b0fu);
 for(uint i=0u;i<8u;++i)if(wave_resource_word(source,texture+offsets[i])!=signature[i])return false;
 return true;
}
