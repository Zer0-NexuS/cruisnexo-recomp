#pragma once
#include <cstdint>
// Match original CPU/device timing. Display rate is pixel_clock/(Htotal*Vtotal).
namespace native_host_timing {
 inline constexpr uint64_t cpu_hz=30000000,pixel_hz=16666675,h_total=666,v_total=438;
 inline constexpr double engine_hz=double(pixel_hz)/double(h_total*v_total);
 inline uint64_t elapsed_ns(uint64_t cycles){return uint64_t((__uint128_t(cycles)*1000000000u)/cpu_hz);}
 template<class Display> bool frame_due(const Display& display,uint64_t presented_epoch){return display.epoch!=presented_epoch&&!display.vblank();}
}
