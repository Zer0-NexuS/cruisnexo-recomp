// Original car-select floor palette, captured read-only from the game.
// SHA256 4da0d26398dbdd65dde9892a83c2ed2694e4754a631a14cea505545d2fc41af9
// Switch constants avoid a dynamically indexed per-invocation local array.
uint original_gray_floor_color(uint index){
 switch(index){
  case 0u:return 0x101020u;
  case 1u:return 0x101820u;
  case 2u:return 0x181820u;
  case 3u:return 0x181828u;
  case 4u:return 0x201820u;
  case 5u:return 0x201828u;
  case 6u:return 0x182028u;
  case 7u:return 0x202020u;
  case 8u:return 0x202028u;
  case 9u:return 0x202030u;
  case 10u:return 0x282028u;
  case 11u:return 0x282030u;
  case 12u:return 0x202828u;
  case 13u:return 0x202830u;
  case 14u:return 0x282828u;
  case 15u:return 0x282830u;
  case 16u:return 0x282838u;
  case 17u:return 0x302830u;
  case 18u:return 0x302838u;
  case 19u:return 0x283030u;
  case 20u:return 0x382830u;
  case 21u:return 0x283038u;
  case 22u:return 0x382838u;
  case 23u:return 0x303030u;
  case 24u:return 0x303038u;
  case 25u:return 0x303040u;
  case 26u:return 0x383030u;
  case 27u:return 0x383038u;
  case 28u:return 0x383040u;
  case 29u:return 0x303838u;
  case 30u:return 0x303840u;
  case 31u:return 0x383838u;
  case 32u:return 0x383840u;
  case 33u:return 0x403838u;
  case 34u:return 0x403840u;
  case 35u:return 0x384040u;
  case 36u:return 0x404040u;
  case 37u:return 0x404048u;
  case 38u:return 0x484040u;
  case 39u:return 0x484048u;
  case 40u:return 0x404848u;
  case 41u:return 0x484840u;
  case 42u:return 0x484848u;
  case 43u:return 0x484850u;
  case 44u:return 0x504848u;
  case 45u:return 0x504850u;
  case 46u:return 0x485050u;
  case 47u:return 0x505050u;
  case 48u:return 0x505058u;
  case 49u:return 0x585058u;
  case 50u:return 0x585858u;
  case 51u:return 0x585860u;
  case 52u:return 0x605858u;
  case 53u:return 0x605860u;
  case 54u:return 0x606060u;
  case 55u:return 0x485098u;
  default:return 0u;
 }
}
