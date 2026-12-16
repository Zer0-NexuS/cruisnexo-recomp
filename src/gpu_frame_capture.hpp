#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>
#include <functional>
#include <span>
class ReferenceRasterizer;
// Ordered draw packets for an independent frame test or a live GPU consumer.
class GpuFrameCapture {
public:
 using Consumer=std::function<std::vector<uint32_t>(std::span<const uint32_t>)>;
 GpuFrameCapture(ReferenceRasterizer&,std::filesystem::path,uint64_t start_cycles,std::vector<uint64_t> additional_starts={});
 GpuFrameCapture(ReferenceRasterizer&,Consumer,bool guest_framebuffer=false);
 ~GpuFrameCapture();
 GpuFrameCapture(const GpuFrameCapture&)=delete;
 GpuFrameCapture& operator=(const GpuFrameCapture&)=delete;
 bool complete()const;
 void flush();
 uint64_t batches()const;
 double processing_seconds()const;
 uint64_t peak_packet_bytes()const;
private:
 struct State;
 std::unique_ptr<State> state;
};
