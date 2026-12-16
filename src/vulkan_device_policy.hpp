#pragma once
#include <cstdint>
// VkPhysicalDeviceType values are fixed by Vulkan. Permit real integrated,
// discrete and virtual hardware adapters; reject CPU and unknown devices.
constexpr bool hardware_vulkan_device(uint32_t type){return type==1u||type==2u||type==3u;}
