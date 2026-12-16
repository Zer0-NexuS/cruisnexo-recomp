// Exact repeated Float32 addition. Within one normal sign/exponent interval,
// adding a fixed Float32 value advances by a fixed number of ULPs. Half-ULP
// ties settle on an even mantissa; checking two steps verifies that parity.
// Skip only as far as the current interval's mantissa boundary. All exponent
// changes, cancellation, subnormals and exceptional values use literal adds.
float zeus_add_prefix(float value,float delta,uint remaining){
 precise float v=value;
 while(remaining!=0u){
  precise float a=v+delta;--remaining;
  if(remaining==0u||a==v)return a;
  uint b0=floatBitsToUint(v),b1=floatBitsToUint(a);
  precise float b=a+delta;uint b2=floatBitsToUint(b);
  uint exponent=b1&0x7f800000u;
  if(exponent!=0u&&exponent!=0x7f800000u&&((b0^b1)&0xff800000u)==0u&&((b1^b2)&0xff800000u)==0u){
   int step=int(b1)-int(b0);
   if(step!=0&&int(b2)-int(b1)==step){
    uint room=step>0?0x7fffffu-(b1&0x7fffffu):(b1&0x7fffffu);
    uint skip=min(remaining,room/uint(abs(step)));
    a=uintBitsToFloat(b1+uint(step*int(skip)));remaining-=skip;
   }
  }
  v=a;
 }
 return v;
}
