#pragma once
#include "gpu_raw_commands.hpp"
#include "vulkan_transfer.hpp"
#include "main_thread_executor.hpp"
#include "internal_resolution.hpp"
#include <filesystem>

// Raw graphics command consumer. No ReferenceRasterizer callbacks or derived
// CPU vertices/materials/spans are used. Device framebuffer reads are explicit.
class RawVulkanRenderer {
public:
 RawVulkanRenderer(PortableZeus&,const std::filesystem::path& shaders,bool allow_software,bool validation,VulkanDeviceContext context={},MainThreadExecutor* owner=nullptr,InternalResolution resolution=InternalResolution::FullHD1080);
 ~RawVulkanRenderer();
 RawVulkanRenderer(const RawVulkanRenderer&)=delete;
 RawVulkanRenderer& operator=(const RawVulkanRenderer&)=delete;
 void begin_startup_cache(const std::filesystem::path&);
 void finish_startup_cache();
 void flush();
 void set_crt(bool enabled);
 void submit_commands();
 void set_internal_resolution(InternalResolution);
 InternalResolution internal_resolution()const;
 void synchronize_diagnostic_mirror();
 uint64_t capture_hd(const std::filesystem::path&);
 std::shared_ptr<VulkanTransferSurface> presentation_surface()const;
 void report(const std::filesystem::path&)const;
 NativeWorkerStats resource_thread_stats()const;
private:
 struct State;
 std::unique_ptr<State> state;
};
