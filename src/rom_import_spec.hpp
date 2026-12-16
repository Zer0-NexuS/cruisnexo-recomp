// ROM identity hashes and reconstruction layout; no game bytes.
#pragma once
struct RomChipSpec {const char* name;uint32_t offset,size;const char* sha256;bool interleaved;};
struct RomRegionSpec {const char* name;uint32_t size;uint8_t fill;const RomChipSpec* chips;size_t count;};
static constexpr RomChipSpec chips_dcs[]={
{"cruisn_exotica_u2_rev.1.0.u2",0u,2097152u,"02c5b0688b28803813600a9c3e60ba293a5d9e974a11e31a062178177bbf3399",false},
{"cruisn_exotica_u2_rev.1.0.u2",2097152u,2097152u,"02c5b0688b28803813600a9c3e60ba293a5d9e974a11e31a062178177bbf3399",false},
{"cruisn_exotica_u3_rev.1.0.u3",4194304u,4194304u,"06543fc82019c98829f846f8a8218464c54985c3183f874357d0d8a88df1182f",false},
{"cruisn_exotica_u4_rev.1.0.u4",8388608u,4194304u,"5a1c429bf7a2ae12ace621e608c0455b65cd406f66cee8fd8ad5d729f792e6b9",false},
};
static constexpr RomChipSpec chips_maindata[]={
{"cruisn_exotica_u10_rev_2.4.u10",0u,2097152u,"5727fb486d2b0b3cffd93dca0b1a751f046c063ace0a7b11420716b8490b5307",true},
{"cruisn_exotica_u11_rev_2.4.u11",2u,2097152u,"2e3ccba0c6811182b9bf605028d1dde7f6025f590e2c9cc333afce16cd9b6a8d",true},
{"cruisn_exotica_u12_rev.1.0.u12",4194304u,2097152u,"62433911c750095795e63a83605aad0951b9704876613b6dae0d08b38dcad143",true},
{"cruisn_exotica_u13_rev.1.0.u13",4194306u,2097152u,"d309a19321beff3d37a736a1ca4df3311ec5b9c5393010b329466cabc20ff56b",true},
};
static constexpr RomChipSpec chips_bankeddata[]={
{"cruisn_exotica_u14_rev.1.0.u14",0u,4194304u,"04f5e9fca967bfe26b57c17ab77cc503d7e6072ae7f6eea962c52626ae6bf02f",true},
{"cruisn_exotica_u15_rev.1.0.u15",2u,4194304u,"d0ad65d2ef11040ec8724124eb5ba510a89e60676f93563cc09f60472a4a7d25",true},
{"cruisn_exotica_u16_rev.1.0.u16",8388608u,4194304u,"9bae95453e54bdf711b3001598db41a8c69c71cf93c621825c1aea58b1f13f31",true},
{"cruisn_exotica_u17_rev.1.0.u17",8388610u,4194304u,"e8cc5f103ed89de10c408c097a246a20dcada0f66511a82b288e7d389fc01f45",true},
{"cruisn_exotica_u22_rev.1.0.u22",16777216u,4194304u,"f7f2963733f5f44cb01a84d8da132ab286ab014a952f595e3e1fbcb0092bfb16",true},
{"cruisn_exotica_u23_rev.1.0.u23",16777218u,4194304u,"451724c468cb478e87ec10c6700a67ba43f90de4bb0f4cd870799ec4a225eb33",true},
{"cruisn_exotica_u24_rev.1.0.u24",25165824u,4194304u,"566694d0af01856ed29fa2b76d1f4016e285c4f7701a6892787eeb27353ae78a",true},
{"cruisn_exotica_u25_rev.1.0.u25",25165826u,4194304u,"3af5d02ed45ac94b3853c395a4721cc57bb188b87a67eea181210b6dac9d0677",true},
{"cruisn_exotica_u18_rev.1.0.u18",33554432u,4194304u,"e917c777f72693308daa02ec6f232383a8acc1c3be61ff5e1f0c8abc03510b5d",true},
{"cruisn_exotica_u19_rev.1.0.u19",33554434u,4194304u,"2b548a27c16a76b0f73af36cbe26d712af8032f23d00339335560e104b26abb2",true},
};
static constexpr RomRegionSpec rom_regions[]={
{"dcs",12582912u,255,chips_dcs,std::size(chips_dcs)},
{"maindata",8388608u,0,chips_maindata,std::size(chips_maindata)},
{"bankeddata",50331648u,0,chips_bankeddata,std::size(chips_bankeddata)},
};
