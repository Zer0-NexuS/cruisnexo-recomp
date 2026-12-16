#pragma once
#include "native_assets.hpp"
class tms320c3x_device;
// Native host integrity/device setup replaces the arcade POST call. Original
// game asset/audio initialization remains translated game code; no saved
// machine state or altered simulation clock is used.
class NativePcStartup {
 const std::chrono::steady_clock::time_point begin=std::chrono::steady_clock::now();
 NativeAssetPreflight assets;
 bool replaced=false,ready=false;
 uint64_t replaced_at=0,ready_at=0;
 double ready_seconds=0;
public:
 // Audited initialization work for the pinned asset manifest. UI progress is
 // capped below completion until observe_ready confirms the actual boundary.
 static constexpr uint64_t expected_ready_cycles=380760974;
 explicit NativePcStartup(const std::filesystem::path& regions):assets(verify_native_assets(regions)){}
 explicit NativePcStartup(NativeAssetPreflight preflight):assets(preflight){}
 bool replace_post_if_entered(tms320c3x_device&);
 bool observe_ready(const tms320c3x_device&);
 void complete_ready(){if(ready)ready_seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();}
 bool post_replaced()const{return replaced;}
 bool is_ready()const{return ready;}
 uint64_t ready_cycles()const{return ready_at;}
 uint32_t verified_asset_files()const{return assets.verified_files;}
 void report(const std::filesystem::path&)const;
};
