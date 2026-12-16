// Both geometry classification and sampling must observe the draw's epoch.
uint wave_resource_word(uint source,uint index){
 if((ZEUS_RAW_WORD(source+13u)&2u)!=0u){
  uint logical=index-2097152u;
  return ZEUS_RAW_WORD(ZEUS_RAW_WORD(ZEUS_RAW_WORD(source+54u)+logical/1024u)+logical%1024u);
 }
 return ZEUS_RAW_WORD(index);
}
