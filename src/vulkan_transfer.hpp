#pragma once
#include <cstdint>
#include <atomic>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include <mutex>
#include <filesystem>

struct VulkanTransferInfo {
 std::string device_name,device_cache_key;
 uint64_t pipeline_cache_loaded_bytes=0,pipeline_cache_saved_bytes=0,pipeline_creation_nanoseconds=0;
 uint32_t api_version=0,queue_family=0,device_type=0,vendor_id=0,device_id=0,driver_version=0;
 bool software_device=false,validation_layer=false,synchronization_validation=false;
 bool staging_coherent=false,readback_coherent=false;
 bool compute_input_device_local=false,compute_output_device_local=false;
 uint32_t validation_errors=0;
 uint64_t completed_submissions=0;
 uint64_t diagnostic_readbacks=0,gpu_image_finishes=0;
 uint64_t device_readbacks=0;
 uint64_t queue_submit_nanoseconds=0,fence_wait_nanoseconds=0,gpu_execution_nanoseconds=0,timestamped_submissions=0;
 uint64_t recorded_compute_batches=0,arena_capacity_flushes=0,maximum_staging_arena_bytes=0;
 uint64_t batch_limit_flushes=0;
 uint64_t queue_lock_wait_nanoseconds=0,operation_wall_nanoseconds=0,operation_calls=0;
};
// Opaque Vulkan handles keep SDL and game-facing headers independent of the SDK.
// The external owner must outlive surfaces created with a borrowed context.
struct VulkanContextDiagnostics {
 bool validation_layer=false,synchronization_validation=false;
 std::atomic<uint32_t> errors{0};
};
struct VulkanPipelineCacheState;
struct VulkanDeviceContext {
 void* instance=nullptr;
 void* physical_device=nullptr;
 void* device=nullptr;
 uint32_t queue_family=0;
 std::shared_ptr<VulkanContextDiagnostics> diagnostics;
 // Externally synchronize SDL presentation and game-thread Vulkan recording.
 std::shared_ptr<std::recursive_mutex> queue_mutex;
 std::filesystem::path cache_directory;
 std::shared_ptr<VulkanPipelineCacheState> pipeline_cache;
};
struct VulkanImageInfo {
 void* device=nullptr;
 uint64_t image=0;
 uint32_t layout=0,width=0,height=0;
 bool ready=false;
};
struct VulkanInputPatch {
 uint32_t offset_words=0;
 std::span<const uint32_t> words;
};
struct VulkanDispatchSetup {
 std::span<const uint32_t> spirv;
 uint32_t offset_words=0;
 uint32_t zero_offset_words=0,zero_word_count=0;
};

class VulkanTransferSurface;
struct VulkanResidentInput {
 VulkanTransferSurface* source=nullptr;
 uint32_t destination_word=0,words=0;
};

// Offscreen Vulkan resources, serialized by the shared context lock. Paired
// kernels can transform raw
// commands and rasterize into persistent device-local state and an image.
// This does not own a window or swapchain or imply game integration.
class VulkanTransferSurface {
public:
 VulkanTransferSurface(uint32_t width,uint32_t height,bool allow_software=false,uint64_t buffer_capacity=0,bool enable_validation=true);
 VulkanTransferSurface(uint32_t width,uint32_t height,VulkanDeviceContext,uint64_t buffer_capacity=0);
 ~VulkanTransferSurface();
 VulkanTransferSurface(const VulkanTransferSurface&)=delete;
 VulkanTransferSurface& operator=(const VulkanTransferSurface&)=delete;
 std::vector<uint32_t> roundtrip(std::span<const uint32_t> bgra);
 std::vector<uint32_t> clear(uint32_t bgra);
 std::vector<uint32_t> compute(std::span<const uint32_t> spirv,std::span<const uint32_t> input,uint32_t output_words,uint32_t work_items=0);
 // Offscreen two-stage execution. The intermediate remains device-local;
 // only the final result is read back for diagnostic verification.
 std::vector<uint32_t> compute_pair(std::span<const uint32_t> first,std::span<const uint32_t> second,std::span<const uint32_t> input,uint32_t intermediate_words,uint32_t final_words,uint32_t first_items,uint32_t final_items,bool preserve_final=false);
 // Render into the owned sampled image. No intermediate or final CPU download.
 // Resident-only work is recorded until a consumer or submit_pending boundary.
 // Device feedback and diagnostic downloads still wait for their GPU fence.
 void execute_pair_to_image(std::span<const uint32_t> first,std::span<const uint32_t> second,std::span<const uint32_t> input,uint32_t intermediate_words,uint32_t final_words,uint32_t first_items,uint32_t final_items,bool preserve_final=false,std::span<const VulkanInputPatch> resources={});
 void execute_pair_to_resident(std::span<const uint32_t> first,std::span<const uint32_t> second,std::span<const uint32_t> input,uint32_t intermediate_words,uint32_t final_words,uint32_t first_items,uint32_t final_items,bool preserve_final=false,std::span<const VulkanInputPatch> resources={},VulkanDispatchSetup dispatch={},VulkanResidentInput resident_input={});
 // Hardware feedback copied after rasterization in the same submission/fence.
 // Downloads only requested words; the displayed framebuffer stays on the GPU.
 std::vector<uint32_t> execute_pair_to_resident_and_read(std::span<const uint32_t> first,std::span<const uint32_t> second,std::span<const uint32_t> input,uint32_t intermediate_words,uint32_t final_words,uint32_t first_items,uint32_t final_items,std::span<const uint32_t> indices,bool preserve_final=false,std::span<const VulkanInputPatch> resources={},VulkanDispatchSetup dispatch={});
 // Finish the current resident color plane for display, without CPU readback.
 void finish_resident_image();
 // Submit recorded resident work without waiting; staging is fenced on reuse.
 void submit_pending();
 // Copy/filter only the visible scanout, retaining all offscreen pages in source.
 void render_view_from(VulkanTransferSurface& source,uint32_t source_y,bool crt,std::span<const uint32_t> view_shader);
 // Preserve retained color/depth/page state during an internal-mode change.
 // Both grids remain device-local; no framebuffer passes through the CPU.
 void resample_resident_from(VulkanTransferSurface& source,uint32_t source_frame_height,uint32_t destination_frame_height,std::span<const uint32_t> resample_shader,std::span<const uint32_t> copy_shader);
 // Explicit diagnostic operations, never required by execute_pair_to_image.
 std::vector<uint32_t> read_resident_for_verification();
 std::vector<uint32_t> read_image_for_verification();
 // Original hardware-visible framebuffer reads, independent of presentation.
 std::vector<uint32_t> read_resident_words_for_device(std::span<const uint32_t> indices);
 VulkanDeviceContext device_context()const;
 void save_pipeline_cache();
 void seed_startup_from(VulkanTransferSurface&,uint32_t height,std::span<const uint32_t> resample,std::span<const uint32_t> copy);
 VulkanImageInfo image_info()const;
 VulkanTransferInfo info()const;
private:
 struct State;
 std::unique_ptr<State> state;
};
