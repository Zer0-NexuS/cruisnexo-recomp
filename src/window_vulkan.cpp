#include "window_vulkan.hpp"
#include "vulkan_device_policy.hpp"
#include <vulkan/vulkan.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
static_assert(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU==1&&VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU==2&&VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU==3&&VK_PHYSICAL_DEVICE_TYPE_CPU==4);
namespace {
void check(VkResult value,const char* name){if(value!=VK_SUCCESS)throw std::runtime_error(std::string(name)+" failed: "+std::to_string(value));}
VKAPI_ATTR VkBool32 VKAPI_CALL diagnostic(VkDebugUtilsMessageSeverityFlagBitsEXT severity,VkDebugUtilsMessageTypeFlagsEXT,const VkDebugUtilsMessengerCallbackDataEXT* data,void* user){
 if(severity&VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT){++static_cast<VulkanContextDiagnostics*>(user)->errors;std::fprintf(stderr,"Vulkan window validation error: %s\n",data->pMessage);}return VK_FALSE;
}
}
struct WindowVulkanInstance::State {
 VkInstance instance=VK_NULL_HANDLE;VkDebugUtilsMessengerEXT messenger=VK_NULL_HANDLE;
 PFN_vkGetInstanceProcAddr get_proc=nullptr;bool loaded=false;
 std::shared_ptr<VulkanContextDiagnostics> diagnostics=std::make_shared<VulkanContextDiagnostics>();
 explicit State(bool validation){try{initialize(validation);}catch(...){release();throw;}}
 ~State(){release();}
 void release(){
  if(instance&&get_proc){
   if(messenger){auto destroy=reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(get_proc(instance,"vkDestroyDebugUtilsMessengerEXT"));if(destroy)destroy(instance,messenger,nullptr);messenger=VK_NULL_HANDLE;}
   auto destroy=reinterpret_cast<PFN_vkDestroyInstance>(get_proc(instance,"vkDestroyInstance"));if(destroy)destroy(instance,nullptr);instance=VK_NULL_HANDLE;
  }
  if(loaded){SDL_Vulkan_UnloadLibrary();loaded=false;}
 }
 void initialize(bool validation){
  if(!SDL_Vulkan_LoadLibrary(nullptr))throw std::runtime_error(SDL_GetError());loaded=true;
  get_proc=reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());if(!get_proc)throw std::runtime_error("Vulkan entry point missing");
  auto version_fn=reinterpret_cast<PFN_vkEnumerateInstanceVersion>(get_proc(nullptr,"vkEnumerateInstanceVersion"));uint32_t version=VK_API_VERSION_1_0;
  if(version_fn)check(version_fn(&version),"vkEnumerateInstanceVersion");if(version<VK_API_VERSION_1_1)throw std::runtime_error("Vulkan 1.1 or newer is required");
  uint32_t count=0;auto required=SDL_Vulkan_GetInstanceExtensions(&count);if(!required)throw std::runtime_error(SDL_GetError());
  std::vector<const char*> extensions(required,required+count);const char* layer="VK_LAYER_KHRONOS_validation";
  auto enumerate_layers=reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(get_proc(nullptr,"vkEnumerateInstanceLayerProperties"));
  auto enumerate_extensions=reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(get_proc(nullptr,"vkEnumerateInstanceExtensionProperties"));
  if(!enumerate_layers||!enumerate_extensions)throw std::runtime_error("Vulkan enumeration entry points missing");
  if(validation){
   check(enumerate_layers(&count,nullptr),"vkEnumerateInstanceLayerProperties");std::vector<VkLayerProperties> layers(count);check(enumerate_layers(&count,layers.data()),"vkEnumerateInstanceLayerProperties");
   if(!std::any_of(layers.begin(),layers.end(),[&](const auto& x){return !std::strcmp(x.layerName,layer);}))throw std::runtime_error("Requested Vulkan validation layer missing");
   std::vector<VkExtensionProperties> supported;
   for(const char* provider:{static_cast<const char*>(nullptr),layer}){check(enumerate_extensions(provider,&count,nullptr),"vkEnumerateInstanceExtensionProperties");std::vector<VkExtensionProperties> extra(count);check(enumerate_extensions(provider,&count,extra.data()),"vkEnumerateInstanceExtensionProperties");supported.insert(supported.end(),extra.begin(),extra.end());}
   for(const char* name:{VK_EXT_DEBUG_UTILS_EXTENSION_NAME,VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME}){
    if(!std::any_of(supported.begin(),supported.end(),[&](const auto& x){return !std::strcmp(x.extensionName,name);}))throw std::runtime_error("Requested Vulkan validation extension missing");extensions.push_back(name);
   }
   diagnostics->validation_layer=true;diagnostics->synchronization_validation=true;
  }
  VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};debug.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;debug.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;debug.pfnUserCallback=diagnostic;debug.pUserData=diagnostics.get();
  const VkValidationFeatureEnableEXT sync=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;VkValidationFeaturesEXT features{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};features.enabledValidationFeatureCount=1;features.pEnabledValidationFeatures=&sync;features.pNext=&debug;
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};app.pApplicationName="Cruisn Exotica PC Recomp";app.apiVersion=VK_API_VERSION_1_1;
  VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};create.pApplicationInfo=&app;create.enabledExtensionCount=uint32_t(extensions.size());create.ppEnabledExtensionNames=extensions.data();
  if(validation){create.enabledLayerCount=1;create.ppEnabledLayerNames=&layer;create.pNext=&features;}
  auto make=reinterpret_cast<PFN_vkCreateInstance>(get_proc(nullptr,"vkCreateInstance"));if(!make)throw std::runtime_error("Vulkan instance creation entry point missing");check(make(&create,nullptr,&instance),"vkCreateInstance");
  if(validation){auto make_debug=reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(get_proc(instance,"vkCreateDebugUtilsMessengerEXT"));if(!make_debug)throw std::runtime_error("Vulkan debug callback entry point missing");check(make_debug(instance,&debug,nullptr,&messenger),"vkCreateDebugUtilsMessengerEXT");}
 }
};
WindowVulkanInstance::WindowVulkanInstance(bool validation):state(std::make_unique<State>(validation)){}
WindowVulkanInstance::~WindowVulkanInstance()=default;
void* WindowVulkanInstance::instance()const{return state->instance;}
std::shared_ptr<VulkanContextDiagnostics> WindowVulkanInstance::diagnostics()const{return state->diagnostics;}

void* WindowVulkanInstance::hardware_physical_device()const{
 uint32_t count=0;check(vkEnumeratePhysicalDevices(state->instance,&count,nullptr),"vkEnumeratePhysicalDevices");std::vector<VkPhysicalDevice> devices(count);check(vkEnumeratePhysicalDevices(state->instance,&count,devices.data()),"vkEnumeratePhysicalDevices");VkPhysicalDevice selected=VK_NULL_HANDLE;int score=-1;
 for(auto device:devices){
  VkPhysicalDeviceProperties p{};vkGetPhysicalDeviceProperties(device,&p);if(!hardware_vulkan_device(uint32_t(p.deviceType))||p.apiVersion<VK_API_VERSION_1_1)continue;
  uint32_t families=0;vkGetPhysicalDeviceQueueFamilyProperties(device,&families,nullptr);std::vector<VkQueueFamilyProperties> queues(families);vkGetPhysicalDeviceQueueFamilyProperties(device,&families,queues.data());
  constexpr VkQueueFlags required=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;if(!std::any_of(queues.begin(),queues.end(),[&](const auto& q){return q.queueCount&&(q.queueFlags&required)==required;}))continue;
  uint32_t extensions=0;check(vkEnumerateDeviceExtensionProperties(device,nullptr,&extensions,nullptr),"vkEnumerateDeviceExtensionProperties");std::vector<VkExtensionProperties> supported(extensions);check(vkEnumerateDeviceExtensionProperties(device,nullptr,&extensions,supported.data()),"vkEnumerateDeviceExtensionProperties");if(!std::any_of(supported.begin(),supported.end(),[](const auto& e){return !std::strcmp(e.extensionName,VK_KHR_SWAPCHAIN_EXTENSION_NAME);}))continue;
  const int rank=p.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU?3:p.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU?2:1;if(rank>score){selected=device;score=rank;}
 }
 if(!selected)throw std::runtime_error("A hardware Vulkan 1.1 graphics device is required. Software Vulkan renderers are not supported.");return selected;
}
