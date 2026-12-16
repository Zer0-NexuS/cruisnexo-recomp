#pragma once
#include "vulkan_transfer.hpp"
// Own the Vulkan 1.1 instance supplied to SDL, which creates the compatible
// presentation surface/device. This keeps the compute and window API versions
// identical without modifying the pinned SDL distribution.
class WindowVulkanInstance {
public:
 explicit WindowVulkanInstance(bool validation);
 ~WindowVulkanInstance();
 WindowVulkanInstance(const WindowVulkanInstance&)=delete;
 WindowVulkanInstance& operator=(const WindowVulkanInstance&)=delete;
 void* instance()const;
 void* hardware_physical_device()const;
 std::shared_ptr<VulkanContextDiagnostics> diagnostics()const;
private:
 struct State;std::unique_ptr<State> state;
};
