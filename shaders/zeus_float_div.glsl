// Correctly rounded IEEE binary32 division, round to nearest, ties to even.
// Core 32-bit integer operations only: no vendor extension, Float64 or Int64.
// Vulkan OpFDiv permits 2.5 ULP error; cancellation in clipped geometry can
// amplify that error. Keep this operation in geometry, not the pixel loop.
uint zeus_div_bits(uint a,uint b){
 uint sign=(a^b)&0x80000000u,aa=a&0x7fffffffu,bb=b&0x7fffffffu;
 if(aa>0x7f800000u)return a|0x00400000u;
 if(bb>0x7f800000u)return b|0x00400000u;
 if((aa==0u&&bb==0u)||(aa==0x7f800000u&&bb==0x7f800000u))return 0x7fc00000u;
 if(aa==0x7f800000u||bb==0u)return sign|0x7f800000u;
 if(aa==0u||bb==0x7f800000u)return sign;
 int ea=int(aa>>23),eb=int(bb>>23);uint ma=aa&0x7fffffu,mb=bb&0x7fffffu;
 if(ea==0){int shift=23-findMSB(ma);ma<<=uint(shift);ea=1-shift;}else ma|=0x800000u;
 if(eb==0){int shift=23-findMSB(mb);mb<<=uint(shift);eb=1-shift;}else mb|=0x800000u;
 int exponent=ea-eb+127;
 if(ma<mb){ma<<=1;--exponent;}
 // The native quotient is only an estimate. Normalized inputs keep OpFDiv
 // inside its guaranteed precision domain, including subnormal original inputs.
 // Correct its small error using the exact 48-bit product/residual in uint pairs.
 uint quotient,remainder;
 if(ma==mb){quotient=0x800000u;remainder=0u;}
 else{
  precise float estimate=(float(ma)/float(mb))*8388608.0;
  quotient=uint(estimate);
  uint high,low;umulExtended(quotient,mb,high,low);
  uint numerator_high=ma>>9,numerator_low=ma<<23;
  for(uint adjust=0u;adjust<4u;++adjust){
   if(high<numerator_high||(high==numerator_high&&low<=numerator_low))break;
   --quotient;uint before=low;low-=mb;high-=uint(before<mb);
  }
  uint residual_high=numerator_high-high-uint(numerator_low<low);
  remainder=numerator_low-low;
  for(uint adjust=0u;adjust<4u&&residual_high==0u&&remainder>=mb;++adjust){++quotient;remainder-=mb;}
  // A conforming normalized division needs at most three corrections. Keep a
  // generic exact fallback if a device returns an estimate outside that bound.
  if(residual_high!=0u||remainder>=mb){
   quotient=1u;remainder=ma-mb;
   for(uint remaining=23u;remaining!=0u;--remaining){
    if(remainder==0u){quotient<<=remaining;break;}
    remainder<<=1;quotient<<=1;
    if(remainder>=mb){remainder-=mb;quotient|=1u;}
   }
  }
 }
 if(exponent<=0){
  if(exponent< -23)return sign;
  uint shift=uint(1-exponent),lost=quotient&((1u<<shift)-1u),midpoint=1u<<(shift-1u);
  quotient>>=shift;
  if(lost>midpoint||(lost==midpoint&&(remainder!=0u||(quotient&1u)!=0u)))++quotient;
  return sign|quotient;
 }
 uint twice=remainder<<1;
 if(twice>mb||(twice==mb&&(quotient&1u)!=0u))++quotient;
 if(quotient==0x1000000u){quotient>>=1;++exponent;}
 if(exponent>=255)return sign|0x7f800000u;
 return sign|(uint(exponent)<<23)|(quotient&0x7fffffu);
}
float zeus_div(float a,float b){return uintBitsToFloat(zeus_div_bits(floatBitsToUint(a),floatBitsToUint(b)));}
vec2 zeus_div(vec2 a,float b){return vec2(zeus_div(a.x,b),zeus_div(a.y,b));}
