#include "vulkan_transfer.hpp"
#include "host_cache_file.hpp"
#include "vulkan_device_policy.hpp"
#include <vulkan/vulkan.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>
#include <chrono>
#include <cstdlib>

namespace {
void checked(VkResult result,const char* operation){
 if(result!=VK_SUCCESS)throw std::runtime_error(std::string(operation)+": VkResult "+std::to_string(result));
}
}

// Shared only by surfaces using the same VkDevice and queue mutex. Device and
// driver compatibility uses Vulkan's standard pipeline-cache identity.
struct VulkanPipelineCacheState {
 VkDevice device;VkPipelineCache cache=VK_NULL_HANDLE;std::filesystem::path path;std::string key;
 uint64_t loaded_bytes=0,saved_bytes=0;bool dirty=false;
 VulkanPipelineCacheState(VkDevice d,const std::filesystem::path& directory,const VkPhysicalDeviceProperties& p):device(d){
  std::vector<uint8_t> identity;for(uint32_t v:{p.vendorID,p.deviceID,p.driverVersion,p.apiVersion})host_cache::append32(identity,v);identity.insert(identity.end(),p.pipelineCacheUUID,p.pipelineCacheUUID+VK_UUID_SIZE);key=host_cache::digest(identity);
  std::vector<uint8_t> payload;
  if(!directory.empty()){
   path=directory/("vulkan_pipeline_"+key+".bin");auto bytes=host_cache::read(path,64*1024*1024+256);
   if(bytes.size()>=140){const size_t end=bytes.size()-64;
    if(std::string(reinterpret_cast<const char*>(bytes.data()),4)=="CEVK"&&host_cache::read32(bytes,4)==1&&std::string(reinterpret_cast<const char*>(bytes.data()+8),64)==key&&host_cache::digest(std::span<const uint8_t>(bytes).first(end))==std::string(reinterpret_cast<const char*>(bytes.data()+end),64)){
     const auto n=host_cache::read32(bytes,72);if(end==76+size_t(n)&&n>=32&&host_cache::read32(bytes,76)>=32&&host_cache::read32(bytes,80)==VK_PIPELINE_CACHE_HEADER_VERSION_ONE&&host_cache::read32(bytes,84)==p.vendorID&&host_cache::read32(bytes,88)==p.deviceID&&std::equal(p.pipelineCacheUUID,p.pipelineCacheUUID+VK_UUID_SIZE,bytes.begin()+92))payload.assign(bytes.begin()+76,bytes.begin()+end);
    }
   }
  }
  VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};ci.initialDataSize=payload.size();ci.pInitialData=payload.data();
  auto result=vkCreatePipelineCache(device,&ci,nullptr,&cache);
  if(result!=VK_SUCCESS&&!payload.empty()){ci.initialDataSize=0;ci.pInitialData=nullptr;result=vkCreatePipelineCache(device,&ci,nullptr,&cache);payload.clear();}
  checked(result,"vkCreatePipelineCache");loaded_bytes=payload.size();
 }
 void save()noexcept{
  if(path.empty()||!dirty)return;
  try{
   size_t count=0;if(vkGetPipelineCacheData(device,cache,&count,nullptr)!=VK_SUCCESS||count>64*1024*1024)return;
   std::vector<uint8_t> payload(count);if(vkGetPipelineCacheData(device,cache,&count,payload.data())!=VK_SUCCESS)return;payload.resize(count);
   std::vector<uint8_t> bytes{'C','E','V','K'};host_cache::append32(bytes,1);bytes.insert(bytes.end(),key.begin(),key.end());host_cache::append32(bytes,uint32_t(count));bytes.insert(bytes.end(),payload.begin(),payload.end());auto checksum=host_cache::digest(bytes);bytes.insert(bytes.end(),checksum.begin(),checksum.end());if(host_cache::write(path,bytes)){saved_bytes=count;dirty=false;}
  }catch(...){}
 }
 ~VulkanPipelineCacheState(){save();if(cache)vkDestroyPipelineCache(device,cache,nullptr);}
};

struct VulkanTransferSurface::State {
 struct Buffer {
  VkBuffer handle=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;
  void* mapped=nullptr;bool coherent=false;
 };
 struct Submission {Buffer staging;VkCommandBuffer command=VK_NULL_HANDLE;VkFence fence=VK_NULL_HANDLE;VkQueryPool timestamps=VK_NULL_HANDLE;bool pending=false;};
 std::array<Submission,3> submissions;
 size_t next_submission=0,active_submission=0;
 bool recording=false;uint64_t staging_offset=0;
 uint32_t recording_batches=0;
 bool force_synchronous=std::getenv("CRUISN_GPU_SYNCHRONOUS")!=nullptr;
 // Current-slot aliases; slots own these resources and protect staging reuse.
 Buffer staging,readback,gpu_input,gpu_output,gpu_final;
 VkInstance instance=VK_NULL_HANDLE;
 VkDebugUtilsMessengerEXT messenger=VK_NULL_HANDLE;
 VkPhysicalDevice physical=VK_NULL_HANDLE;
 VkDevice device=VK_NULL_HANDLE;VkQueue queue=VK_NULL_HANDLE;
 VkCommandPool pool=VK_NULL_HANDLE;VkCommandBuffer command=VK_NULL_HANDLE;
 VkFence fence=VK_NULL_HANDLE;
 VkQueryPool timestamps=VK_NULL_HANDLE;uint32_t timestamp_bits=0;double timestamp_period=0;
 VkImage image=VK_NULL_HANDLE;VkDeviceMemory image_memory=VK_NULL_HANDLE;
 VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
 VkShaderModule shader=VK_NULL_HANDLE;VkDescriptorSetLayout descriptors_layout=VK_NULL_HANDLE;
 VkPipelineLayout pipeline_layout=VK_NULL_HANDLE;VkPipeline pipeline=VK_NULL_HANDLE;
 VkDescriptorPool descriptors_pool=VK_NULL_HANDLE;VkDescriptorSet descriptors=VK_NULL_HANDLE;
 std::vector<uint32_t> shader_words;
 VkBuffer previous_descriptor=VK_NULL_HANDLE;
 VkShaderModule second_shader=VK_NULL_HANDLE;VkPipeline second_pipeline=VK_NULL_HANDLE;
 VkDescriptorPool second_pool=VK_NULL_HANDLE;VkDescriptorSet second_descriptors=VK_NULL_HANDLE;
 std::vector<uint32_t> second_words;
 VkShaderModule dispatch_shader=VK_NULL_HANDLE;VkPipeline dispatch_pipeline=VK_NULL_HANDLE;
 std::vector<uint32_t> dispatch_words;
 VkPhysicalDeviceMemoryProperties memory_properties{};
 VulkanTransferInfo description;
 std::filesystem::path cache_directory;std::shared_ptr<VulkanPipelineCacheState> pipeline_cache;
 std::shared_ptr<VulkanContextDiagnostics> context_diagnostics;
 std::atomic<uint32_t> validation_errors{0};
 std::thread::id owner=std::this_thread::get_id();
 std::shared_ptr<std::recursive_mutex> queue_mutex=std::make_shared<std::recursive_mutex>();
 struct TimedLock {
  State& state;using Clock=std::chrono::steady_clock;
  Clock::time_point begin=Clock::now();std::unique_lock<std::recursive_mutex> lock;Clock::time_point acquired;
  explicit TimedLock(State& s):state(s),lock(*s.queue_mutex),acquired(Clock::now()){
   state.description.queue_lock_wait_nanoseconds+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(acquired-begin).count());++state.description.operation_calls;
  }
  ~TimedLock(){state.description.operation_wall_nanoseconds+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-acquired).count());}
 };
 bool serialized_access=false;
 bool valid_thread()const{return serialized_access||std::this_thread::get_id()==owner;}
 uint32_t width,height;VkDeviceSize bytes,buffer_bytes;
 bool poisoned=false;
 uint32_t resident_final_words=0;
 bool owns_context=true;

 static VKAPI_ATTR VkBool32 VKAPI_CALL diagnostic(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,const VkDebugUtilsMessengerCallbackDataEXT* data,void* context){
  if(severity&VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT){
   static_cast<State*>(context)->validation_errors.fetch_add(1);
   std::cerr<<"Vulkan validation error: "<<data->pMessage<<'\n';
  }
  return VK_FALSE;
 }
 State(uint32_t w,uint32_t h,bool allow_software,uint64_t capacity,bool enable_validation,VulkanDeviceContext borrowed={}):width(w),height(h),bytes(VkDeviceSize(w)*h*4),buffer_bytes(capacity?capacity:bytes){
  cache_directory=borrowed.cache_directory;pipeline_cache=borrowed.pipeline_cache;
  if(borrowed.queue_mutex){queue_mutex=borrowed.queue_mutex;serialized_access=true;}
  std::lock_guard lock(*queue_mutex);
  if(!w||!h||bytes>std::numeric_limits<size_t>::max()||buffer_bytes<bytes||buffer_bytes%4||buffer_bytes>std::numeric_limits<size_t>::max())throw std::invalid_argument("Invalid Vulkan image/buffer size");
  try{initialize(allow_software,enable_validation,borrowed);}catch(...){destroy();throw;}
 }
 ~State(){destroy();}
 void destroy()noexcept{
  std::lock_guard lock(*queue_mutex);
  if(device){
   vkDeviceWaitIdle(device);
   destroy_compute();
   for(auto& slot:submissions){
    if(slot.fence)vkDestroyFence(device,slot.fence,nullptr);
    if(slot.timestamps)vkDestroyQueryPool(device,slot.timestamps,nullptr);
    if(slot.staging.mapped)vkUnmapMemory(device,slot.staging.memory);
    if(slot.staging.handle)vkDestroyBuffer(device,slot.staging.handle,nullptr);
    if(slot.staging.memory)vkFreeMemory(device,slot.staging.memory,nullptr);
   }
   if(pool)vkDestroyCommandPool(device,pool,nullptr);
   if(image)vkDestroyImage(device,image,nullptr);
   if(image_memory)vkFreeMemory(device,image_memory,nullptr);
   for(auto* b:{&readback,&gpu_input,&gpu_output,&gpu_final}){
    if(b->mapped)vkUnmapMemory(device,b->memory);
    if(b->handle)vkDestroyBuffer(device,b->handle,nullptr);
    if(b->memory)vkFreeMemory(device,b->memory,nullptr);
   }
   pipeline_cache.reset();
   if(owns_context)vkDestroyDevice(device,nullptr);
  }
  if(messenger){
   auto destroy_messenger=reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance,"vkDestroyDebugUtilsMessengerEXT"));
   if(destroy_messenger)destroy_messenger(instance,messenger,nullptr);
  }
  if(instance&&owns_context)vkDestroyInstance(instance,nullptr);
 }
 void destroy_compute()noexcept{
  if(dispatch_pipeline)vkDestroyPipeline(device,dispatch_pipeline,nullptr);
  if(dispatch_shader)vkDestroyShaderModule(device,dispatch_shader,nullptr);
  dispatch_pipeline=VK_NULL_HANDLE;dispatch_shader=VK_NULL_HANDLE;dispatch_words.clear();
  if(second_pipeline)vkDestroyPipeline(device,second_pipeline,nullptr);
  if(second_pool)vkDestroyDescriptorPool(device,second_pool,nullptr);
  if(second_shader)vkDestroyShaderModule(device,second_shader,nullptr);
  second_pipeline=VK_NULL_HANDLE;second_pool=VK_NULL_HANDLE;second_shader=VK_NULL_HANDLE;second_descriptors=VK_NULL_HANDLE;second_words.clear();
  if(pipeline)vkDestroyPipeline(device,pipeline,nullptr);
  if(pipeline_layout)vkDestroyPipelineLayout(device,pipeline_layout,nullptr);
  if(descriptors_pool)vkDestroyDescriptorPool(device,descriptors_pool,nullptr);
  if(descriptors_layout)vkDestroyDescriptorSetLayout(device,descriptors_layout,nullptr);
  if(shader)vkDestroyShaderModule(device,shader,nullptr);
  pipeline=VK_NULL_HANDLE;pipeline_layout=VK_NULL_HANDLE;descriptors_pool=VK_NULL_HANDLE;
  descriptors_layout=VK_NULL_HANDLE;shader=VK_NULL_HANDLE;descriptors=VK_NULL_HANDLE;
  shader_words.clear();previous_descriptor=VK_NULL_HANDLE;
 }
 uint32_t memory_type(uint32_t bits,VkMemoryPropertyFlags required,VkMemoryPropertyFlags preferred=0){
  uint32_t fallback=UINT32_MAX;
  for(uint32_t i=0;i<memory_properties.memoryTypeCount;++i){
   const auto flags=memory_properties.memoryTypes[i].propertyFlags;
   if((bits&(1u<<i))&&(flags&required)==required){
    if((flags&preferred)==preferred)return i;
    if(fallback==UINT32_MAX)fallback=i;
   }
  }
  if(fallback==UINT32_MAX)throw std::runtime_error("No compatible Vulkan memory type");
  return fallback;
 }
 void make_buffer(Buffer& buffer,VkBufferUsageFlags usage,bool local=false){
  VkBufferCreateInfo create{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  create.size=buffer_bytes;create.usage=usage;create.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
  checked(vkCreateBuffer(device,&create,nullptr,&buffer.handle),"vkCreateBuffer");
  VkMemoryRequirements requirements{};vkGetBufferMemoryRequirements(device,buffer.handle,&requirements);
  const auto type=memory_type(requirements.memoryTypeBits,local?VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT:VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                             local?0:VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
  buffer.coherent=(memory_properties.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)!=0;
  VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocate.allocationSize=requirements.size;allocate.memoryTypeIndex=type;
  checked(vkAllocateMemory(device,&allocate,nullptr,&buffer.memory),"vkAllocateMemory(buffer)");
  checked(vkBindBufferMemory(device,buffer.handle,buffer.memory,0),"vkBindBufferMemory");
  if(!local)checked(vkMapMemory(device,buffer.memory,0,VK_WHOLE_SIZE,0,&buffer.mapped),"vkMapMemory");
 }
 void initialize(bool allow_software,bool enable_validation,VulkanDeviceContext borrowed){
#ifdef _WIN32
  allow_software=false;
#endif
  if(borrowed.device){
   context_diagnostics=borrowed.diagnostics;
   owns_context=false;
   if(!borrowed.instance||!borrowed.physical_device)throw std::invalid_argument("Incomplete borrowed Vulkan context");
   instance=static_cast<VkInstance>(borrowed.instance);physical=static_cast<VkPhysicalDevice>(borrowed.physical_device);device=static_cast<VkDevice>(borrowed.device);description.queue_family=borrowed.queue_family;
   VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(physical,&properties);
#ifdef _WIN32
   if(!hardware_vulkan_device(uint32_t(properties.deviceType))){device=VK_NULL_HANDLE;throw std::runtime_error("Windows requires hardware Vulkan; software devices are rejected.");}
#endif
   description.device_name=properties.deviceName;description.api_version=properties.apiVersion;description.software_device=properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU;
   uint32_t count=0;vkGetPhysicalDeviceQueueFamilyProperties(physical,&count,nullptr);std::vector<VkQueueFamilyProperties> families(count);vkGetPhysicalDeviceQueueFamilyProperties(physical,&count,families.data());
   constexpr auto required=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
   if(borrowed.queue_family>=count||(families[borrowed.queue_family].queueFlags&required)!=required)throw std::invalid_argument("Borrowed Vulkan queue must support graphics and compute");
   if(properties.apiVersion<VK_API_VERSION_1_1||width>properties.limits.maxImageDimension2D||height>properties.limits.maxImageDimension2D||buffer_bytes>properties.limits.maxStorageBufferRange)throw std::invalid_argument("Borrowed Vulkan device cannot support the render targets");
   VkFormatProperties format{};vkGetPhysicalDeviceFormatProperties(physical,VK_FORMAT_B8G8R8A8_UNORM,&format);
   constexpr auto format_required=VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
   if((format.optimalTilingFeatures&format_required)!=format_required)throw std::invalid_argument("Borrowed Vulkan device lacks required image features");
   vkGetPhysicalDeviceMemoryProperties(physical,&memory_properties);make_resources();return;
  }
  uint32_t count=0;checked(vkEnumerateInstanceLayerProperties(&count,nullptr),"vkEnumerateInstanceLayerProperties");
  std::vector<VkLayerProperties> layers(count);
  checked(vkEnumerateInstanceLayerProperties(&count,layers.data()),"vkEnumerateInstanceLayerProperties");
  description.validation_layer=enable_validation&&std::any_of(layers.begin(),layers.end(),[](const auto& x){return std::strcmp(x.layerName,"VK_LAYER_KHRONOS_validation")==0;});
  checked(vkEnumerateInstanceExtensionProperties(nullptr,&count,nullptr),"vkEnumerateInstanceExtensionProperties");
  std::vector<VkExtensionProperties> extensions(count);
  checked(vkEnumerateInstanceExtensionProperties(nullptr,&count,extensions.data()),"vkEnumerateInstanceExtensionProperties");
  const char* layer="VK_LAYER_KHRONOS_validation";
  if(description.validation_layer){
   checked(vkEnumerateInstanceExtensionProperties(layer,&count,nullptr),"vkEnumerateInstanceExtensionProperties(layer)");
   std::vector<VkExtensionProperties> extra(count);
   checked(vkEnumerateInstanceExtensionProperties(layer,&count,extra.data()),"vkEnumerateInstanceExtensionProperties(layer)");
   extensions.insert(extensions.end(),extra.begin(),extra.end());
  }
  const bool debug=description.validation_layer&&std::any_of(extensions.begin(),extensions.end(),[](const auto& x){return std::strcmp(x.extensionName,VK_EXT_DEBUG_UTILS_EXTENSION_NAME)==0;});
  description.synchronization_validation=description.validation_layer&&std::any_of(extensions.begin(),extensions.end(),[](const auto& x){return std::strcmp(x.extensionName,VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME)==0;});
  std::vector<const char*> enabled_extensions;
  if(debug)enabled_extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  if(description.synchronization_validation)enabled_extensions.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
  VkDebugUtilsMessengerCreateInfoEXT callback{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
  callback.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
  callback.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
  callback.pfnUserCallback=diagnostic;callback.pUserData=this;
  VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  application.pApplicationName="Cruisn Exotica Recomp";application.apiVersion=VK_API_VERSION_1_1;
  VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};create.pApplicationInfo=&application;
  if(description.validation_layer){create.enabledLayerCount=1;create.ppEnabledLayerNames=&layer;}
  create.enabledExtensionCount=uint32_t(enabled_extensions.size());create.ppEnabledExtensionNames=enabled_extensions.data();
  if(debug)create.pNext=&callback;
  const VkValidationFeatureEnableEXT synchronization=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
  VkValidationFeaturesEXT validation{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
  if(description.synchronization_validation){
   validation.enabledValidationFeatureCount=1;validation.pEnabledValidationFeatures=&synchronization;
   validation.pNext=create.pNext;create.pNext=&validation;
  }
  checked(vkCreateInstance(&create,nullptr,&instance),"vkCreateInstance");
  if(debug){
   auto make_messenger=reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance,"vkCreateDebugUtilsMessengerEXT"));
   if(!make_messenger)throw std::runtime_error("Vulkan debug-utils entry point missing");
   checked(make_messenger(instance,&callback,nullptr,&messenger),"vkCreateDebugUtilsMessengerEXT");
  }
  checked(vkEnumeratePhysicalDevices(instance,&count,nullptr),"vkEnumeratePhysicalDevices");
  std::vector<VkPhysicalDevice> devices(count);
  checked(vkEnumeratePhysicalDevices(instance,&count,devices.data()),"vkEnumeratePhysicalDevices");
  int best=-1;
  for(auto candidate:devices){
   VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(candidate,&properties);
#ifdef _WIN32
   if(!hardware_vulkan_device(uint32_t(properties.deviceType)))continue;
#else
   if(!allow_software&&properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU)continue;
#endif
   if(properties.apiVersion<VK_API_VERSION_1_1||width>properties.limits.maxImageDimension2D||height>properties.limits.maxImageDimension2D||buffer_bytes>properties.limits.maxStorageBufferRange)continue;
   VkFormatProperties format{};vkGetPhysicalDeviceFormatProperties(candidate,VK_FORMAT_B8G8R8A8_UNORM,&format);
   constexpr VkFormatFeatureFlags required=VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
   if((format.optimalTilingFeatures&required)!=required)continue;
   uint32_t families=0;vkGetPhysicalDeviceQueueFamilyProperties(candidate,&families,nullptr);
   std::vector<VkQueueFamilyProperties> queues(families);vkGetPhysicalDeviceQueueFamilyProperties(candidate,&families,queues.data());
   constexpr VkQueueFlags required_queue=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
   for(uint32_t family=0;family<families;++family)if(queues[family].queueCount&&(queues[family].queueFlags&required_queue)==required_queue){
    int score=properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU?4:properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU?3:properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU?1:2;
    if(score>best){best=score;physical=candidate;description.device_name=properties.deviceName;description.api_version=properties.apiVersion;
     description.software_device=properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU;description.queue_family=family;}
    break;
   }
  }
  if(!physical)throw std::runtime_error("No compatible Vulkan graphics device; CPU devices require explicit diagnostic opt-in");
  vkGetPhysicalDeviceMemoryProperties(physical,&memory_properties);
  const float priority=1;
  VkDeviceQueueCreateInfo queue_create{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  queue_create.queueFamilyIndex=description.queue_family;queue_create.queueCount=1;queue_create.pQueuePriorities=&priority;
  VkDeviceCreateInfo device_create{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};device_create.queueCreateInfoCount=1;device_create.pQueueCreateInfos=&queue_create;
  checked(vkCreateDevice(physical,&device_create,nullptr,&device),"vkCreateDevice");
  make_resources();
 }
 void make_resources(){
  VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(physical,&properties);
  if(!pipeline_cache)pipeline_cache=std::make_shared<VulkanPipelineCacheState>(device,cache_directory,properties);
  description.device_cache_key=pipeline_cache->key;description.device_type=uint32_t(properties.deviceType);description.vendor_id=properties.vendorID;description.device_id=properties.deviceID;description.driver_version=properties.driverVersion;
  uint32_t family_count=0;vkGetPhysicalDeviceQueueFamilyProperties(physical,&family_count,nullptr);
  std::vector<VkQueueFamilyProperties> families(family_count);vkGetPhysicalDeviceQueueFamilyProperties(physical,&family_count,families.data());
  timestamp_bits=families.at(description.queue_family).timestampValidBits;timestamp_period=properties.limits.timestampPeriod;
  vkGetDeviceQueue(device,description.queue_family,0,&queue);
  VkCommandPoolCreateInfo pool_create{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_create.queueFamilyIndex=description.queue_family;pool_create.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  checked(vkCreateCommandPool(device,&pool_create,nullptr,&pool),"vkCreateCommandPool");
  std::array<VkCommandBuffer,3> handles{};
  VkCommandBufferAllocateInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  commands.commandPool=pool;commands.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;commands.commandBufferCount=uint32_t(handles.size());
  checked(vkAllocateCommandBuffers(device,&commands,handles.data()),"vkAllocateCommandBuffers");
  for(size_t i=0;i<submissions.size();++i){auto& slot=submissions[i];slot.command=handles[i];
   VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};checked(vkCreateFence(device,&fc,nullptr,&slot.fence),"vkCreateFence");
   if(timestamp_bits){VkQueryPoolCreateInfo qc{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qc.queryType=VK_QUERY_TYPE_TIMESTAMP;qc.queryCount=2;checked(vkCreateQueryPool(device,&qc,nullptr,&slot.timestamps),"vkCreateQueryPool");}
   make_buffer(slot.staging,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
  }
  staging=submissions[0].staging;
  make_buffer(readback,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  make_buffer(gpu_input,VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,true);
  make_buffer(gpu_output,VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,true);
  description.compute_input_device_local=description.compute_output_device_local=true;
  description.staging_coherent=staging.coherent;description.readback_coherent=readback.coherent;
  VkImageCreateInfo image_create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image_create.imageType=VK_IMAGE_TYPE_2D;image_create.format=VK_FORMAT_B8G8R8A8_UNORM;image_create.extent={width,height,1};
  image_create.mipLevels=1;image_create.arrayLayers=1;image_create.samples=VK_SAMPLE_COUNT_1_BIT;image_create.tiling=VK_IMAGE_TILING_OPTIMAL;
  image_create.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
  image_create.sharingMode=VK_SHARING_MODE_EXCLUSIVE;image_create.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
  checked(vkCreateImage(device,&image_create,nullptr,&image),"vkCreateImage");
  VkMemoryRequirements requirements{};vkGetImageMemoryRequirements(device,image,&requirements);
  VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};allocate.allocationSize=requirements.size;
  allocate.memoryTypeIndex=memory_type(requirements.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  checked(vkAllocateMemory(device,&allocate,nullptr,&image_memory),"vkAllocateMemory(image)");
  checked(vkBindImageMemory(device,image,image_memory,0),"vkBindImageMemory");
 }
 VkResult create_pipeline(const VkComputePipelineCreateInfo& info,VkPipeline* output){
  const auto start=std::chrono::steady_clock::now();auto result=vkCreateComputePipelines(device,pipeline_cache->cache,1,&info,nullptr,output);description.pipeline_creation_nanoseconds+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());pipeline_cache->dirty=true;return result;
 }
 void make_compute(std::span<const uint32_t> words){
  if(words.size()==shader_words.size()&&std::equal(words.begin(),words.end(),shader_words.begin()))return;
  wait_all();destroy_compute();
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};module.codeSize=words.size_bytes();module.pCode=words.data();
  checked(vkCreateShaderModule(device,&module,nullptr,&shader),"vkCreateShaderModule");
  VkDescriptorSetLayoutBinding bindings[3]{};
  for(uint32_t i=0;i<3;++i){bindings[i].binding=i;bindings[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;bindings[i].descriptorCount=1;bindings[i].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;}
  VkDescriptorSetLayoutCreateInfo set_layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};set_layout.bindingCount=3;set_layout.pBindings=bindings;
  checked(vkCreateDescriptorSetLayout(device,&set_layout,nullptr,&descriptors_layout),"vkCreateDescriptorSetLayout");
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT,0,4};
  VkPipelineLayoutCreateInfo pipeline_create{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pipeline_create.setLayoutCount=1;pipeline_create.pSetLayouts=&descriptors_layout;pipeline_create.pushConstantRangeCount=1;pipeline_create.pPushConstantRanges=&push;
  checked(vkCreatePipelineLayout(device,&pipeline_create,nullptr,&pipeline_layout),"vkCreatePipelineLayout");
  VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};compute.layout=pipeline_layout;
  compute.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;compute.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;compute.stage.module=shader;compute.stage.pName="main";
  checked(create_pipeline(compute,&pipeline),"vkCreateComputePipelines");
  const VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,3};
  VkDescriptorPoolCreateInfo pool_create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool_create.maxSets=1;pool_create.poolSizeCount=1;pool_create.pPoolSizes=&pool_size;
  checked(vkCreateDescriptorPool(device,&pool_create,nullptr,&descriptors_pool),"vkCreateDescriptorPool");
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=descriptors_pool;allocate.descriptorSetCount=1;allocate.pSetLayouts=&descriptors_layout;
  checked(vkAllocateDescriptorSets(device,&allocate,&descriptors),"vkAllocateDescriptorSets");
  VkDescriptorBufferInfo buffers[3]{{gpu_input.handle,0,buffer_bytes},{gpu_output.handle,0,buffer_bytes},{gpu_input.handle,0,buffer_bytes}};VkWriteDescriptorSet writes[3]{};
  for(uint32_t i=0;i<3;++i){writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;writes[i].dstSet=descriptors;writes[i].dstBinding=i;writes[i].descriptorCount=1;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[i].pBufferInfo=&buffers[i];}
  vkUpdateDescriptorSets(device,3,writes,0,nullptr);shader_words.assign(words.begin(),words.end());
 }
 void wait_slot(Submission& slot){
  if(!slot.pending)return;
  const auto begin=std::chrono::steady_clock::now();checked(vkWaitForFences(device,1,&slot.fence,VK_TRUE,10000000000ULL),"vkWaitForFences");
  description.fence_wait_nanoseconds+=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count();
  if(slot.timestamps){uint64_t result[2]{};checked(vkGetQueryPoolResults(device,slot.timestamps,0,2,sizeof(result),result,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT),"vkGetQueryPoolResults");const uint64_t mask=timestamp_bits==64?~uint64_t(0):(uint64_t(1)<<timestamp_bits)-1;description.gpu_execution_nanoseconds+=uint64_t(double((result[1]-result[0])&mask)*timestamp_period);++description.timestamped_submissions;}
  slot.pending=false;
 }
 void submit_pending(){if(recording)submit_commands(false);}
 void wait_all(){submit_pending();for(auto& slot:submissions)wait_slot(slot);}
 void begin_commands(uint64_t reserve=0){
  if(recording&&staging_offset+reserve>buffer_bytes){++description.arena_capacity_flushes;submit_pending();}
  // Bound latency and individual command-buffer duration even during loading,
  // when no displayed frame consumes the accumulated resident commands yet.
  if(recording&&recording_batches>=64){++description.batch_limit_flushes;submit_pending();}
  if(recording)return;
  active_submission=next_submission;next_submission=(next_submission+1)%submissions.size();auto& slot=submissions[active_submission];wait_slot(slot);
  staging=slot.staging;command=slot.command;fence=slot.fence;timestamps=slot.timestamps;
  checked(vkResetCommandBuffer(command,0),"vkResetCommandBuffer");
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  checked(vkBeginCommandBuffer(command,&begin),"vkBeginCommandBuffer");
  if(timestamps){vkCmdResetQueryPool(command,timestamps,0,2);vkCmdWriteTimestamp(command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,timestamps,0);}
  staging_offset=0;recording_batches=0;recording=true;
 }
 void make_second_compute(std::span<const uint32_t> words){
  if(words.size()==second_words.size()&&std::equal(words.begin(),words.end(),second_words.begin()))return;
  wait_all();
  if(second_pipeline)vkDestroyPipeline(device,second_pipeline,nullptr);
  if(second_pool)vkDestroyDescriptorPool(device,second_pool,nullptr);
  if(second_shader)vkDestroyShaderModule(device,second_shader,nullptr);
  second_pipeline=VK_NULL_HANDLE;second_pool=VK_NULL_HANDLE;second_shader=VK_NULL_HANDLE;second_descriptors=VK_NULL_HANDLE;second_words.clear();
  if(!gpu_final.handle)make_buffer(gpu_final,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,true);
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};module.codeSize=words.size_bytes();module.pCode=words.data();
  checked(vkCreateShaderModule(device,&module,nullptr,&second_shader),"vkCreateShaderModule(second)");
  VkComputePipelineCreateInfo create{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};create.layout=pipeline_layout;
  create.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;create.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;create.stage.module=second_shader;create.stage.pName="main";
  checked(create_pipeline(create,&second_pipeline),"vkCreateComputePipelines(second)");
  const VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,3};VkDescriptorPoolCreateInfo pool_create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool_create.maxSets=1;pool_create.poolSizeCount=1;pool_create.pPoolSizes=&pool_size;
  checked(vkCreateDescriptorPool(device,&pool_create,nullptr,&second_pool),"vkCreateDescriptorPool(second)");
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=second_pool;allocate.descriptorSetCount=1;allocate.pSetLayouts=&descriptors_layout;
  checked(vkAllocateDescriptorSets(device,&allocate,&second_descriptors),"vkAllocateDescriptorSets(second)");
  VkDescriptorBufferInfo buffers[3]{{gpu_output.handle,0,buffer_bytes},{gpu_final.handle,0,buffer_bytes},{gpu_input.handle,0,buffer_bytes}};VkWriteDescriptorSet writes[3]{};
  for(uint32_t i=0;i<3;++i){writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;writes[i].dstSet=second_descriptors;writes[i].dstBinding=i;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[i].descriptorCount=1;writes[i].pBufferInfo=&buffers[i];}
  vkUpdateDescriptorSets(device,3,writes,0,nullptr);second_words.assign(words.begin(),words.end());
 }
 void submit_commands(bool wait=true){
  if(!recording)return;
  if(timestamps)vkCmdWriteTimestamp(command,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,timestamps,1);
  checked(vkEndCommandBuffer(command),"vkEndCommandBuffer");checked(vkResetFences(device,1,&fence),"vkResetFences");
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&command;
  const auto begin=std::chrono::steady_clock::now();checked(vkQueueSubmit(queue,1,&submit,fence),"vkQueueSubmit");
  description.queue_submit_nanoseconds+=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count();
  recording=false;submissions[active_submission].pending=true;
  if(wait||force_synchronous)wait_slot(submissions[active_submission]);
  if(validation_errors.load())throw std::runtime_error("Vulkan validation reported an error");
  ++description.completed_submissions;
 }
 void make_dispatch_compute(std::span<const uint32_t> words){
  if(words.size()==dispatch_words.size()&&std::equal(words.begin(),words.end(),dispatch_words.begin()))return;
  wait_all();
  if(dispatch_pipeline)vkDestroyPipeline(device,dispatch_pipeline,nullptr);if(dispatch_shader)vkDestroyShaderModule(device,dispatch_shader,nullptr);
  dispatch_pipeline=VK_NULL_HANDLE;dispatch_shader=VK_NULL_HANDLE;dispatch_words.clear();
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};module.codeSize=words.size_bytes();module.pCode=words.data();checked(vkCreateShaderModule(device,&module,nullptr,&dispatch_shader),"vkCreateShaderModule(dispatch)");
  VkComputePipelineCreateInfo create{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};create.layout=pipeline_layout;create.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;create.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;create.stage.module=dispatch_shader;create.stage.pName="main";
  checked(create_pipeline(create,&dispatch_pipeline),"vkCreateComputePipelines(dispatch)");dispatch_words.assign(words.begin(),words.end());
 }
 void mapped_sync(const Buffer& buffer,bool flush){
  if(buffer.coherent)return;
  VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};range.memory=buffer.memory;range.size=VK_WHOLE_SIZE;
  checked(flush?vkFlushMappedMemoryRanges(device,1,&range):vkInvalidateMappedMemoryRanges(device,1,&range),flush?"vkFlushMappedMemoryRanges":"vkInvalidateMappedMemoryRanges");
 }
 std::vector<uint32_t> run_compute(std::span<const uint32_t> words,std::span<const uint32_t> input,uint32_t count,uint32_t work_items,std::span<const uint32_t> next={},uint32_t final_count=0,uint32_t final_items=0,bool preserve_final=false,bool download_result=true,std::span<const VulkanInputPatch> resources={},bool finish_image=true,VulkanDispatchSetup dispatch={},const State* previous_override=nullptr,std::span<const uint32_t> device_indices={},VulkanResidentInput resident_input={}){
  if(!valid_thread())throw std::runtime_error("Vulkan compute used from a non-owner thread");
  if(poisoned)throw std::runtime_error("Vulkan surface cannot be reused after a failed submission");
  if(words.size()<5||words[0]!=0x07230203)throw std::invalid_argument("Invalid SPIR-V module");
  if(input.empty()||input.size_bytes()>buffer_bytes||!count||uint64_t(count)*4>buffer_bytes)throw std::invalid_argument("Compute buffers exceed allocation");
  if(!work_items)work_items=count;
  const bool paired=!next.empty();
  if(paired&&(next.size()<5||next[0]!=0x07230203||!final_count||uint64_t(final_count)*4>buffer_bytes||!final_items))throw std::invalid_argument("Invalid second compute stage");
  if(preserve_final&&(!paired||resident_final_words!=final_count))throw std::invalid_argument("No compatible GPU-resident final state to preserve");
  if(!download_result&&uint64_t(paired?final_count:count)*4<bytes)throw std::invalid_argument("GPU image output requires a color plane covering the image");
  const bool device_read=!device_indices.empty();
  if(device_read&&(!paired||download_result||finish_image||device_indices.size_bytes()>buffer_bytes||std::any_of(device_indices.begin(),device_indices.end(),[&](uint32_t i){return i>=final_count;})))throw std::invalid_argument("Combined framebuffer device read exceeds final storage");
  const bool indirect=!dispatch.spirv.empty();
  if(indirect&&(!paired||dispatch.spirv.size()<5||dispatch.spirv[0]!=0x07230203||uint64_t(dispatch.offset_words)+3>count))throw std::invalid_argument("Invalid GPU indirect-dispatch setup");
  if(dispatch.zero_word_count&&(!indirect||uint64_t(dispatch.zero_offset_words)+dispatch.zero_word_count>count||dispatch.zero_offset_words<dispatch.offset_words+3))throw std::invalid_argument("Invalid GPU bin initialization range");
  uint64_t upload_bytes=input.size_bytes();std::vector<std::pair<uint64_t,uint64_t>> regions;
  for(const auto& patch:resources){
   const uint64_t begin=uint64_t(patch.offset_words)*4,end=begin+patch.words.size_bytes();
   if(patch.words.empty()||begin<input.size_bytes()||end>buffer_bytes)throw std::invalid_argument("GPU resource patch overlaps commands or exceeds allocation");
   regions.emplace_back(begin,end);upload_bytes+=patch.words.size_bytes();
  }
  const auto* metadata=resident_input.source?resident_input.source->state.get():nullptr;
  if(metadata){
   const uint64_t begin=uint64_t(resident_input.destination_word)*4,end=begin+uint64_t(resident_input.words)*4;
   if(metadata==this||metadata->device!=device||metadata->queue_mutex!=queue_mutex||metadata->poisoned||
      !resident_input.words||resident_input.words>metadata->resident_final_words||begin<input.size_bytes()||end>buffer_bytes)
    throw std::invalid_argument("Incompatible GPU-resident metadata input");
   regions.emplace_back(begin,end);
  }
  std::sort(regions.begin(),regions.end());
  for(size_t i=1;i<regions.size();++i)if(regions[i].first<regions[i-1].second)throw std::invalid_argument("GPU resource patches overlap");
  if(upload_bytes>buffer_bytes)throw std::invalid_argument("GPU resource staging exceeds allocation");
  VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(physical,&properties);
  if((uint64_t(work_items)+63)/64>properties.limits.maxComputeWorkGroupCount[0])throw std::invalid_argument("Compute dispatch exceeds device limit");
  const uint64_t final_groups=(uint64_t(final_items)+63)/64;
  if(paired&&final_groups>uint64_t(properties.limits.maxComputeWorkGroupCount[0])*properties.limits.maxComputeWorkGroupCount[1])throw std::invalid_argument("Second compute dispatch exceeds device limit");
  poisoned=true;make_compute(words);
  if(paired)make_second_compute(next);
  if(indirect)make_dispatch_compute(dispatch.spirv);
  if(previous_override&&(previous_override->device!=device||previous_override->queue_mutex!=queue_mutex||!previous_override->resident_final_words))throw std::invalid_argument("Incompatible retained GPU source");
  VkDescriptorBufferInfo previous{previous_override?previous_override->gpu_final.handle:paired?gpu_final.handle:gpu_input.handle,0,previous_override?previous_override->buffer_bytes:buffer_bytes};VkWriteDescriptorSet previous_write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  previous_write.dstSet=descriptors;previous_write.dstBinding=2;previous_write.descriptorCount=1;previous_write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;previous_write.pBufferInfo=&previous;
  if(previous.buffer!=previous_descriptor){wait_all();vkUpdateDescriptorSets(device,1,&previous_write,0,nullptr);previous_descriptor=previous.buffer;}
  if(metadata)resident_input.source->submit_pending();
  begin_commands(upload_bytes);const auto arena=staging_offset;staging_offset+=upload_bytes;++recording_batches;++description.recorded_compute_batches;description.maximum_staging_arena_bytes=std::max(description.maximum_staging_arena_bytes,staging_offset);
  std::memcpy(static_cast<char*>(staging.mapped)+arena,input.data(),input.size_bytes());uint64_t staged=input.size_bytes();
  std::vector<VkBufferCopy> uploads{{arena,0,input.size_bytes()}};
  for(const auto& patch:resources){std::memcpy(static_cast<char*>(staging.mapped)+arena+staged,patch.words.data(),patch.words.size_bytes());uploads.push_back({arena+staged,uint64_t(patch.offset_words)*4,patch.words.size_bytes()});staged+=patch.words.size_bytes();}
  mapped_sync(staging,true);VkBufferMemoryBarrier barriers[4]{};
  for(auto& b:barriers){b.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.size=VK_WHOLE_SIZE;}
  barriers[0].buffer=staging.handle;barriers[0].srcAccessMask=VK_ACCESS_HOST_WRITE_BIT;barriers[0].dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
  barriers[1].buffer=gpu_input.handle;barriers[1].srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;barriers[1].dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
  barriers[2].buffer=gpu_output.handle;barriers[2].srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT;barriers[2].dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
  barriers[3].buffer=readback.handle;barriers[3].srcAccessMask=VK_ACCESS_HOST_READ_BIT;barriers[3].dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,(download_result||device_read)?4:3,barriers,0,nullptr);
  vkCmdCopyBuffer(command,staging.handle,gpu_input.handle,uint32_t(uploads.size()),uploads.data());
  if(metadata){
   VkBufferMemoryBarrier source{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
   source.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
   source.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
   source.srcQueueFamilyIndex=source.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
   source.buffer=metadata->gpu_final.handle;source.size=uint64_t(resident_input.words)*4;
   vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&source,0,nullptr);
   const VkBufferCopy range{0,uint64_t(resident_input.destination_word)*4,source.size};
   vkCmdCopyBuffer(command,source.buffer,gpu_input.handle,1,&range);
  }
  if(dispatch.zero_word_count){
   vkCmdFillBuffer(command,gpu_output.handle,0,uint64_t(dispatch.zero_offset_words)*4,0xcadef00du);
   vkCmdFillBuffer(command,gpu_output.handle,uint64_t(dispatch.zero_offset_words)*4,uint64_t(dispatch.zero_word_count)*4,0);
   const auto end=dispatch.zero_offset_words+dispatch.zero_word_count;
   if(end<count)vkCmdFillBuffer(command,gpu_output.handle,uint64_t(end)*4,uint64_t(count-end)*4,0xcadef00du);
  }else vkCmdFillBuffer(command,gpu_output.handle,0,uint64_t(count)*4,0xcadef00du);
  if(paired){
   VkBufferMemoryBarrier reuse{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};reuse.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;reuse.dstAccessMask=preserve_final?VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT:VK_ACCESS_TRANSFER_WRITE_BIT;
   reuse.srcQueueFamilyIndex=reuse.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;reuse.buffer=gpu_final.handle;reuse.size=VK_WHOLE_SIZE;
   vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,preserve_final?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&reuse,0,nullptr);
   if(!preserve_final)vkCmdFillBuffer(command,gpu_final.handle,0,uint64_t(final_count)*4,0xcadef00du);
  }
  VkBufferMemoryBarrier ready[3]{};
  for(auto& b:ready){b.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.size=VK_WHOLE_SIZE;}
  ready[0].buffer=gpu_input.handle;ready[0].dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
  ready[1].buffer=gpu_output.handle;ready[1].dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
  ready[2].buffer=gpu_final.handle;ready[2].srcAccessMask=preserve_final?VK_ACCESS_SHADER_WRITE_BIT:VK_ACCESS_TRANSFER_WRITE_BIT;ready[2].dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,paired?3:2,ready,0,nullptr);
  if(previous_override){
   VkBufferMemoryBarrier source{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};source.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT;source.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;source.srcQueueFamilyIndex=source.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;source.buffer=previous_override->gpu_final.handle;source.size=VK_WHOLE_SIZE;
   vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,1,&source,0,nullptr);
  }
  vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
  vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline_layout,0,1,&descriptors,0,nullptr);
  vkCmdPushConstants(command,pipeline_layout,VK_SHADER_STAGE_COMPUTE_BIT,0,4,&count);vkCmdDispatch(command,(work_items+63)/64,1,1);
  VkBuffer final_buffer=gpu_output.handle;uint32_t download_count=count;
  if(paired){
   VkBufferMemoryBarrier between[2]{};
   for(auto& b:between){b.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.size=VK_WHOLE_SIZE;}
   between[0].buffer=gpu_output.handle;between[0].srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;between[0].dstAccessMask=VK_ACCESS_SHADER_READ_BIT|(indirect?VK_ACCESS_SHADER_WRITE_BIT:0);
   between[1].buffer=gpu_final.handle;between[1].srcAccessMask=preserve_final?VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT:VK_ACCESS_TRANSFER_WRITE_BIT;between[1].dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
   vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,2,between,0,nullptr);
   if(indirect){
    vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,dispatch_pipeline);vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline_layout,0,1,&second_descriptors,0,nullptr);vkCmdDispatch(command,1,1,1);
    VkBufferMemoryBarrier args{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};args.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;args.dstAccessMask=VK_ACCESS_INDIRECT_COMMAND_READ_BIT|VK_ACCESS_SHADER_READ_BIT;args.srcQueueFamilyIndex=args.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;args.buffer=gpu_output.handle;args.size=VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,1,&args,0,nullptr);
   }
   vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,second_pipeline);
   vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline_layout,0,1,&second_descriptors,0,nullptr);
   const uint32_t groups_x=uint32_t(std::min(final_groups,uint64_t(properties.limits.maxComputeWorkGroupCount[0])));
   const uint32_t groups_y=uint32_t((final_groups+groups_x-1)/groups_x);
   vkCmdPushConstants(command,pipeline_layout,VK_SHADER_STAGE_COMPUTE_BIT,0,4,&final_count);if(indirect)vkCmdDispatchIndirect(command,gpu_output.handle,uint64_t(dispatch.offset_words)*4);else vkCmdDispatch(command,groups_x,groups_y,1);
   final_buffer=gpu_final.handle;download_count=final_count;
  }
  if(download_result||device_read||finish_image){
  VkBufferMemoryBarrier download{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};download.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;download.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
  download.srcQueueFamilyIndex=download.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;download.buffer=final_buffer;download.size=VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&download,0,nullptr);
  }
  if(download_result){
   VkBufferCopy copy{0,0,uint64_t(download_count)*4};vkCmdCopyBuffer(command,final_buffer,readback.handle,1,&copy);
   readback_to_host_barrier();
  }else if(device_read){
   std::vector<VkBufferCopy> copies;copies.reserve(device_indices.size());
   for(size_t i=0;i<device_indices.size();++i)copies.push_back({uint64_t(device_indices[i])*4,i*4,4});
   vkCmdCopyBuffer(command,final_buffer,readback.handle,uint32_t(copies.size()),copies.data());
   readback_to_host_barrier();
  }else if(finish_image){
   image_barrier(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,image_previous_access(),VK_ACCESS_TRANSFER_WRITE_BIT,image_previous_stage());
   VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={width,height,1};
   vkCmdCopyBufferToImage(command,final_buffer,image,layout,1,&copy);
   image_barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  }
  if(download_result||device_read||finish_image||force_synchronous)submit_commands(download_result||device_read);
  if(paired)resident_final_words=download_count;
  if(device_read){
   mapped_sync(readback,false);++description.device_readbacks;
   std::vector<uint32_t> result(device_indices.size());std::memcpy(result.data(),readback.mapped,device_indices.size_bytes());poisoned=false;return result;
  }
  if(!download_result){if(finish_image)++description.gpu_image_finishes;poisoned=false;return {};}
  mapped_sync(readback,false);++description.diagnostic_readbacks;
  std::vector<uint32_t> result(download_count);std::memcpy(result.data(),readback.mapped,size_t(download_count)*4);poisoned=false;return result;
 }
 VkAccessFlags image_previous_access()const{
  if(layout==VK_IMAGE_LAYOUT_UNDEFINED)return 0;
  if(layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)return VK_ACCESS_SHADER_READ_BIT;
  return layout==VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL?VK_ACCESS_TRANSFER_WRITE_BIT:VK_ACCESS_TRANSFER_READ_BIT;
 }
 VkPipelineStageFlags image_previous_stage()const{
  if(layout==VK_IMAGE_LAYOUT_UNDEFINED)return VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  if(layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)return VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  return VK_PIPELINE_STAGE_TRANSFER_BIT;
 }
 void readback_to_host_barrier(){
  VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;host.buffer=readback.handle;host.size=VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&host,0,nullptr);
 }
 void image_barrier(VkImageLayout next,VkAccessFlags source,VkAccessFlags destination,VkPipelineStageFlags source_stage,VkPipelineStageFlags destination_stage=VK_PIPELINE_STAGE_TRANSFER_BIT){
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};barrier.srcAccessMask=source;barrier.dstAccessMask=destination;
  barrier.oldLayout=layout;barrier.newLayout=next;barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  barrier.image=image;barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
  vkCmdPipelineBarrier(command,source_stage,destination_stage,0,0,nullptr,0,nullptr,1,&barrier);layout=next;
 }
 std::vector<uint32_t> read_for_verification(bool from_image){
  if(!valid_thread())throw std::runtime_error("Vulkan verification used from a non-owner thread");
  if(poisoned)throw std::runtime_error("Vulkan surface cannot be reused after a failed submission");
  if(from_image?layout==VK_IMAGE_LAYOUT_UNDEFINED:!resident_final_words)throw std::invalid_argument("No initialized GPU result to verify");
  poisoned=true;begin_commands();
  VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_HOST_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
  ready.srcQueueFamilyIndex=ready.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;ready.buffer=readback.handle;ready.size=VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&ready,0,nullptr);
  const uint32_t count=from_image?uint32_t(bytes/4):resident_final_words;
  if(from_image){
   image_barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,image_previous_access(),VK_ACCESS_TRANSFER_READ_BIT,image_previous_stage());
   VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={width,height,1};
   vkCmdCopyImageToBuffer(command,image,layout,readback.handle,1,&copy);
   image_barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  }else{
   VkBufferMemoryBarrier source{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};source.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT;source.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
   source.srcQueueFamilyIndex=source.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;source.buffer=gpu_final.handle;source.size=VK_WHOLE_SIZE;
   vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&source,0,nullptr);
   VkBufferCopy copy{0,0,uint64_t(count)*4};vkCmdCopyBuffer(command,gpu_final.handle,readback.handle,1,&copy);
  }
  readback_to_host_barrier();submit_commands();mapped_sync(readback,false);
  std::vector<uint32_t> result(count);std::memcpy(result.data(),readback.mapped,size_t(count)*4);
  ++description.diagnostic_readbacks;poisoned=false;return result;
 }
 std::vector<uint32_t> read_device_words(std::span<const uint32_t> indices){
  if(!valid_thread()||poisoned)throw std::runtime_error("Invalid Vulkan device-read owner/state");
  if(indices.empty()||indices.size_bytes()>buffer_bytes||std::any_of(indices.begin(),indices.end(),[&](uint32_t i){return i>=resident_final_words;}))throw std::invalid_argument("Framebuffer device read exceeds initialized storage");
  poisoned=true;begin_commands();VkBufferMemoryBarrier barriers[2]{};
  for(auto& b:barriers){b.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.size=VK_WHOLE_SIZE;}
  barriers[0].buffer=gpu_final.handle;barriers[0].srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT;barriers[0].dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
  barriers[1].buffer=readback.handle;barriers[1].srcAccessMask=VK_ACCESS_HOST_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;barriers[1].dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,2,barriers,0,nullptr);
  std::vector<VkBufferCopy> copies;for(size_t i=0;i<indices.size();++i)copies.push_back({uint64_t(indices[i])*4,i*4,4});
  vkCmdCopyBuffer(command,gpu_final.handle,readback.handle,uint32_t(copies.size()),copies.data());readback_to_host_barrier();submit_commands();mapped_sync(readback,false);
  std::vector<uint32_t> result(indices.size());std::memcpy(result.data(),readback.mapped,indices.size_bytes());++description.device_readbacks;poisoned=false;return result;
 }
 void finish_image(){
  if(!valid_thread()||poisoned)throw std::runtime_error("Invalid Vulkan image-finish owner/state");
  if(uint64_t(resident_final_words)*4<bytes)throw std::invalid_argument("No complete resident color plane");
  poisoned=true;begin_commands();
  VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT;ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
  ready.srcQueueFamilyIndex=ready.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;ready.buffer=gpu_final.handle;ready.size=VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&ready,0,nullptr);
  image_barrier(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,image_previous_access(),VK_ACCESS_TRANSFER_WRITE_BIT,image_previous_stage());
  VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={width,height,1};vkCmdCopyBufferToImage(command,gpu_final.handle,image,layout,1,&copy);
  image_barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  submit_commands(false);++description.gpu_image_finishes;poisoned=false;
 }
 void finish_view(State& source,uint32_t source_y,bool crt,std::span<const uint32_t> view_shader){
  if(!valid_thread()||poisoned||source.poisoned||source.device!=device||source.queue_mutex!=queue_mutex||source.width!=width||source_y+uint64_t(height)>source.height||uint64_t(source.resident_final_words)<uint64_t(source_y+height)*width)throw std::invalid_argument("Invalid visible GPU scanout");
  source.submit_pending();
  if(crt){
   const std::array<uint32_t,3> parameters{width,height,source_y};
   run_compute(view_shader,parameters,width*height,width*height,{},0,0,false,false,{},true,{},&source);
   return;
  }
  poisoned=true;begin_commands();
  VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;ready.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
  ready.srcQueueFamilyIndex=ready.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;ready.buffer=source.gpu_final.handle;ready.size=VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&ready,0,nullptr);
  image_barrier(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,image_previous_access(),VK_ACCESS_TRANSFER_WRITE_BIT,image_previous_stage());
  VkBufferImageCopy copy{};copy.bufferOffset=uint64_t(source_y)*width*4;copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={width,height,1};
  vkCmdCopyBufferToImage(command,source.gpu_final.handle,image,layout,1,&copy);
  image_barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  submit_commands(false);++description.gpu_image_finishes;poisoned=false;
 }
 std::vector<uint32_t> transfer(std::span<const uint32_t> pixels,bool clear,uint32_t bgra=0){
  if(!valid_thread())throw std::runtime_error("Vulkan transfer used from a non-owner thread");
  if(poisoned)throw std::runtime_error("Vulkan surface cannot be reused after a failed transfer");
  if(!clear&&pixels.size_bytes()!=bytes)throw std::invalid_argument("Vulkan upload size differs from image size");
  submit_pending();poisoned=true;begin_commands(bytes);
  if(!clear){
   std::memcpy(staging.mapped,pixels.data(),size_t(bytes));
   if(!staging.coherent){VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};range.memory=staging.memory;range.size=VK_WHOLE_SIZE;checked(vkFlushMappedMemoryRanges(device,1,&range),"vkFlushMappedMemoryRanges");}
  }
  if(!clear){
   VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT;host.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
   host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;host.buffer=staging.handle;host.size=VK_WHOLE_SIZE;
   vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&host,0,nullptr);
  }
  VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};ready.srcAccessMask=VK_ACCESS_HOST_READ_BIT;ready.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
  ready.srcQueueFamilyIndex=ready.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;ready.buffer=readback.handle;ready.size=VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&ready,0,nullptr);
  image_barrier(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,image_previous_access(),VK_ACCESS_TRANSFER_WRITE_BIT,image_previous_stage());
  VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={width,height,1};
  if(clear){
   const VkClearColorValue color{{float((bgra>>16)&255)/255,float((bgra>>8)&255)/255,float(bgra&255)/255,float(bgra>>24)/255}};
   const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
   vkCmdClearColorImage(command,image,layout,&color,1,&range);
  }else vkCmdCopyBufferToImage(command,staging.handle,image,layout,1,&copy);
  image_barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
  vkCmdCopyImageToBuffer(command,image,layout,readback.handle,1,&copy);
  VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;host.buffer=readback.handle;host.size=VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&host,0,nullptr);
  submit_commands();
  if(!readback.coherent){VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};range.memory=readback.memory;range.size=VK_WHOLE_SIZE;checked(vkInvalidateMappedMemoryRanges(device,1,&range),"vkInvalidateMappedMemoryRanges");}
  std::vector<uint32_t> result(size_t(width)*height);std::memcpy(result.data(),readback.mapped,size_t(bytes));++description.diagnostic_readbacks;poisoned=false;return result;
 }
};

VulkanTransferSurface::VulkanTransferSurface(uint32_t w,uint32_t h,bool allow,uint64_t capacity,bool validation):state(std::make_unique<State>(w,h,allow,capacity,validation)){}
VulkanTransferSurface::VulkanTransferSurface(uint32_t w,uint32_t h,VulkanDeviceContext context,uint64_t capacity):state(context.device?std::make_unique<State>(w,h,true,capacity,false,context):nullptr){if(!state)throw std::invalid_argument("Borrowed Vulkan context is empty");}
VulkanTransferSurface::~VulkanTransferSurface()=default;
std::vector<uint32_t> VulkanTransferSurface::roundtrip(std::span<const uint32_t> pixels){State::TimedLock lock(*state);return state->transfer(pixels,false);}
std::vector<uint32_t> VulkanTransferSurface::clear(uint32_t bgra){State::TimedLock lock(*state);return state->transfer({},true,bgra);}
std::vector<uint32_t> VulkanTransferSurface::compute(std::span<const uint32_t> words,std::span<const uint32_t> input,uint32_t count,uint32_t work_items){State::TimedLock lock(*state);return state->run_compute(words,input,count,work_items);}
std::vector<uint32_t> VulkanTransferSurface::compute_pair(std::span<const uint32_t> first,std::span<const uint32_t> second,std::span<const uint32_t> input,uint32_t intermediate,uint32_t final,uint32_t first_items,uint32_t final_items,bool preserve_final){State::TimedLock lock(*state);return state->run_compute(first,input,intermediate,first_items,second,final,final_items,preserve_final);}
void VulkanTransferSurface::execute_pair_to_image(std::span<const uint32_t> first,std::span<const uint32_t> second,std::span<const uint32_t> input,uint32_t intermediate,uint32_t final,uint32_t first_items,uint32_t final_items,bool preserve_final,std::span<const VulkanInputPatch> resources){State::TimedLock lock(*state);state->run_compute(first,input,intermediate,first_items,second,final,final_items,preserve_final,false,resources);}
void VulkanTransferSurface::execute_pair_to_resident(std::span<const uint32_t> first,std::span<const uint32_t> second,std::span<const uint32_t> input,uint32_t intermediate,uint32_t final,uint32_t first_items,uint32_t final_items,bool preserve_final,std::span<const VulkanInputPatch> resources,VulkanDispatchSetup dispatch,VulkanResidentInput resident_input){State::TimedLock lock(*state);state->run_compute(first,input,intermediate,first_items,second,final,final_items,preserve_final,false,resources,false,dispatch,nullptr,{},resident_input);}
std::vector<uint32_t> VulkanTransferSurface::execute_pair_to_resident_and_read(std::span<const uint32_t> first,std::span<const uint32_t> second,std::span<const uint32_t> input,uint32_t intermediate,uint32_t final,uint32_t first_items,uint32_t final_items,std::span<const uint32_t> indices,bool preserve_final,std::span<const VulkanInputPatch> resources,VulkanDispatchSetup dispatch){State::TimedLock lock(*state);
 if(indices.empty())throw std::invalid_argument("Combined framebuffer device read requires indices");
 return state->run_compute(first,input,intermediate,first_items,second,final,final_items,preserve_final,false,resources,false,dispatch,nullptr,indices);
}
void VulkanTransferSurface::submit_pending(){State::TimedLock lock(*state);state->submit_pending();}
void VulkanTransferSurface::finish_resident_image(){State::TimedLock lock(*state);state->finish_image();}
void VulkanTransferSurface::render_view_from(VulkanTransferSurface& source,uint32_t y,bool crt,std::span<const uint32_t> shader){State::TimedLock lock(*state);state->finish_view(*source.state,y,crt,shader);}
void VulkanTransferSurface::resample_resident_from(VulkanTransferSurface& source,uint32_t old_height,uint32_t new_height,std::span<const uint32_t> resample,std::span<const uint32_t> copy){State::TimedLock lock(*state);
 auto valid=[](uint32_t h){return h==720||h==1080;};
 if(!valid(old_height)||!valid(new_height)||source.state.get()==state.get())throw std::invalid_argument("Invalid internal resolution transition");
 const auto old_width=old_height*16/9,new_width=new_height*16/9;
 const auto old_rows=(2048u*old_height+399u)/400u,new_rows=(2048u*new_height+399u)/400u;
 constexpr uint32_t scenes=2048;
 if(source.state->width!=old_width||source.state->height!=old_rows||state->width!=new_width||state->height!=new_rows||source.state->resident_final_words!=old_width*old_rows*2+scenes)throw std::invalid_argument("Retained GPU source dimensions differ");
 if(source.state->device!=state->device||source.state->queue_mutex!=state->queue_mutex)throw std::invalid_argument("Retained GPU source must share the queue context");
 source.state->submit_pending();
 const std::array<uint32_t,8> parameters{old_width,old_height,old_rows,new_width,new_height,new_rows,scenes,0};
 const auto words=new_width*new_rows*2+scenes;
 state->run_compute(resample,parameters,words,65536,copy,words,words,false,false,{},false,{},source.state.get());state->submit_pending();
}
void VulkanTransferSurface::seed_startup_from(VulkanTransferSurface& source,uint32_t height,std::span<const uint32_t> resample,std::span<const uint32_t> copy){State::TimedLock lock(*state);
 const uint32_t width=height*16u/9u,rows=(2048u*height+399u)/400u,scenes=2048u;
 if((height!=720u&&height!=1080u)||state->width!=width||state->height!=rows||source.state->width!=512u||source.state->height!=2048u||source.state->resident_final_words!=512u*2048u*2u+scenes||source.state->device!=state->device||source.state->queue_mutex!=state->queue_mutex)throw std::invalid_argument("Invalid GPU startup seed");
 source.state->submit_pending();const std::array<uint32_t,8> parameters{512,400,2048,width,height,rows,scenes,1};const auto words=width*rows*2+scenes;
 state->run_compute(resample,parameters,words,65536,copy,words,words,false,false,{},false,{},source.state.get());state->submit_pending();
}
std::vector<uint32_t> VulkanTransferSurface::read_resident_for_verification(){State::TimedLock lock(*state);return state->read_for_verification(false);}
std::vector<uint32_t> VulkanTransferSurface::read_image_for_verification(){State::TimedLock lock(*state);return state->read_for_verification(true);}
std::vector<uint32_t> VulkanTransferSurface::read_resident_words_for_device(std::span<const uint32_t> indices){State::TimedLock lock(*state);return state->read_device_words(indices);}
void VulkanTransferSurface::save_pipeline_cache(){State::TimedLock lock(*state);state->pipeline_cache->save();}
VulkanDeviceContext VulkanTransferSurface::device_context()const{State::TimedLock lock(*state);return {state->instance,state->physical,state->device,state->description.queue_family,state->context_diagnostics,state->queue_mutex,state->cache_directory,state->pipeline_cache};}
VulkanImageInfo VulkanTransferSurface::image_info()const{State::TimedLock lock(*state);return {state->device,uint64_t(reinterpret_cast<uintptr_t>(state->image)),uint32_t(state->layout),state->width,state->height,state->layout!=VK_IMAGE_LAYOUT_UNDEFINED};}
VulkanTransferInfo VulkanTransferSurface::info()const{State::TimedLock lock(*state);state->wait_all();auto info=state->description;info.pipeline_cache_loaded_bytes=state->pipeline_cache->loaded_bytes;info.pipeline_cache_saved_bytes=state->pipeline_cache->saved_bytes;info.validation_errors=state->validation_errors.load();if(state->context_diagnostics){info.validation_layer=state->context_diagnostics->validation_layer;info.synchronization_validation=state->context_diagnostics->synchronization_validation;info.validation_errors+=state->context_diagnostics->errors.load();}return info;}
