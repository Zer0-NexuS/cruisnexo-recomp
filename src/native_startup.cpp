#include "native_startup.hpp"
#include "c32.hpp"
#include <fstream>
bool NativePcStartup::replace_post_if_entered(tms320c3x_device& cpu){
 if(replaced||cpu.m_pc!=0x72ce)return false;
 if(assets.verified_files!=native_asset_manifest.size())throw std::runtime_error("Native PC startup asset preflight incomplete");
 if(cpu.bus.ram.at(0x822e)!=0x620072ceu||cpu.bus.ram.at(0x72ce)!=0x082111c6u||cpu.bus.read(cpu.m_r[TMR_SP].integer())!=0x822f)throw std::runtime_error("Native PC startup requires the audited Exotica 2.4 POST call boundary");
 // Return successful native preflight through the original call contract.
 // No game RAM, credits, NVRAM, saved CPU state or simulation clock is patched.
 cpu.ldi_imm(0x08600000u);cpu.retsc_reg(0x78800000u);
 replaced=true;replaced_at=cpu.cycles;return true;
}
bool NativePcStartup::observe_ready(const tms320c3x_device& cpu){
 if(ready||!replaced||cpu.m_pc!=0x82a2)return false;
 ready=true;ready_at=cpu.cycles;ready_seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();return true;
}
void NativePcStartup::report(const std::filesystem::path& path)const{
 std::ofstream f(path);
 f<<"{\"strategy\":\"native_asset_device_preflight_and_guarded_POST_replacement\",\"assets_verified\":"<<assets.verified_files<<",\"asset_bytes_verified\":"<<assets.verified_bytes<<",\"asset_verification_seconds\":"<<assets.wall_seconds
  <<",\"arcade_post_replaced\":"<<(replaced?"true":"false")<<",\"post_return_cycles\":"<<replaced_at<<",\"game_initialization_ready\":"<<(ready?"true":"false")<<",\"ready_guest_cycles\":"<<ready_at<<",\"initialization_wall_seconds\":"<<ready_seconds
  <<",\"original_asset_audio_initialization_retained\":true,\"saved_machine_state_loaded\":false,\"simulation_clock_rate_modified\":false,\"hardware_fps_qualified\":false}\n";
 if(!f)throw std::runtime_error("Native startup report write failed");
}
