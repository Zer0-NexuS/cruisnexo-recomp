#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <functional>
#include <vector>
#ifdef CRUISN_MENU_PERFORMANCE_AUDIT
#include <iosfwd>
#endif
#include "vulkan_transfer.hpp"
#include "main_thread_executor.hpp"
#include "internal_resolution.hpp"
#include "cabinet_link.hpp"
#include "native_race_result.hpp"
class PresentationSurface;
class PortableZeus;
struct HostCabinetInput {
 uint16_t system=0xffff,buttons=0xffff;
 uint8_t wheel=128,gas=0,brake=0;
};
struct HostExecutionStats {
 uint64_t control_snapshots=0,presented_frames=0,cpu_texture_uploads=0,gpu_texture_presents=0;
 uint64_t verified_gpu_capture_pixels=0;
 uint64_t verified_gpu_boundary_ties=0;
};
struct HostLinkExchange {CabinetLinkInfo info;std::vector<CabinetPacket> packets;bool restart=false;std::vector<CabinetPacket> unsent;};
struct HostVideoOptions {bool crt=false,bilinear=false,vsync=true;};
// Owns HostKit's SDL3 window/menu/input layer, never guest RAM or game logic.
class GameHost {
public:
 static std::filesystem::path preferences_path();
 static void report_error(const char*);
 void set_operator_freeplay(bool enabled);
 GameHost(std::filesystem::path preferences,bool diagnostic=false,MainThreadExecutor* owner=nullptr,std::shared_ptr<CabinetLink> link={});
 ~GameHost();
 GameHost(const GameHost&)=delete;
 GameHost& operator=(const GameHost&)=delete;
 void service(const PresentationSurface*,PortableZeus&,uint64_t guest_cycles,std::function<void()> synchronize,bool guest_frame_loop=true);
 // Rendering and window presentation share SDL's Vulkan device/queue. The host
 // retains the surface until its imported texture view has been destroyed.
 VulkanDeviceContext vulkan_context()const;
 void use_gpu_surface(std::shared_ptr<VulkanTransferSurface>);
 using ResolutionHandler=std::function<std::shared_ptr<VulkanTransferSurface>(InternalResolution)>;
 void set_resolution_handler(ResolutionHandler);
 void set_crt_handler(std::function<void(bool)>);
 void mark_link_boot_ready();
 void show_link_failure(std::string status);
 bool submit_race_result(const NativeRaceResult&);
 void report_network(const std::filesystem::path&);
 HostLinkExchange exchange_link(std::vector<CabinetPacket> outgoing={},std::size_t receive_limit=64,bool pump=false);
 HostVideoOptions video_options()const;
 void set_internal_resolution(InternalResolution);
 InternalResolution internal_resolution()const;
 void set_startup_loading(bool,uint64_t guest_cycles);
 HostCabinetInput controls()const;
 // Diagnostic controller replay still passes through SDL and the input mapper.
 void inject_diagnostic_controls(HostCabinetInput);
 void capture_diagnostic_frame(const std::filesystem::path&);
 void capture_diagnostic_ui(const std::filesystem::path&);
 void enable_performance_log(const std::filesystem::path&);
 void audio(int16_t sample,unsigned rate);
 bool running()const;
 HostExecutionStats execution_stats()const;
#ifdef CRUISN_MENU_PERFORMANCE_AUDIT
 void audit_menu(std::ostream&);
#endif
private:
 MainThreadExecutor* owner=nullptr;
 struct AudioSample {int16_t value;unsigned rate;};
 std::vector<AudioSample> queued_audio;
 HostCabinetInput cached_controls;
 bool cached_running=true;
 void flush_audio();
 template<class F> auto on_main(F&& function)const->std::invoke_result_t<std::decay_t<F>>{if(owner)return owner->invoke(std::forward<F>(function));return std::forward<F>(function)();}
 struct State;
 std::unique_ptr<State> state;
};
