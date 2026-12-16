// Dimensions are chosen from the two validated internal render modes.
// Prefix word 9 is the per-view height; word 4 remains backing-store rows.
uint presentation_width(){return ZEUS_RAW_WORD(3u)!=0u?ZEUS_RAW_WORD(3u):1920u;}
uint presentation_height(){return ZEUS_RAW_WORD(9u)!=0u?ZEUS_RAW_WORD(9u):1080u;}
