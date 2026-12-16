#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// Each meter has one owner thread. Read the combined snapshot only after the
// DSP worker has joined. No locks, TLS lookups or clocks on the normal notify
// path; optional timing is explicitly enabled by CRUISN_DCS_WAKE_TIMING=1.
struct DcsAddressWaitMeter {
 uint64_t wait_calls=0,os_wait_calls=0,notify_calls=0,wait_nanoseconds=0,notify_nanoseconds=0;
};
struct DcsAddressWaitSnapshot {DcsAddressWaitMeter client,worker;bool timing_enabled=false;};
const char* dcs_address_wait_backend();
DcsAddressWaitSnapshot dcs_address_wait_snapshot();

class DcsAddressSignal {
 bool timing;
#ifdef _WIN32
 struct Api {
  using Wait=BOOL(WINAPI*)(volatile VOID*,PVOID,SIZE_T,DWORD);
  using Wake=VOID(WINAPI*)(PVOID);
  Wait wait=nullptr;Wake one=nullptr,all=nullptr;
  Api(){
   // These are OS API-set exports, with KernelBase as the documented API's
   // implementation host. Resolve once; do not silently fall back to MinGW's
   // hashed mutex/condition-variable waiter pool on supported Windows.
   HMODULE module=LoadLibraryW(L"api-ms-win-core-synch-l1-2-0.dll");
   if(!module)module=GetModuleHandleW(L"kernelbase.dll");
   if(module){wait=reinterpret_cast<Wait>(GetProcAddress(module,"WaitOnAddress"));one=reinterpret_cast<Wake>(GetProcAddress(module,"WakeByAddressSingle"));all=reinterpret_cast<Wake>(GetProcAddress(module,"WakeByAddressAll"));}
   if(!wait||!one||!all)throw std::runtime_error("Windows address-wait API unavailable; Windows 10/11 required");
  }
 };
 const Api& api;
 static const Api& get_api(){static const Api value;return value;}
#endif
 using Clock=std::chrono::steady_clock;
 static uint64_t elapsed(Clock::time_point start){return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count());}
public:
 DcsAddressWaitMeter meter;
 explicit DcsAddressSignal(bool measure):timing(measure)
#ifdef _WIN32
 ,api(get_api())
#endif
 {static_assert(std::atomic<uint64_t>::is_always_lock_free);static_assert(sizeof(std::atomic<uint64_t>)==sizeof(uint64_t));}
 void wait(std::atomic<uint64_t>& address,uint64_t previous){
  ++meter.wait_calls;Clock::time_point begin{};if(timing)begin=Clock::now();
  // Recheck after spurious OS wakes and perform all C++ observations through
  // the atomic. Existing sequentially consistent publication handshakes stay.
  while(address.load()==previous){
   ++meter.os_wait_calls;
#ifdef _WIN32
   if(!api.wait(static_cast<volatile void*>(&address),&previous,sizeof(previous),INFINITE))throw std::system_error(int(GetLastError()),std::system_category(),"DSP WaitOnAddress");
#else
   address.wait(previous);
#endif
  }
  if(timing)meter.wait_nanoseconds+=elapsed(begin);
 }
 void notify(std::atomic<uint64_t>& address,bool all=false)noexcept{
  ++meter.notify_calls;Clock::time_point begin{};if(timing)begin=Clock::now();
#ifdef _WIN32
  (all?api.all:api.one)(static_cast<void*>(&address));
#else
  if(all)address.notify_all();else address.notify_one();
#endif
  if(timing)meter.notify_nanoseconds+=elapsed(begin);
 }
};
