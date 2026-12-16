#include "recomp_hostkit/service.hpp"
#include "recomp_hostkit/json.hpp"
#include "game_host.hpp"
#include <atomic>
#include "online_invite_row.hpp"
#include "steering_input.hpp"
#include <chrono>
#include "native_host_timing.hpp"
#include "host_av_timing.hpp"
#include "service_controls.hpp"
#include "service_navigation.hpp"
#include "window_vulkan.hpp"
#include "build_identity.hpp"
#include "native_startup.hpp"
#include "presentation_surface.hpp"
#include "diagnostic_breadcrumbs.hpp"
#include "recomp_hostkit/input.hpp"
#include "recomp_hostkit/overlay_sdl.hpp"
#include "recomp_hostkit/viewport.hpp"
#include <SDL3/SDL.h>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>
#include <fstream>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <thread>

namespace {
using namespace rhk::ui;
void checked(bool ok){if(!ok)throw std::runtime_error(SDL_GetError());}
void loading_bar(SDL_Renderer* renderer,const SDL_FRect& track,double progress){
 checked(SDL_SetRenderDrawColor(renderer,97,64,31,255));checked(SDL_RenderFillRect(renderer,&track));
 const float border=std::max(1.f,std::floor(track.h*.12f));
 const SDL_FRect inner{track.x+border,track.y+border,track.w-2*border,track.h-2*border};
 checked(SDL_SetRenderDrawColor(renderer,27,23,24,255));checked(SDL_RenderFillRect(renderer,&inner));
 constexpr SDL_FColor stops[]{{1.f,217.f/255,0,1},{240.f/255,74.f/255,5.f/255,1},{190.f/255,0,12.f/255,1}};
 constexpr int indices[]{0,1,2,0,2,3};
 const float amount=float(std::clamp(progress,0.,.995));
 for(int segment=0;segment<2;++segment){
  const float begin=segment*.5f,end=std::min(amount,begin+.5f);if(end<=begin)continue;
  const float part=(end-begin)*2;
  const auto a=stops[segment],b=stops[segment+1];const SDL_FColor c{a.r+(b.r-a.r)*part,a.g+(b.g-a.g)*part,a.b+(b.b-a.b)*part,1};
  const float x0=inner.x+inner.w*begin,x1=inner.x+inner.w*end;
  const SDL_Vertex vertices[]{{{x0,inner.y},a,{}},{{x1,inner.y},c,{}},{{x1,inner.y+inner.h},c,{}},{{x0,inner.y+inner.h},a,{}}};
  checked(SDL_RenderGeometry(renderer,nullptr,vertices,4,indices,6));
 }
}
std::vector<Action> actions(){return {
 {"left","STEER LEFT",{SDL_SCANCODE_LEFT,SDL_SCANCODE_UNKNOWN},{PadKind::Direction,2}},
 {"right","STEER RIGHT",{SDL_SCANCODE_RIGHT,SDL_SCANCODE_UNKNOWN},{PadKind::Direction,3}},
 {"gas","ACCELERATE",{SDL_SCANCODE_UP,SDL_SCANCODE_UNKNOWN},{PadKind::AxisPositive,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER}},
 {"brake","BRAKE",{SDL_SCANCODE_DOWN,SDL_SCANCODE_UNKNOWN},{PadKind::AxisPositive,SDL_GAMEPAD_AXIS_LEFT_TRIGGER}},
 {"start","START",{SDL_SCANCODE_RETURN,SDL_SCANCODE_UNKNOWN},{PadKind::Button,SDL_GAMEPAD_BUTTON_START}},
 {"view1","VIEW 1",{SDL_SCANCODE_1,SDL_SCANCODE_UNKNOWN},{PadKind::Button,SDL_GAMEPAD_BUTTON_SOUTH}},
 {"view2","VIEW 2",{SDL_SCANCODE_2,SDL_SCANCODE_UNKNOWN},{PadKind::Button,SDL_GAMEPAD_BUTTON_EAST}},
 {"view3","VIEW 3",{SDL_SCANCODE_3,SDL_SCANCODE_UNKNOWN},{PadKind::Button,SDL_GAMEPAD_BUTTON_WEST}},
 {"view4","VIEW 4",{SDL_SCANCODE_4,SDL_SCANCODE_UNKNOWN},{PadKind::Button,SDL_GAMEPAD_BUTTON_NORTH}},
 {"gear1","GEAR 1",{SDL_SCANCODE_Z,SDL_SCANCODE_UNKNOWN},{PadKind::Button,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}},
 {"gear2","GEAR 2",{SDL_SCANCODE_X,SDL_SCANCODE_UNKNOWN},{PadKind::Button,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}},
 {"gear3","GEAR 3",{SDL_SCANCODE_C,SDL_SCANCODE_UNKNOWN},{PadKind::Button,SDL_GAMEPAD_BUTTON_LEFT_STICK}},
 {"gear4","GEAR 4",{SDL_SCANCODE_V,SDL_SCANCODE_UNKNOWN},{PadKind::Button,SDL_GAMEPAD_BUTTON_RIGHT_STICK}}
};}
}

struct GameHost::State {
 SDL_Window* window=nullptr;SDL_Renderer* renderer=nullptr;SDL_Texture* texture=nullptr;SDL_Texture* brand_logo=nullptr;
 int brand_width=0,brand_height=0;
 std::unique_ptr<WindowVulkanInstance> window_vulkan;
 std::shared_ptr<std::recursive_mutex> queue_mutex=std::make_shared<std::recursive_mutex>();
 SDL_AudioStream* stream=nullptr;unsigned audio_rate=0;std::vector<int16_t> pcm;
 std::unique_ptr<SteeringInput> steering;std::unique_ptr<InputMapper> input;std::unique_ptr<SdlOverlay> overlay;std::unique_ptr<Menu> menu;
 std::filesystem::path prefs,captures;bool running=true,muted=false,fullscreen=false,diagnostic=false;
 DigitalSteeringRamp digital_steering;
 bool steering_dirty=false;uint64_t steering_change_time=0;
 bool focused=true,keyboard_remap=true,have_frame=false,captured=false;
 bool startup_loading=false,have_presented=false,startup_captured=false;
 uint64_t presented_native_epoch=~uint64_t(0);
 const std::shared_ptr<CabinetLink> network;std::atomic<bool> link_restart=false;
 std::string link_endpoint="127.0.0.1:29870",link_invitation,relay_endpoint,relay_name="CRUISN LOBBY";
 unsigned lobby_page=0;
 ServiceNavigation service_navigation;
 uint64_t service_pulse_until=0;bool deferred_service_request=false,operator_freeplay=true;
 uint64_t epoch=0,last_time=0,last_present=0,paused_time=0,pacing_guest_epoch=0,last_present_wall=0,startup_cycles=0;
 double capture_at=54.5;
 std::function<void()> synchronize;
 std::shared_ptr<VulkanTransferSurface> gpu_surface;
 InternalResolution resolution=InternalResolution::FullHD1080;
 GameHost::ResolutionHandler resolution_handler;
 std::function<void(bool)> crt_handler;
 HostVideoOptions video;
 bool refresh_game_view=true;
 uint64_t imported_image=0;
 uint32_t gpu_scanout_y=0;
 mutable HostExecutionStats stats;
 std::ofstream performance,steering_trace;uint64_t last_steering_trace=0;
 uint64_t performance_start=0,performance_time=0,performance_cycles=0,performance_presents=0,performance_gpu_presents=0;
 uint64_t flush_ns=0,sync_ns=0,draw_ns=0,present_ns=0;
 uint64_t pacing_requested_ns=0,pacing_actual_ns=0,pacing_oversleep_ns=0,maximum_pacing_lag_ns=0;
 uint64_t host_timeline_rebases=0,audio_queue_resets=0,audio_discarded_samples=0,audio_peak_queued_bytes=0;
 uint64_t previous_game_present_time=0,maximum_present_gap=0;
 bool performance_interval_paused=false;
 SDL_Joystick* virtual_joystick=nullptr;SDL_JoystickID virtual_id=0;
 State(std::filesystem::path p,bool test,std::shared_ptr<CabinetLink> link):prefs(std::move(p)),diagnostic(test),network(link?std::move(link):std::make_shared<CabinetLink>()){
  try{
   video.vsync=!diagnostic;
   if(!diagnostic)network->enable_race_pump();
   SDL_SetMainReady();
   checked(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_AUDIO|SDL_INIT_GAMEPAD));
   if(prefs.empty())prefs=GameHost::preferences_path();
   {std::ifstream settings(prefs/"video.ini");std::string line;
    while(std::getline(settings,line)){
     if(!line.empty()&&line.back()=='\r')line.pop_back();
     constexpr std::string_view key="internal_resolution=";
     if(line.starts_with(key))try{resolution=parse_internal_resolution(std::string_view(line).substr(key.size()));}catch(const std::invalid_argument&){resolution=InternalResolution::FullHD1080;}
     if(line=="crt=1"||line=="crt=0")video.crt=line.back()=='1';
     if(line=="bilinear=1"||line=="bilinear=0")video.bilinear=line.back()=='1';
     if(line=="vsync=1"||line=="vsync=0")video.vsync=line.back()=='1';
    }
   }
   {const auto base=SDL_GetBasePath();if(base){std::ifstream settings(std::filesystem::path(base)/"defaults/online_server.txt");std::string value;
    if(std::getline(settings,value)&&value.size()<=255&&rhk::net::valid_service_origin(value))relay_endpoint=value;}}
   {std::ifstream settings(prefs/"online.ini");std::string value;if(std::getline(settings,value)&&value.size()<=255&&rhk::net::valid_service_origin(value))relay_endpoint=value;}
   if(!diagnostic)network->load_profile(prefs);
   if(const char* value=std::getenv("CRUISN_INTERNAL_RESOLUTION"))resolution=parse_internal_resolution(value);
   const auto size=internal_render_size(resolution);
   const auto title=std::string("Cruis'n Exotica - ")+cruisn_build_id;
   window=SDL_CreateWindow(title.c_str(),int(size.width),int(size.height),SDL_WINDOW_RESIZABLE);
   if(!window)throw std::runtime_error(SDL_GetError());
   const bool diagnostic_vulkan=diagnostic&&std::getenv("CRUISN_HOST_VULKAN_DIAGNOSTIC");
#ifndef _WIN32
   if(diagnostic&&!diagnostic_vulkan)renderer=SDL_CreateRenderer(window,"software");
   else
#endif
   {
    window_vulkan=std::make_unique<WindowVulkanInstance>(diagnostic||std::getenv("CRUISN_VULKAN_VALIDATION"));
    struct Properties {SDL_PropertiesID value=SDL_CreateProperties();~Properties(){SDL_DestroyProperties(value);}} props;
    if(!props.value)throw std::runtime_error(SDL_GetError());
    checked(SDL_SetStringProperty(props.value,SDL_PROP_RENDERER_CREATE_NAME_STRING,"vulkan"));
    checked(SDL_SetPointerProperty(props.value,SDL_PROP_RENDERER_CREATE_WINDOW_POINTER,window));
    checked(SDL_SetPointerProperty(props.value,SDL_PROP_RENDERER_CREATE_VULKAN_INSTANCE_POINTER,window_vulkan->instance()));
#ifdef _WIN32
    checked(SDL_SetPointerProperty(props.value,SDL_PROP_RENDERER_CREATE_VULKAN_PHYSICAL_DEVICE_POINTER,window_vulkan->hardware_physical_device()));
#endif
    renderer=SDL_CreateRendererWithProperties(props.value);
   }
   if(!renderer)throw std::runtime_error(SDL_GetError());
   checked(SDL_SetRenderVSync(renderer,video.vsync?1:0));
   texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,int(size.width),int(size.height));
   if(!texture)throw std::runtime_error(SDL_GetError());
   checked(SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_NONE));
   checked(SDL_SetTextureScaleMode(texture,video.bilinear?SDL_SCALEMODE_LINEAR:SDL_SCALEMODE_NEAREST));
   input=std::make_unique<InputMapper>(actions());
   steering=std::make_unique<SteeringInput>();try{steering->load(prefs/"steering.ini");}catch(const std::exception&){steering=std::make_unique<SteeringInput>();}steering->refresh();
   overlay=std::make_unique<SdlOverlay>(renderer);
   const auto base=SDL_GetBasePath();if(!base)throw std::runtime_error(SDL_GetError());
   const auto logo_path=std::string(base)+"defaults/cruisn_exotica_logo.png";
   auto* logo_surface=SDL_LoadPNG(logo_path.c_str());if(!logo_surface)throw std::runtime_error(std::string("Cannot load Cruis'n Exotica logo: ")+SDL_GetError());
   brand_width=logo_surface->w;brand_height=logo_surface->h;
   brand_logo=SDL_CreateTextureFromSurface(renderer,logo_surface);SDL_DestroySurface(logo_surface);
   if(!brand_logo)throw std::runtime_error(SDL_GetError());
   checked(SDL_SetTextureBlendMode(brand_logo,SDL_BLENDMODE_BLEND));checked(SDL_SetTextureScaleMode(brand_logo,SDL_SCALEMODE_LINEAR));
   overlay->set_brand(brand_logo);
   Theme theme;theme.title="CRUIS'N EXOTICA";theme.subtitle=std::string("FAN-MADE PC PROJECT / ")+cruisn_build_id;
   menu=std::make_unique<Menu>([this](std::string_view id){return page(id);},std::move(theme));
   std::string error;
   if(std::filesystem::exists(prefs/"input.ini")&&!input->load(prefs/"input.ini",error))throw std::runtime_error(error);
   {std::filesystem::create_directories(prefs);steering_trace.open(prefs/"steering_trace.csv",std::ios::trunc);if(steering_trace)steering_trace<<"wall_ms,mode,gamepad_id,wheel_id,gamepad_adc,wheel_raw,actual_adc,wheel_center,gamepad_center,gamepad_sensitivity,wheel_sensitivity,focused,menu_open,centering_status,motor_level\n";}
   write_steering_devices();
   if(const char* path=std::getenv("CRUISN_HOST_CAPTURE_DIR"))captures=path;
   if(const char* time=std::getenv("CRUISN_HOST_CAPTURE_AT")){
    capture_at=std::stod(time);if(!std::isfinite(capture_at)||capture_at<0)throw std::invalid_argument("Invalid host capture time");
   }
   epoch=last_time=SDL_GetTicksNS();
  }catch(...){release();throw;}
 }
 ~State(){release();}
 void release(){if(steering_dirty&&steering)try{steering->save(prefs/"steering.ini");}catch(const std::exception&){}menu.reset();overlay.reset();input.reset();steering.reset();if(virtual_joystick)SDL_CloseJoystick(virtual_joystick);if(virtual_id)SDL_DetachVirtualJoystick(virtual_id);SDL_DestroyAudioStream(stream);SDL_DestroyTexture(texture);SDL_DestroyTexture(brand_logo);gpu_surface.reset();SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);window_vulkan.reset();SDL_Quit();}
 VulkanDeviceContext vulkan_context()const{
  if(std::string_view(SDL_GetRendererName(renderer))!="vulkan")throw std::runtime_error("Direct GPU presentation requires SDL's Vulkan renderer");
  const auto props=SDL_GetRendererProperties(renderer);
  VulkanDeviceContext context;
  context.instance=SDL_GetPointerProperty(props,SDL_PROP_RENDERER_VULKAN_INSTANCE_POINTER,nullptr);
  context.physical_device=SDL_GetPointerProperty(props,SDL_PROP_RENDERER_VULKAN_PHYSICAL_DEVICE_POINTER,nullptr);
  context.device=SDL_GetPointerProperty(props,SDL_PROP_RENDERER_VULKAN_DEVICE_POINTER,nullptr);
  const auto family=SDL_GetNumberProperty(props,SDL_PROP_RENDERER_VULKAN_GRAPHICS_QUEUE_FAMILY_INDEX_NUMBER,-1);
  if(!context.instance||!context.physical_device||!context.device||family<0)throw std::runtime_error("SDL did not provide a complete Vulkan context");
  context.cache_directory=prefs/"cache";context.queue_family=uint32_t(family);context.queue_mutex=queue_mutex;if(window_vulkan)context.diagnostics=window_vulkan->diagnostics();return context;
 }
 void use_gpu_surface(std::shared_ptr<VulkanTransferSurface> surface){
  std::lock_guard lock(*queue_mutex);
  if(!surface||surface->device_context().device!=vulkan_context().device)throw std::invalid_argument("Render image and window must share the same Vulkan device");
  if(gpu_surface==surface)return;
  checked(SDL_FlushRenderer(renderer));
  SDL_DestroyTexture(texture);texture=nullptr;imported_image=0;have_frame=false;
  gpu_surface=std::move(surface);
 }
 void import_gpu_image(){
  const auto view=gpu_surface->image_info();if(!view.ready)return;
  const auto size=internal_render_size(resolution);
  if(view.width!=size.width||(view.height!=size.height&&view.height!=size.storage_rows())||view.layout!=5||!view.image)throw std::runtime_error("GPU image does not match the selected internal resolution");
  if(imported_image==view.image)return;
  struct Properties {SDL_PropertiesID value=SDL_CreateProperties();~Properties(){SDL_DestroyProperties(value);}} props;
  if(!props.value)throw std::runtime_error(SDL_GetError());
  checked(SDL_SetNumberProperty(props.value,SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,SDL_PIXELFORMAT_ARGB8888));
  checked(SDL_SetNumberProperty(props.value,SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,SDL_TEXTUREACCESS_STATIC));
  checked(SDL_SetNumberProperty(props.value,SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER,view.width));
  checked(SDL_SetNumberProperty(props.value,SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,view.height));
  checked(SDL_SetNumberProperty(props.value,SDL_PROP_TEXTURE_CREATE_VULKAN_TEXTURE_NUMBER,Sint64(view.image)));
  checked(SDL_SetNumberProperty(props.value,SDL_PROP_TEXTURE_CREATE_VULKAN_LAYOUT_NUMBER,view.layout));
  auto* imported=SDL_CreateTextureWithProperties(renderer,props.value);if(!imported)throw std::runtime_error(SDL_GetError());
  SDL_DestroyTexture(texture);texture=imported;imported_image=view.image;
  checked(SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_NONE));checked(SDL_SetTextureScaleMode(texture,video.bilinear?SDL_SCALEMODE_LINEAR:SDL_SCALEMODE_NEAREST));
 }
 Row action(std::string id,std::string label,std::function<void()> fn){Row r;r.id=std::move(id);r.label=std::move(label);r.activate=std::move(fn);return r;}
 Row label(std::string id,std::string name,std::string value){auto r=action(std::move(id),std::move(name),[]{});r.kind=Kind::Label;r.value=[value]{return value;};return r;}
 void save_steering(){steering_dirty=true;steering_change_time=SDL_GetTicksNS();}
 void save_input(){std::string error;if(!input->save(prefs/"input.ini",error))throw std::runtime_error(error);}
 void set_fullscreen(bool value){checked(SDL_SetWindowFullscreen(window,value));fullscreen=value;}
 void save_video(){
  std::filesystem::create_directories(prefs);
  std::ofstream settings(prefs/"video.ini",std::ios::trunc);
  settings<<"internal_resolution="<<internal_resolution_name(resolution)<<'\n'<<"crt="<<video.crt<<'\n'<<"bilinear="<<video.bilinear<<'\n'<<"vsync="<<video.vsync<<'\n';
  if(!settings)throw std::runtime_error("Cannot save video settings");
 }
 void set_crt(bool value){if(crt_handler)crt_handler(value);video.crt=value;refresh_game_view=true;save_video();}
 void set_bilinear(bool value){
  // During loading and immediately after a mode change the resident image has
  // no imported SDL texture yet. import_gpu_image applies the saved choice.
  if(texture)checked(SDL_SetTextureScaleMode(texture,value?SDL_SCALEMODE_LINEAR:SDL_SCALEMODE_NEAREST));
  video.bilinear=value;save_video();
 }
 void set_vsync(bool value){
  if(!SDL_SetRenderVSync(renderer,value?1:0)){menu->notice("VSYNC MODE UNAVAILABLE");return;}
  video.vsync=value;save_video();
 }
 void set_resolution(InternalResolution mode){
  internal_render_size(mode);
  if(mode==resolution)return;
  if(!resolution_handler)throw std::logic_error("Internal resolution requires the native Vulkan renderer");
  checked(SDL_FlushRenderer(renderer));
  auto replacement=resolution_handler(mode);
  resolution=mode;use_gpu_surface(std::move(replacement));
  refresh_game_view=true;save_video();
 }
 Page page(std::string_view id){
  Page p;
  if(id=="root"){
   p.title="PAUSE MENU";p.root=true;p.description=operator_freeplay?"FAN-MADE PC RECOMP  /  FREEPLAY ON":"FAN-MADE PC RECOMP  /  COIN MODE";
   p.rows={action("resume","RESUME",[this]{menu->close();}),action("video","VIDEO",[this]{menu->navigate("video");}),action("controls","CONTROLS",[this]{menu->navigate("controls");}),action("audio","AUDIO",[this]{menu->navigate("audio");}),action("online","ONLINE PLAY",[this]{menu->navigate("online");}),action("service","SERVICE MENU  [F2]",[this]{menu->close();service_navigation.request(SDL_GetTicksNS());if(startup_loading)deferred_service_request=true;else service_pulse_until=SDL_GetTicksNS()+100000000;menu->notice("UP/DOWN OR D-PAD NAVIGATES  /  ENTER/A SELECTS  /  ESC/B BACK");}),action("quit","EXIT GAME",[this]{running=false;})};
  }else if(id=="online"){
   p.title="ONLINE PLAY";const auto info=network->info();p.description=info.status;
   auto command=[&](const char* id,const char* label,std::function<void()> work){auto row=action(id,label,[this,work=std::move(work)]{try{work();}catch(const std::exception& e){menu->notice(e.what());}});p.rows.push_back(std::move(row));};
   if(!info.lobby_name.empty())p.rows.push_back(label("lobby","LOBBY",info.lobby_name));
   if(info.hosting||info.relayed||info.connected){
    p.rows.push_back(label("players","CABINETS",std::to_string(info.players)+" / "+std::to_string(info.lobby_capacity)+"   READY "+std::to_string(info.ready_count)));
    if(!info.invite_code.empty())p.rows.push_back(label("code","LOBBY CODE",info.invite_code));
   }else if(!info.port){
    command("create","HOST LOBBY",[this]{network->host_lobby(relay_name);});
    p.rows.back().help="Open a lobby so friends can find it under Join Lobby.";
    command("browse","JOIN LOBBY",[this]{lobby_page=0;network->browse_direct(true);menu->navigate("direct_rooms");});
   }
   auto ready=action("ready","READY",[this]{network->set_ready(!network->info().local_ready);});ready.kind=Kind::Toggle;ready.value=[this]{return network->info().local_ready?"YES":"NO";};ready.enabled=[this]{auto i=network->info();return i.connected&&!i.playing&&!i.starting;};p.rows.push_back(std::move(ready));
   auto start=action("start","START RACE",[this]{try{network->request_start();menu->notice("STARTING LINKED RACE");}catch(const std::exception& e){menu->notice(e.what());}});start.enabled=[this]{auto i=network->info();return i.hosting&&i.connected&&i.local_ready&&i.peer_ready&&!i.playing&&!i.starting;};start.help="All players select Ready before the host starts.";p.rows.push_back(std::move(start));
   if(info.port||info.relayed)command("disconnect","LEAVE LOBBY",[this]{network->disconnect();menu->notice("LOBBY CLOSED");});
   command("leaderboard","GLOBAL LEADERBOARD",[this]{if(!relay_endpoint.empty())network->refresh_leaderboard(relay_endpoint);menu->navigate("leaderboard");});
   p.rows.push_back(action("advanced","ADVANCED",[this]{menu->navigate("online_advanced");}));
  }else if(id=="direct_rooms"){
   p.title="JOIN LOBBY";p.description=network->direct_search_status();
   const auto rooms=network->direct_lobbies();
   constexpr unsigned count=6;
   const unsigned pages=std::max(1u,unsigned((rooms.size()+count-1)/count));
   lobby_page=std::min(lobby_page,pages-1);
   for(unsigned i=lobby_page*count;i<std::min<unsigned>(rooms.size(),(lobby_page+1)*count);++i){
    const auto room=rooms[i];
    auto entry=action("direct_"+room.id,room.name,[this,room]{
     try{network->join_direct_lobby(room.id);menu->back();}
     catch(const std::exception& e){menu->notice(e.what());}
    });
    entry.value=[room]{return room.origin+"  "+std::to_string(room.players)+"/4";};
    p.rows.push_back(std::move(entry));
   }
   if(rooms.empty())p.rows.push_back(label("empty","LOBBIES","NONE FOUND"));
   p.rows.push_back(action("refresh","REFRESH",[this]{network->refresh_direct();}));
   if(pages>1){
    p.rows.push_back(action("previous","PREVIOUS PAGE",[this,pages]{lobby_page=(lobby_page+pages-1)%pages;}));
    p.rows.push_back(action("next","NEXT PAGE",[this,pages]{lobby_page=(lobby_page+1)%pages;}));
   }
  }else if(id=="online_rooms"){
   p.title="JOIN A LOBBY";const auto error=network->lobby_error();
   p.description=network->refreshing_lobbies()?"SEARCHING LOBBIES...":error.empty()?"SELECT YOUR FRIEND'S LOBBY AND PRESS ENTER / A":error;
   p.rows.push_back(action("refresh","REFRESH LOBBIES",[this]{try{network->refresh_lobbies(relay_endpoint);}catch(const std::exception& e){menu->notice(e.what());}}));
   const auto rooms=network->lobbies();constexpr unsigned count=20;const unsigned pages=std::max(1u,unsigned((rooms.size()+count-1)/count));lobby_page=std::min(lobby_page,pages-1);
   for(unsigned i=lobby_page*count;i<std::min<unsigned>(rooms.size(),(lobby_page+1)*count);++i){const auto room=rooms[i];
    auto r=action("room_"+room.id,"JOIN "+room.name,[this,room]{try{network->join_lobby(relay_endpoint,room.id);menu->back();menu->notice("CONNECTING TO YOUR FRIEND");}catch(const std::exception& e){menu->notice(e.what());}});
    r.enabled=[room]{return room.can_join;};r.help=room.playing?"RACE IN PROGRESS":room.can_join?std::to_string(room.players)+" / 4 CABINETS":"LOBBY FULL";p.rows.push_back(std::move(r));}
   if(rooms.empty())p.rows.push_back(label("empty","LOBBIES",network->refreshing_lobbies()?"SEARCHING...":"NONE FOUND"));
   if(pages>1){p.rows.push_back(action("previous","PREVIOUS PAGE",[this,pages]{lobby_page=(lobby_page+pages-1)%pages;}));p.rows.push_back(action("next","NEXT PAGE",[this,pages]{lobby_page=(lobby_page+1)%pages;}));}
  }else if(id=="leaderboard"){
   p.title="GLOBAL LEADERBOARD";p.description=relay_endpoint.empty()?"PUBLIC STANDINGS ARE UNAVAILABLE":network->leaderboard_status();
   if(!relay_endpoint.empty())p.rows.push_back(action("refresh","REFRESH",[this]{try{network->refresh_leaderboard(relay_endpoint);}catch(const std::exception& e){menu->notice(e.what());}}));
   p.rows.push_back(action("recent","RECENT RACE RESULTS",[this]{menu->navigate("recent_races");}));
   const auto board=network->standings();
   for(std::size_t i=0;i<board.size();++i){
    const auto& entry=board[i];
    p.rows.push_back(label("rank_"+std::to_string(i),std::to_string(i+1)+"  "+entry.name,
     std::to_string(entry.points)+" PTS  "+std::to_string(entry.wins)+" WINS"));
   }
  }else if(id=="recent_races"){
   p.title="RECENT RACE RESULTS";p.description="LATEST LINKED RACES";
   const auto recent=network->recent_results();
   for(std::size_t i=0;i<recent.size();++i){
    const auto& race=recent[i];
    p.rows.push_back(label("race_"+std::to_string(i),"RACE "+std::to_string(i+1),race.order.front().name+" WINS"));
    for(std::size_t j=0;j<race.order.size();++j){
     const auto& driver=race.order[j];
     std::string time="DNF";
     if(driver.time){
      const auto two=[](unsigned n){return (n<10?"0":"")+std::to_string(n);};
      time=std::to_string(driver.time/6000)+":"+two(driver.time/100%60)+"."+two(driver.time%100);
     }
     p.rows.push_back(label("finish_"+std::to_string(i)+"_"+std::to_string(j),std::to_string(j+1)+"  "+driver.name,time));
    }
   }
   if(recent.empty())p.rows.push_back(label("empty","RESULTS","NO RACES RECORDED"));
  }else if(id=="online_advanced"){
   p.title="ADVANCED ONLINE SETTINGS";p.description="PUBLIC LOBBY AND RANKED PLAY SETTINGS";
   Row server;server.id="server";server.label="OPTIONAL PUBLIC SERVER";server.kind=Kind::Text;server.max_length=255;server.value=[this]{return relay_endpoint;};server.commit=[this](std::string_view v){if(!rhk::net::valid_service_origin(v))return std::string("Use an HTTPS server address");relay_endpoint=v;std::filesystem::create_directories(prefs);std::ofstream f(prefs/"online.ini",std::ios::trunc);f<<relay_endpoint<<'\n';return f?std::string{}:std::string("Cannot save lobby server");};p.rows.push_back(std::move(server));
   auto text=[&](const char* id,const char* name,std::string& field,unsigned max,bool sensitive=false){Row r;r.id=id;r.label=name;r.kind=Kind::Text;r.max_length=max;r.sensitive=sensitive;r.value=[&field]{return field;};r.commit=[&field](std::string_view value){field=value;return std::string{};};p.rows.push_back(std::move(r));};
   Row player;player.id="player_name";player.label="PLAYER NAME";player.kind=Kind::Text;player.max_length=16;
   player.value=[this]{return network->player_name();};
   player.commit=[this](std::string_view name){try{network->set_player_name(std::string(name));return std::string{};}catch(const std::exception& e){return std::string(e.what());}};
   p.rows.push_back(std::move(player));
   text("name","LOBBY NAME",relay_name,24);text("endpoint","MANUAL HOST IPV4:PORT",link_endpoint,21);text("key","MANUAL PRIVATE KEY",link_invitation,101,true);
   auto command=[&](const char* id,const char* name,std::function<void()> work){p.rows.push_back(action(id,name,[this,work=std::move(work)]{try{work();}catch(const std::exception& e){menu->notice(e.what());}}));};
   const auto join=[this](std::string_view value){
    const auto first=value.find_first_not_of(" \r\n\t"),last=value.find_last_not_of(" \r\n\t");
    if(first==std::string_view::npos)throw std::runtime_error("Enter a lobby code or invite");
    const std::string invite(value.substr(first,last-first+1));
    if(invite.size()==8&&!relay_endpoint.empty())network->join_code(relay_endpoint,invite);else network->join_invite(invite);
    menu->notice("JOINING LOBBY");
   };
   command("private","HOST PRIVATE LOBBY",[this]{network->host_friends();});
   p.rows.push_back(make_online_invite_row([]{return std::string{};},[join](std::string_view v){try{join(v);return std::string{};}catch(const std::exception& e){return std::string(e.what());}}));
   command("paste","JOIN FRIEND",[join]{char* text=SDL_GetClipboardText();if(!text)throw std::runtime_error(SDL_GetError());const std::string invite=text;SDL_free(text);join(invite);});
   if(network->info().hosting)command("copy","COPY INVITE",[this]{auto invite=network->share_invite();if(invite.empty())throw std::runtime_error("Wait for the lobby to open");checked(SDL_SetClipboardText(invite.c_str()));menu->notice("INVITE COPIED");});
   command("host","HOST MANUAL DIRECT",[this]{network->host_direct();link_endpoint=network->info().endpoint;menu->notice("MANUAL INTERNET HOSTING REQUIRES A FORWARDED UDP PORT");});
   command("join","JOIN MANUAL DIRECT",[this]{network->join_direct(link_endpoint,link_invitation);});
   if(!relay_endpoint.empty()){
    command("relay","HOST RANKED LOBBY",[this]{network->host_internet(relay_endpoint,relay_name);});
    command("ranked","JOIN RANKED LOBBY",[this]{network->refresh_lobbies(relay_endpoint);lobby_page=0;menu->navigate("online_rooms");});
   }
  }else if(id=="video"){
   p.title="VIDEO";p.description="HOME OPENS MENU  /  F11 TOGGLES FULLSCREEN";
   auto mode=action("resolution","INTERNAL RESOLUTION",[this]{set_resolution(resolution==InternalResolution::HD720?InternalResolution::FullHD1080:InternalResolution::HD720);});
   mode.kind=Kind::Choice;mode.value=[this]{return resolution==InternalResolution::HD720?"1280 X 720":"1920 X 1080";};
   mode.adjust=[this](int direction){set_resolution(direction<0?InternalResolution::HD720:InternalResolution::FullHD1080);};
   mode.enabled=[this]{return bool(resolution_handler);};mode.help="Window and fullscreen size can be larger.";
   p.rows={std::move(mode)};
   auto toggle=[&](const char* id,const char* name,bool HostVideoOptions::*member,void(State::*setter)(bool),const char* help){
    auto r=action(id,name,[this,member,setter]{(this->*setter)(!(video.*member));});r.kind=Kind::Toggle;r.value=[this,member]{return video.*member?"ON":"OFF";};r.adjust=[this,setter](int d){(this->*setter)(d>0);};r.help=help;p.rows.push_back(std::move(r));
   };
   toggle("crt","CRT FILTER",&HostVideoOptions::crt,&State::set_crt,"Scanlines and RGB mask on the game image.");p.rows.back().enabled=[this]{return bool(crt_handler);};
   toggle("bilinear","BILINEAR FILTER",&HostVideoOptions::bilinear,&State::set_bilinear,"Smooth scaling to larger window sizes.");
   toggle("vsync","VSYNC",&HostVideoOptions::vsync,&State::set_vsync,"Synchronize presentation to the display.");
   auto r=action("fullscreen","FULLSCREEN",[this]{set_fullscreen(!fullscreen);});r.kind=Kind::Toggle;r.value=[this]{return fullscreen?"ON":"OFF";};r.adjust=[this](int d){set_fullscreen(d>0);};p.rows.push_back(r);
   p.rows.push_back(label("aspect","PLAYFIELD","16:9"));p.rows.push_back(label("freeplay","FREEPLAY",operator_freeplay?"ON":"OFF"));
  }else if(id=="audio"){
   p.title="AUDIO";auto r=action("mute","MUTE",[this]{muted=!muted;pcm.clear();if(stream)SDL_ClearAudioStream(stream);});r.kind=Kind::Toggle;r.value=[this]{return muted?"ON":"OFF";};p.rows.push_back(r);
  }else if(id=="controls"){
   p.title="CONTROLS";p.description=input->device_name(0);
   p.rows={action("keyboard","KEYBOARD",[this]{keyboard_remap=true;menu->navigate("remap");}),action("gamepad","GAMEPAD",[this]{keyboard_remap=false;menu->navigate("remap");}),action("steering","STEERING / WHEEL",[this]{menu->navigate("steering");}),action("defaults","RESTORE DEFAULT BINDINGS",[this]{input->reset();save_input();})};
   auto selected=action("selected_gamepad","GAMEPAD DEVICE",[this]{cycle_device();});selected.kind=Kind::Choice;selected.value=[this]{return input->device_name(0);};selected.adjust=[this](int){cycle_device();};p.rows.push_back(std::move(selected));
  }else if(id=="steering"){
   p.title="STEERING / WHEEL";p.description="AUTO PREFERS A CONNECTED GAMEPAD. SELECT WHEEL EXPLICITLY WHEN BOTH ARE CONNECTED.";
   auto mode=action("source","STEERING SOURCE",[this]{steering->mode=SteeringInput::Mode((int(steering->mode)+1)%3);save_steering();});mode.kind=Kind::Choice;mode.value=[this]{return steering->mode==SteeringInput::Mode::Auto?"AUTO / GAMEPAD FIRST":steering->mode==SteeringInput::Mode::Gamepad?"GAMEPAD":"WHEEL";};mode.adjust=[this](int d){steering->mode=SteeringInput::Mode((int(steering->mode)+d+3)%3);save_steering();};p.rows.push_back(std::move(mode));
   p.rows.push_back(action("gamepad_curve","GAMEPAD SENSITIVITY",[this]{menu->navigate("steering_gamepad");}));
   p.rows.push_back(action("wheel_curve","WHEEL SENSITIVITY / CALIBRATION",[this]{menu->navigate("steering_wheel");}));
   p.rows.push_back(label("wheel_name","WHEEL",steering->device_name()));
   auto source=label("active_source","ACTIVE STEERING","");source.value=[this]{return steering->mode==SteeringInput::Mode::Wheel?(steering->connected()?steering->device_name():"WHEEL DISCONNECTED / NEUTRAL"):steering->active(input->device(0)!=nullptr)?steering->device_name():input->device_name(0);};p.rows.push_back(std::move(source));
   p.rows.push_back(action("reset","RESET STEERING SETTINGS",[this]{steering->gamepad=SteeringProfile{};steering->wheel=SteeringProfile{};steering->wheel.deadzone=50;steering->centering_strength=35;steering->mode=SteeringInput::Mode::Auto;save_steering();}));
  }else if(id=="steering_gamepad"||id=="steering_wheel"){
   const bool is_wheel=id=="steering_wheel";auto* profile=is_wheel?&steering->wheel:&steering->gamepad;
   p.title=is_wheel?"WHEEL STEERING":"GAMEPAD STEERING";p.description=is_wheel?"CENTRE WHEEL, CAPTURE CENTRE, THEN CAPTURE EACH FULL END STOP":"ADJUST CENTRE RESPONSE WITHOUT LOSING FULL STEERING RANGE";
   auto slider=[&](const char* id,const char* name,int SteeringProfile::*member,int low,int high,int step,bool percent){
    auto r=action(id,name,[]{});r.kind=Kind::Slider;r.value=[profile,member,percent]{const int v=profile->*member;return percent?std::to_string(v)+"%":std::to_string(v/100)+"."+(v%100<10?"0":"")+std::to_string(v%100)+"%";};
    auto set=[this,profile,member,low,high](int value){profile->*member=std::clamp(value,low,high);save_steering();};
    r.adjust=[set,profile,member,step](int d){set(profile->*member+d*step);};r.fraction=[profile,member,low,high]{return float(profile->*member-low)/float(high-low);};r.set_fraction=[set,low,high,step](float value){if(std::isfinite(value))set(low+int(std::lround(std::clamp(value,0.f,1.f)*(high-low)/step))*step);};p.rows.push_back(std::move(r));};
   slider("sensitivity","SENSITIVITY",&SteeringProfile::sensitivity,25,400,1,true);
   slider("deadzone","CENTRE DEADZONE",&SteeringProfile::deadzone,0,2500,25,false);
   auto invert=action("invert","INVERT STEERING",[this,profile]{profile->inverted=!profile->inverted;save_steering();});invert.kind=Kind::Toggle;invert.value=[profile]{return profile->inverted?"ON":"OFF";};p.rows.push_back(std::move(invert));
   auto raw=[this,is_wheel]{if(is_wheel)return steering->raw();auto* pad=input->device(0);if(!pad)return 0;const auto binding=input->binding(0,0);const unsigned axis=binding.kind==PadKind::Direction?(binding.code<2?SDL_GAMEPAD_AXIS_LEFTY:SDL_GAMEPAD_AXIS_LEFTX):binding.kind==PadKind::AxisNegative||binding.kind==PadKind::AxisPositive?binding.code:SDL_GAMEPAD_AXIS_LEFTX;return int(SDL_GetGamepadAxis(pad,SDL_GamepadAxis(axis)));};
   auto preview=label("preview","RAW / GAME PREVIEW","");preview.value=[raw,profile]{return std::to_string(raw())+" / "+std::to_string(steering_map(raw(),*profile));};p.rows.push_back(std::move(preview));
   auto capture=[&](const char* id,const char* label,int position){auto r=action(id,label,[this,profile,raw,position]{try{SteeringInput::calibrate(*profile,position,raw());save_steering();menu->notice("CALIBRATION SAVED");}catch(const std::exception& e){menu->notice(e.what());}});r.enabled=[this,is_wheel]{return is_wheel?steering->connected():input->device(0)!=nullptr;};p.rows.push_back(std::move(r));};
   capture("center","CAPTURE CENTRE",1);
   if(is_wheel){
    auto spring=action("centering","CENTERING STRENGTH",[]{});spring.kind=Kind::Slider;spring.value=[this]{return std::to_string(steering->centering_strength)+"%";};spring.adjust=[this](int d){steering->centering_strength=std::clamp(steering->centering_strength+d,0,100);save_steering();};spring.fraction=[this]{return steering->centering_strength/100.f;};spring.set_fraction=[this](float v){if(std::isfinite(v)){steering->centering_strength=int(std::lround(std::clamp(v,0.f,1.f)*100));save_steering();}};p.rows.push_back(std::move(spring));
    auto feedback=label("feedback","FORCE FEEDBACK","");feedback.value=[this]{return steering->centering.status();};p.rows.push_back(std::move(feedback));
    capture("left","CAPTURE FULL LEFT",0);capture("right","CAPTURE FULL RIGHT",2);
    auto device=action("device","WHEEL DEVICE",[this]{cycle_wheel();});device.kind=Kind::Choice;device.value=[this]{return steering->device_name();};device.adjust=[this](int){cycle_wheel();};p.rows.push_back(std::move(device));
    auto axis=action("axis","STEERING AXIS",[this]{steering->change_axis(1);save_steering();});axis.kind=Kind::Choice;axis.value=[this]{return steering->axes()?std::to_string(steering->axis+1):"NO WHEEL";};axis.adjust=[this](int d){steering->change_axis(d);save_steering();};p.rows.push_back(std::move(axis));
    auto pedal=[&](const char* id,const char* name,int SteeringInput::*member){auto r=action(id,name,[]{});r.kind=Kind::Choice;r.value=[this,member]{int a=steering.get()->*member;return a<0?"GAMEPAD / KEYBOARD":"AXIS "+std::to_string(a+1);};r.adjust=[this,member](int d){const int n=steering->axes();if(!n)return;auto& a=steering.get()->*member;a=(a+1+d+n+1)%(n+1)-1;save_steering();};r.activate=[adjust=r.adjust]{adjust(1);};p.rows.push_back(std::move(r));};
    pedal("gas","WHEEL ACCELERATOR",&SteeringInput::gas_axis);pedal("brake","WHEEL BRAKE",&SteeringInput::brake_axis);
    auto invert_pedal=[&](const char* id,const char* name,bool SteeringInput::*member){auto r=action(id,name,[this,member]{steering.get()->*member=!(steering.get()->*member);save_steering();});r.kind=Kind::Toggle;r.value=[this,member]{return steering.get()->*member?"ON":"OFF";};p.rows.push_back(std::move(r));};invert_pedal("gas_reverse","INVERT ACCELERATOR",&SteeringInput::gas_invert);invert_pedal("brake_reverse","INVERT BRAKE",&SteeringInput::brake_invert);
   }
   p.rows.push_back(action("calibration_reset","RESET CALIBRATION",[this,profile]{profile->minimum=-32768;profile->center=0;profile->maximum=32767;profile->inverted=false;save_steering();}));
  }else if(id=="remap"){
   p.title=keyboard_remap?"KEYBOARD":"GAMEPAD";p.description="SELECT AN ACTION, RELEASE INPUTS, THEN PRESS ITS NEW INPUT";
   for(unsigned i=0;i<input->count();++i){auto r=action("bind"+std::to_string(i),input->action(i).name,[this,i]{input->capture(keyboard_remap?Capture::Keyboard:Capture::Gamepad,0,i);menu->notice(input->notice());});r.value=[this,i]{return keyboard_remap?std::string(SDL_GetScancodeName(input->key(0,i))):input->label(input->binding(0,i));};p.rows.push_back(r);}
   if(!keyboard_remap){auto r=action("device","CONTROLLER",[this]{cycle_device();});r.kind=Kind::Choice;r.value=[this]{return input->device_name(0);};r.adjust=[this](int){cycle_device();};p.rows.push_back(r);}
  }else throw std::runtime_error("Unknown host menu page");
  return p;
 }
 void cycle_wheel(){const auto devices=steering->devices();if(devices.empty()){menu->notice("CONNECT YOUR WHEEL FIRST");return;}auto found=std::find_if(devices.begin(),devices.end(),[this](const Device&d){return d.id==steering->device_id();});const auto id=found==devices.end()||++found==devices.end()?devices.front().id:found->id;steering->select(id);save_steering();}
 void cycle_device(){auto devices=input->devices();if(devices.empty())return;auto* current=input->device(0);auto id=current?SDL_GetGamepadID(current):0;auto found=std::find_if(devices.begin(),devices.end(),[&](const Device& d){return d.id==id;});input->select_device(0,found==devices.end()||++found==devices.end()?devices[0].id:found->id);}
 void pump_network(){
  if(network->service_lobby(diagnostic::milliseconds())){link_restart=true;running=false;}
 }
 void poll(){
  network->browse_direct(menu->is_open()&&menu->page()=="direct_rooms");
  pump_network();
  const auto now=SDL_GetTicksNS();const double dt=std::clamp(double(now-last_time)/1e9,0.,.1);last_time=now;
  SDL_Event e;while(SDL_PollEvent(&e)){
   if(e.type==SDL_EVENT_QUIT){running=false;continue;}
   if(e.type==SDL_EVENT_WINDOW_FOCUS_LOST)focused=false;
   if(e.type==SDL_EVENT_WINDOW_FOCUS_GAINED){focused=true;steering->refresh_centering();}
   if(e.type==SDL_EVENT_JOYSTICK_ADDED||e.type==SDL_EVENT_JOYSTICK_REMOVED){steering->refresh();write_steering_devices();}
   const auto result=input->event(e);
   if(result==rhk::ui::InputEvent::Changed){save_input();menu->notice("BINDING SAVED");continue;}
   if(result==rhk::ui::InputEvent::Capturing||result==rhk::ui::InputEvent::Cancelled)continue;
   if(e.type==SDL_EVENT_KEY_DOWN&&e.key.scancode==SDL_SCANCODE_F2&&!e.key.repeat){menu->close();service_navigation.request(SDL_GetTicksNS());if(startup_loading)deferred_service_request=true;else service_pulse_until=SDL_GetTicksNS()+100000000;continue;}
   if(e.type==SDL_EVENT_KEY_DOWN&&e.key.scancode==SDL_SCANCODE_F11&&!e.key.repeat){set_fullscreen(!fullscreen);continue;}
   overlay->event(e,*menu);
  }
  if(steering_dirty&&now>=steering_change_time&&now-steering_change_time>250000000){try{steering->save(prefs/"steering.ini");write_steering_devices();steering_dirty=false;}catch(const std::exception& e){steering_dirty=false;menu->notice(e.what());}}
  steering->sync_centering(focused);
  if(menu->is_open())digital_steering.reset(startup_cycles);
  overlay->update(dt,*menu);
 }
 int strength(unsigned action, bool* digital=nullptr)const{
  if(digital)*digital=false;
  auto pressed=[&](bool down){if(digital)*digital=down;return down?32767:0;};
  int count=0;const bool* keyboard=SDL_GetKeyboardState(&count);const auto key=input->key(0,action);
  if(key>0&&key<count&&keyboard[key])return pressed(true);
  auto* pad=input->device(0);if(!pad)return 0;const auto b=input->binding(0,action);
  auto axis=[&](unsigned code,bool negative){const int raw=SDL_GetGamepadAxis(pad,SDL_GamepadAxis(code));if(action<2){const int value=steering_amplitude(raw,steering->gamepad);return std::max(0,negative?-value:value);}const int value=negative?-raw:raw;const int dz=input->deadzone();const int normalized=value>dz?std::clamp((value-dz)*32767/(32767-dz),0,32767):0;return normalized;};
  switch(b.kind){
   case PadKind::Button:return pressed(SDL_GetGamepadButton(pad,SDL_GamepadButton(b.code)));
   case PadKind::AxisPositive:return axis(b.code,false);
   case PadKind::AxisNegative:return axis(b.code,true);
   case PadKind::Direction:{constexpr unsigned buttons[]{SDL_GAMEPAD_BUTTON_DPAD_UP,SDL_GAMEPAD_BUTTON_DPAD_DOWN,SDL_GAMEPAD_BUTTON_DPAD_LEFT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT};return SDL_GetGamepadButton(pad,SDL_GamepadButton(buttons[b.code]))?pressed(true):axis(b.code<2?SDL_GAMEPAD_AXIS_LEFTY:SDL_GAMEPAD_AXIS_LEFTX,b.code==0||b.code==2);}
   case PadKind::None:return 0;
  }return 0;
 }
 HostCabinetInput controls(){
  ++stats.control_snapshots;
  HostCabinetInput out;
  if(!focused||menu->is_open()||input->capturing()){
   digital_steering.reset(startup_cycles);
   return out;
  }
  const bool has_pad=input->device(0)!=nullptr;
  bool left_digital=false,right_digital=false;
  const int left=strength(0,&left_digital);
  const int right=strength(1,&right_digital);
  const int ramp=digital_steering.update(int(right_digital)-int(left_digital),startup_cycles);
  const int analog=(right_digital?0:right)-(left_digital?0:left);
  const int wheel=std::clamp(analog+ramp,-32767,32767);
  out.wheel=diagnostic?steering_pin(wheel):steering->resolve(wheel,has_pad);
  out.gas=uint8_t(strength(2)*255/32767);out.brake=uint8_t(strength(3)*255/32767);
  if(!diagnostic&&steering->active(input->device(0)!=nullptr)){const int gas=steering->pedal(steering->gas_axis,steering->gas_invert),brake=steering->pedal(steering->brake_axis,steering->brake_invert);if(gas>=0)out.gas=gas;if(brake>=0)out.brake=brake;}
  int key_count=0;const auto* keys=SDL_GetKeyboardState(&key_count);
  auto held=[&](SDL_Scancode key){return int(key)<key_count&&keys[key];};
  auto* pad=input->device(0);auto button=[&](SDL_GamepadButton b){return pad&&SDL_GetGamepadButton(pad,b);};
  const bool service=service_navigation.active&&!startup_loading;
  const bool choose=service&&(held(SDL_SCANCODE_RETURN)||held(SDL_SCANCODE_KP_ENTER)||button(SDL_GAMEPAD_BUTTON_SOUTH));
  const bool down=held(SDL_SCANCODE_F3)||(service&&(held(SDL_SCANCODE_DOWN)||button(SDL_GAMEPAD_BUTTON_DPAD_DOWN)));
  const bool up=held(SDL_SCANCODE_F4)||(service&&(held(SDL_SCANCODE_UP)||button(SDL_GAMEPAD_BUTTON_DPAD_UP)));
  const bool back=held(SDL_SCANCODE_F5)||(service&&(held(SDL_SCANCODE_ESCAPE)||button(SDL_GAMEPAD_BUTTON_EAST)));
  out.system=service_system_pins(out.system,!startup_loading&&(held(SDL_SCANCODE_F2)||SDL_GetTicksNS()<service_pulse_until||choose),down,up,back);
  if(service){digital_steering.reset(startup_cycles);out.wheel=128;out.gas=out.brake=0;}else if(strength(4))out.system&=~uint16_t(4);
  for(unsigned i=5;i<13;++i)if(strength(i))out.buttons&=~uint16_t(1u<<(i-1));
  return out;
 }
 void write_steering_devices(){
  std::ofstream f(prefs/"steering_devices.json",std::ios::trunc);if(!f)return;
  f<<"{\"build_id\":"<<rhk::json_quote(cruisn_build_id)<<",\"gamepad\":"<<rhk::json_quote(input->device_name(0))<<",\"wheel\":"<<rhk::json_quote(steering->device_name())<<",\"wheel_axis\":"<<steering->axis<<",\"haptic_features\":"<<steering->centering.capabilities()<<",\"centering_status\":"<<rhk::json_quote(steering->centering.status())<<",\"mode\":"<<int(steering->mode)<<"}\n";
 }
 void trace_steering(const HostCabinetInput& actual){
  const auto now=SDL_GetTicksNS();if(!steering_trace||now-last_steering_trace<100000000)return;last_steering_trace=now;
  const auto* pad=input->device(0);steering_trace<<now/1000000<<','<<int(steering->mode)<<','<<(pad?SDL_GetGamepadID(const_cast<SDL_Gamepad*>(pad)):0)<<','<<steering->device_id()<<','<<unsigned(steering_pin(strength(1)-strength(0)))<<','<<steering->raw()<<','<<unsigned(actual.wheel)<<','<<steering->wheel.center<<','<<steering->gamepad.center<<','<<steering->gamepad.sensitivity<<','<<steering->wheel.sensitivity<<','<<focused<<','<<menu->is_open()<<','<<steering->centering.status()<<','<<steering->centering.commanded_level()<<'\n';
  static constexpr uint64_t second=1000000000;if(now/second!=(now-100000000)/second)steering_trace.flush();
 }
 void inject(HostCabinetInput pins){
  if(!diagnostic)throw std::runtime_error("Virtual control replay requires diagnostic mode");
  if((pins.system|4)!=0xffff||(pins.buttons|0x0ff0)!=0xffff)throw std::runtime_error("Virtual replay supports driving inputs only");
  if(!virtual_joystick){
   SDL_VirtualJoystickDesc desc{};SDL_INIT_INTERFACE(&desc);desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
   desc.name="Cruisn replay controller";desc.naxes=SDL_GAMEPAD_AXIS_COUNT;desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
   desc.axis_mask=(1u<<SDL_GAMEPAD_AXIS_COUNT)-1;desc.button_mask=(1u<<SDL_GAMEPAD_BUTTON_COUNT)-1;
   virtual_id=SDL_AttachVirtualJoystick(&desc);if(!virtual_id)throw std::runtime_error(SDL_GetError());
   virtual_joystick=SDL_OpenJoystick(virtual_id);if(!virtual_joystick)throw std::runtime_error(SDL_GetError());
   // Open the mapped gamepad with released triggers before the first replay
   // value; SDL establishes each new trigger's initial zero at attachment.
   checked(SDL_SetJoystickVirtualAxis(virtual_joystick,SDL_GAMEPAD_AXIS_LEFT_TRIGGER,-32768));
   checked(SDL_SetJoystickVirtualAxis(virtual_joystick,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,-32768));
   SDL_UpdateJoysticks();poll();
  }
  const int dz=input->deadzone();
  auto encoded=[&](int value,int maximum){if(!value)return 0;const int strength=(value*32767+maximum-1)/maximum;return dz+(strength*(32767-dz)+32766)/32767;};
  const int steering_raw=steering_raw_for_pin(pins.wheel,steering->gamepad);
  checked(SDL_SetJoystickVirtualAxis(virtual_joystick,SDL_GAMEPAD_AXIS_LEFTX,Sint16(steering_raw)));
  auto pedal=[&](unsigned axis,int value){const int target=encoded(value,255);const int raw=(target*65535+32766)/32767-32768;checked(SDL_SetJoystickVirtualAxis(virtual_joystick,int(axis),Sint16(raw)));};
  pedal(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,pins.gas);pedal(SDL_GAMEPAD_AXIS_LEFT_TRIGGER,pins.brake);
  checked(SDL_SetJoystickVirtualButton(virtual_joystick,SDL_GAMEPAD_BUTTON_START,!(pins.system&4)));
  constexpr SDL_GamepadButton buttons[]{SDL_GAMEPAD_BUTTON_SOUTH,SDL_GAMEPAD_BUTTON_EAST,SDL_GAMEPAD_BUTTON_WEST,SDL_GAMEPAD_BUTTON_NORTH,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,SDL_GAMEPAD_BUTTON_LEFT_STICK,SDL_GAMEPAD_BUTTON_RIGHT_STICK};
  for(unsigned i=0;i<8;++i)checked(SDL_SetJoystickVirtualButton(virtual_joystick,buttons[i],!(pins.buttons&(1u<<(i+4)))));
  SDL_UpdateJoysticks();poll();
  const auto actual=controls();
  if(actual.system!=pins.system||actual.buttons!=pins.buttons||actual.wheel!=pins.wheel||actual.gas!=pins.gas||actual.brake!=pins.brake){
   std::ostringstream error;error<<"SDL virtual pin mismatch: expected "<<pins.system<<','<<pins.buttons<<','<<unsigned(pins.wheel)<<','<<unsigned(pins.gas)<<','<<unsigned(pins.brake)
    <<" actual "<<actual.system<<','<<actual.buttons<<','<<unsigned(actual.wheel)<<','<<unsigned(actual.gas)<<','<<unsigned(actual.brake);
   throw std::runtime_error(error.str());
  }
 }
 void draw(){
  int w=0,h=0;checked(SDL_GetRenderOutputSize(renderer,&w,&h));
  checked(SDL_SetRenderDrawColor(renderer,0,0,0,255));checked(SDL_RenderClear(renderer));
  if(startup_loading){
   checked(SDL_SetRenderDrawColor(renderer,12,14,26,255));checked(SDL_RenderFillRect(renderer,nullptr));
   constexpr std::string_view loading_text="NOW LOADING...";
   const float text_scale=std::max(2.f,std::floor(h/240.f)),gap=h*.035f;
   const float logo_scale=std::min(w*.48f/brand_width,h*.5f/brand_height);
   const float bar_height=std::max(10.f,h*.018f),bar_gap=h*.025f;
   const float lw=brand_width*logo_scale,lh=brand_height*logo_scale,top=(h-lh-gap-8*text_scale-bar_gap-bar_height)/2;
   const SDL_FRect logo{(w-lw)/2,top,lw,lh};checked(SDL_RenderTexture(renderer,brand_logo,nullptr,&logo));
   checked(SDL_SetRenderScale(renderer,text_scale,text_scale));checked(SDL_SetRenderDrawColor(renderer,150,170,220,255));
   checked(SDL_RenderDebugText(renderer,(w/text_scale-float(loading_text.size()*8))/2,(top+lh+gap)/text_scale,loading_text.data()));checked(SDL_SetRenderScale(renderer,1,1));
   const SDL_FRect track{w*.31f,top+lh+gap+8*text_scale+bar_gap,w*.38f,bar_height};
   loading_bar(renderer,track,double(startup_cycles)/NativePcStartup::expected_ready_cycles);
  }else if(have_frame){const auto viewport=rhk::fit_viewport(w,h,16,9);const auto size=internal_render_size(resolution);const SDL_FRect source{0,float(gpu_scanout_y),float(size.width),float(size.height)};checked(SDL_RenderTexture(renderer,texture,gpu_surface?&source:nullptr,&viewport));}
  overlay->draw(*menu);
 }
 void screenshot(const char* name){auto* surface=SDL_RenderReadPixels(renderer,nullptr);if(!surface)throw std::runtime_error(SDL_GetError());const bool ok=SDL_SaveBMP(surface,(captures/name).string().c_str());SDL_DestroySurface(surface);checked(ok);}
 void enable_performance_log(const std::filesystem::path& path){
  performance.close();performance.clear();
  std::filesystem::create_directories(path.parent_path());
  if(std::filesystem::exists(path)){
   const auto history=path.parent_path()/"performance_history";std::filesystem::create_directories(history);
   const auto stamp=std::chrono::system_clock::now().time_since_epoch().count();
   std::filesystem::copy_file(path,history/("performance_"+std::to_string(stamp)+".csv"),std::filesystem::copy_options::overwrite_existing);
   std::vector<std::filesystem::directory_entry> previous;for(const auto& e:std::filesystem::directory_iterator(history))if(e.is_regular_file()&&e.path().extension()==".csv")previous.push_back(e);
   std::sort(previous.begin(),previous.end(),[](const auto& a,const auto& b){return a.last_write_time()>b.last_write_time();});
   for(size_t i=8;i<previous.size();++i)std::filesystem::remove(previous[i].path());
  }
  performance.open(path,std::ios::trunc);
  if(performance)performance<<"build_id,wall_seconds,internal_width,internal_height,output_width,output_height,loading,paused_in_interval,simulation_speed,present_fps,gpu_image_present_fps,max_game_present_gap_ms,original_display_hz,audio_queued_ms,cpu_frame_uploads,renderer_flush_ms,gpu_sync_ms,draw_ms,present_api_ms,vsync,crt,bilinear,pacing_requested_ms,pacing_actual_ms,pacing_oversleep_ms,max_simulation_lag_ms,host_timeline_rebases,audio_queue_resets,audio_discarded_samples,audio_peak_queued_bytes,net_connected,net_linked_session,net_direct_path,net_peak_rtt_ms,net_packets_sent,net_packets_received,net_retransmitted,net_send_backpressure\n"<<std::flush;
  performance_start=performance_time=performance_cycles=performance_presents=performance_gpu_presents=previous_game_present_time=maximum_present_gap=0;performance_interval_paused=false;
 }
 void record_performance(PortableZeus& zeus,uint64_t cycles,uint64_t now){
  if(!performance)return;
  if(!startup_loading&&!menu->is_open()){
   if(previous_game_present_time)maximum_present_gap=std::max(maximum_present_gap,now-previous_game_present_time);
   previous_game_present_time=now;
  }else previous_game_present_time=0;
  performance_interval_paused|=menu->is_open()&&!startup_loading;
  if(!performance_time){performance_start=performance_time=now;performance_cycles=cycles;performance_presents=stats.presented_frames;performance_gpu_presents=stats.gpu_texture_presents;return;}
  if(now-performance_time<1000000000)return;
  const double elapsed=double(now-performance_time)/1e9;const auto size=internal_render_size(resolution);int w=0,h=0;
  checked(SDL_GetRenderOutputSize(renderer,&w,&h));
  const int queued=stream?SDL_GetAudioStreamQueued(stream):0;
  const double queued_ms=queued>0&&audio_rate?double(queued)*1000/(audio_rate*4):0;
  const auto link=network->info();
  performance<<cruisn_build_id<<','<<std::fixed<<std::setprecision(6)<<double(now-performance_start)/1e9<<','<<size.width<<','<<size.height<<','<<w<<','<<h<<','<<startup_loading<<','<<performance_interval_paused<<','
   <<double(cycles-performance_cycles)/30000000/elapsed<<','<<double(stats.presented_frames-performance_presents)/elapsed<<','<<double(stats.gpu_texture_presents-performance_gpu_presents)/elapsed<<','<<double(maximum_present_gap)/1e6<<','<<1e18/double(zeus.display.frame_period)<<','<<queued_ms<<','<<stats.cpu_texture_uploads<<','<<double(flush_ns)/1e6<<','<<double(sync_ns)/1e6<<','<<double(draw_ns)/1e6<<','<<double(present_ns)/1e6<<','<<video.vsync<<','<<video.crt<<','<<video.bilinear<<','<<double(pacing_requested_ns)/1e6<<','<<double(pacing_actual_ns)/1e6<<','<<double(pacing_oversleep_ns)/1e6<<','<<double(maximum_pacing_lag_ns)/1e6<<','<<host_timeline_rebases<<','<<audio_queue_resets<<','<<audio_discarded_samples<<','<<audio_peak_queued_bytes
   <<','<<link.connected<<','<<link.playing<<','<<link.direct_path<<','<<link.peer_rtt_ms<<','<<link.sent<<','<<link.received<<','<<link.retransmitted<<','<<link.send_backpressure<<'\n'<<std::flush;
  performance_time=now;performance_cycles=cycles;performance_presents=stats.presented_frames;performance_gpu_presents=stats.gpu_texture_presents;maximum_present_gap=0;performance_interval_paused=false;flush_ns=sync_ns=draw_ns=present_ns=0;
  pacing_requested_ns=pacing_actual_ns=pacing_oversleep_ns=maximum_pacing_lag_ns=0;
 }
 uint64_t verify_gpu_screenshot(){
  // Explicit diagnostic capture; production presentation never downloads or
  // uploads a CPU frame.
  struct Surface {SDL_Surface* value=nullptr;~Surface(){SDL_DestroySurface(value);}} captured,converted;
  captured.value=SDL_RenderReadPixels(renderer,nullptr);if(!captured.value)throw std::runtime_error(SDL_GetError());
  converted.value=SDL_ConvertSurface(captured.value,SDL_PIXELFORMAT_ARGB8888);if(!converted.value)throw std::runtime_error(SDL_GetError());
  const auto size=internal_render_size(resolution);const auto output_width=converted.value->w,output_height=converted.value->h;
  const auto viewport=rhk::fit_viewport(output_width,output_height,16,9);
  const auto expected=gpu_surface->read_image_for_verification();uint64_t hash=14695981039346656037ULL;
  for(int y=0;y<output_height;++y){const auto* row=reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(converted.value->pixels)+y*converted.value->pitch);
   for(int x=0;x<output_width;++x){uint32_t pixel=0;
    if(x>=viewport.x&&x<viewport.x+viewport.w&&y>=viewport.y&&y<viewport.y+viewport.h){
     const auto sx=std::min(size.width-1,uint32_t((double(x)+.5-viewport.x)*size.width/viewport.w));
     const auto sy=std::min(size.height-1,uint32_t((double(y)+.5-viewport.y)*size.height/viewport.h));
     pixel=expected[size_t(sy+gpu_scanout_y)*size.width+sx]&0xffffff;
    }
    if((row[x]&0xffffff)!=pixel&&x>=viewport.x&&x<viewport.x+viewport.w&&y>=viewport.y&&y<viewport.y+viewport.h){
     // Fractional nearest scaling can place a sample exactly between texel
     // centers. Normalized-coordinate interpolation may approach that boundary
     // from either side. Only these exact mathematical boundaries admit the
     // adjacent texel; integer scaling and all other samples remain bit-exact.
     const double fx=(double(x)+.5-viewport.x)*size.width/viewport.w,fy=(double(y)+.5-viewport.y)*size.height/viewport.h;
     const int ix=int(std::floor(fx)),iy=int(std::floor(fy));
     const bool tie_x=std::abs(fx-std::round(fx))<1e-7,tie_y=std::abs(fy-std::round(fy))<1e-7;
     bool permitted=false;
     for(int dy=0;dy<=(tie_y?1:0);++dy)for(int dx=0;dx<=(tie_x?1:0);++dx){
      const auto sx=uint32_t(std::clamp(ix-dx,0,int(size.width)-1)),sy=uint32_t(std::clamp(iy-dy,0,int(size.height)-1));
      if((expected[size_t(sy+gpu_scanout_y)*size.width+sx]&0xffffff)==(row[x]&0xffffff))permitted=true;
     }
     if(permitted){pixel=row[x]&0xffffff;++stats.verified_gpu_boundary_ties;}
    }
    if((row[x]&0xffffff)!=pixel){
     SDL_SaveBMP(converted.value,(captures/"Mismatch.bmp").string().c_str());
     std::ostringstream error;error<<"Scaled Vulkan pixel mismatch internal="<<size.width<<'x'<<size.height<<" output="<<output_width<<'x'<<output_height<<" x="<<x<<" y="<<y<<" expected="<<std::hex<<pixel<<" actual="<<(row[x]&0xffffff);throw std::runtime_error(error.str());
    }hash=(hash^pixel)*1099511628211ULL;
   }
  }
  checked(SDL_SaveBMP(converted.value,(captures/"Gameplay.bmp").string().c_str()));stats.verified_gpu_capture_pixels+=uint64_t(output_width)*output_height;return hash;
 }
 void present(const PresentationSurface* surface,PortableZeus& zeus,uint64_t cycles){
  diagnostic::Phase phase("vulkan-window-present",cycles);
  if(gpu_surface&&!startup_loading&&(!menu->is_open()||refresh_game_view||!have_frame)){
   // Flush SDL's queued texture sampling before submitting commands that can
   // overwrite that image on the same queue. GPU barriers handle the accesses.
   auto timing=SDL_GetTicksNS();checked(SDL_FlushRenderer(renderer));flush_ns+=SDL_GetTicksNS()-timing;timing=SDL_GetTicksNS();if(synchronize)synchronize();sync_ns+=SDL_GetTicksNS()-timing;import_gpu_image();
   const auto size=internal_render_size(resolution);const auto base=zeus.frame_addr_from_xy(0,0,false);gpu_scanout_y=gpu_surface->image_info().height==size.height?0:size.yedge(base/512);
   if(base%512||gpu_scanout_y+size.height>gpu_surface->image_info().height)throw GraphicsDependency("Invalid direct GPU scanout origin");
   have_frame=imported_image!=0;
   refresh_game_view=false;
  }else if(!gpu_surface&&surface&&!startup_loading){
   if(synchronize)synchronize();
   const auto base=zeus.frame_addr_from_xy(0,0,false);const auto y=PresentationSurface::yedge(base/512);
   if(base%512||y+1080>PresentationSurface::storage_rows)throw GraphicsDependency("Invalid host scanout origin");
   checked(SDL_UpdateTexture(texture,nullptr,surface->color.data()+size_t(y)*1920,1920*4));have_frame=true;
   ++stats.cpu_texture_uploads;
  }
  if(have_frame&&!startup_loading&&gpu_surface)++stats.gpu_texture_presents;
  auto timing=SDL_GetTicksNS();draw();draw_ns+=SDL_GetTicksNS()-timing;
  if(startup_loading&&!startup_captured&&!captures.empty()){
   std::filesystem::create_directories(captures);screenshot("Native_PC_Startup.bmp");startup_captured=true;
  }
  if(!startup_loading&&!captured&&!captures.empty()&&(surface||gpu_surface)&&double(cycles)/30000000>=capture_at){
   std::filesystem::create_directories(captures);
   uint64_t hash;if(gpu_surface)hash=verify_gpu_screenshot();else{screenshot("Gameplay.bmp");hash=surface->capture(zeus,captures/"Gameplay.ppm");}
   std::ofstream metadata(captures/"capture.json");
   int output_width=0,output_height=0;checked(SDL_GetRenderOutputSize(renderer,&output_width,&output_height));const auto size=internal_render_size(resolution);
   metadata<<"{\"guest_cycles\":"<<cycles<<",\"width\":"<<output_width<<",\"height\":"<<output_height<<",\"internal_width\":"<<size.width<<",\"internal_height\":"<<size.height<<",\"renderer\":"<<std::quoted(SDL_GetRendererName(renderer))<<",\"source_hash\":\""<<std::hex<<hash<<"\"}\n";
   if(!metadata)throw std::runtime_error("Host screenshot metadata write failed");
   menu->open(true);draw();screenshot("HostKit_Menu.bmp");menu->navigate("controls");draw();screenshot("HostKit_Controls.bmp");menu->navigate("video");draw();screenshot("HostKit_Video.bmp");menu->close(true);draw();captured=true;
  }
  timing=SDL_GetTicksNS();checked(SDL_RenderPresent(renderer));present_ns+=SDL_GetTicksNS()-timing;++stats.presented_frames;last_present=cycles;last_present_wall=SDL_GetTicksNS();have_presented=true;presented_native_epoch=zeus.display.epoch;
  record_performance(zeus,cycles,last_present_wall);
 }
 void service(const PresentationSurface* surface,PortableZeus& zeus,uint64_t cycles,std::function<void()> sync,bool guest_frame_loop){
  std::lock_guard lock(*queue_mutex);
  synchronize=std::move(sync);
  startup_cycles=cycles;
  {diagnostic::Phase phase("sdl-input-and-events",cycles);poll();}
  int key_count=0;const auto* keys=SDL_GetKeyboardState(&key_count);
  service_navigation.observe_game_loop(guest_frame_loop,key_count>SDL_SCANCODE_F2&&keys[SDL_SCANCODE_F2],SDL_GetTicksNS());
  const bool due=startup_loading?SDL_GetTicksNS()-last_present_wall>=16666667:native_host_timing::frame_due(zeus.display,presented_native_epoch);
  if(due||!have_presented)present(surface,zeus,cycles);
  if(menu->is_open()&&!startup_loading&&!network->info().playing){
   const auto begin=SDL_GetTicksNS();pcm.clear();if(stream)SDL_ClearAudioStream(stream);
   diagnostic::Phase phase("user-pause-menu");
   while(running&&menu->is_open()){const auto frame_start=SDL_GetTicksNS();diagnostic::game_updated=diagnostic::milliseconds();poll();present(surface,zeus,cycles);const auto now=SDL_GetTicksNS();if(now<frame_start+16666667)SDL_DelayNS(frame_start+16666667-now);}
   paused_time+=SDL_GetTicksNS()-begin;
  }
  // Native initialization runs as fast as the host permits. Gameplay uses
  // its original virtual clock and a fresh wall-time origin after ready.
  if(!diagnostic&&!startup_loading){
   const auto target=epoch+paused_time+native_host_timing::elapsed_ns(cycles-pacing_guest_epoch),now=SDL_GetTicksNS();
   const auto plan=host_av::pace(target,now);maximum_pacing_lag_ns=std::max(maximum_pacing_lag_ns,plan.late);
   // Resume real-time output after a host stall instead of racing through a
   // stale wall-time debt and building seconds of delayed audio.
   if(plan.rebase){epoch+=plan.rebase;++host_timeline_rebases;}
   if(plan.wait){
    diagnostic::Phase phase("frame-pacing",cycles);
    pacing_requested_ns+=plan.wait;
    SDL_DelayNS(plan.wait);
    const auto actual=SDL_GetTicksNS()-now;
    pacing_actual_ns+=actual;if(actual>plan.wait)pacing_oversleep_ns+=actual-plan.wait;
   }
  }
 }
 void set_startup_loading(bool loading,uint64_t cycles){
  if(startup_loading&&!loading){pcm.clear();if(stream)SDL_ClearAudioStream(stream);epoch=SDL_GetTicksNS();pacing_guest_epoch=cycles;paused_time=0;last_present=cycles;presented_native_epoch=~uint64_t(0);}
  startup_loading=loading;
  if(!loading&&deferred_service_request){deferred_service_request=false;service_pulse_until=SDL_GetTicksNS()+100000000;}
 }
 void audio(int16_t sample,unsigned rate){
  if(muted||startup_loading)return;
  if(rate!=audio_rate){
   if(stream){pcm.clear();checked(SDL_ClearAudioStream(stream));++audio_queue_resets;SDL_AudioSpec format{SDL_AUDIO_S16,2,int(rate)};checked(SDL_SetAudioStreamFormat(stream,&format,nullptr));}
   else {SDL_AudioSpec format{SDL_AUDIO_S16,2,int(rate)};stream=SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&format,nullptr,nullptr);if(!stream)throw std::runtime_error(SDL_GetError());checked(SDL_ResumeAudioStreamDevice(stream));}
   audio_rate=rate;
  }
  pcm.push_back(sample);
  if(pcm.size()>=1024){
   const int queued=SDL_GetAudioStreamQueued(stream);if(queued<0)throw std::runtime_error(SDL_GetError());
   audio_peak_queued_bytes=std::max(audio_peak_queued_bytes,uint64_t(queued));
   if(host_av::reset_audio_queue(uint64_t(queued),pcm.size()*2,audio_rate)){checked(SDL_ClearAudioStream(stream));++audio_queue_resets;audio_discarded_samples+=uint64_t(queued)/2;}
   checked(SDL_PutAudioStreamData(stream,pcm.data(),int(pcm.size()*2)));pcm.clear();
  }
 }
};

GameHost::GameHost(std::filesystem::path prefs,bool diagnostic,MainThreadExecutor* main,std::shared_ptr<CabinetLink> link):owner(main){on_main([&]{state=std::make_unique<State>(std::move(prefs),diagnostic,std::move(link));});}
std::filesystem::path GameHost::preferences_path(){
 if(const char* path=std::getenv("CRUISN_HOST_PREFS"))return std::filesystem::absolute(path);
 char* path=SDL_GetPrefPath("FanProjects","CruisnExoticaRecomp");if(!path)throw std::runtime_error(SDL_GetError());std::filesystem::path result(path);SDL_free(path);return result;
}
void GameHost::report_error(const char* message){SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Cruis'n Exotica PC Recomp",message,nullptr);}
void GameHost::set_operator_freeplay(bool enabled){on_main([&]{state->operator_freeplay=enabled;});}
GameHost::~GameHost(){try{flush_audio();}catch(...){}on_main([&]{state.reset();});}
void GameHost::flush_audio(){
 if(queued_audio.empty())return;auto pending=std::move(queued_audio);queued_audio.clear();
 on_main([&]{for(const auto sample:pending)state->audio(sample.value,sample.rate);});
}
void GameHost::service(const PresentationSurface* surface,PortableZeus& zeus,uint64_t cycles,std::function<void()> sync,bool guest_frame_loop){
 // Drain audio and poll/present in one owner-thread handoff. Their original
 // ordering is retained; standalone overflow/shutdown drains remain available.
 auto pending=std::move(queued_audio);queued_audio.clear();
 on_main([&]{for(const auto sample:pending)state->audio(sample.value,sample.rate);state->service(surface,zeus,cycles,std::move(sync),guest_frame_loop);cached_controls=state->controls();state->trace_steering(cached_controls);cached_running=state->running;});
}
VulkanDeviceContext GameHost::vulkan_context()const{return on_main([&]{return state->vulkan_context();});}
void GameHost::use_gpu_surface(std::shared_ptr<VulkanTransferSurface> surface){on_main([&]{state->use_gpu_surface(std::move(surface));});}
void GameHost::set_resolution_handler(ResolutionHandler handler){on_main([&]{state->resolution_handler=std::move(handler);});}
void GameHost::set_crt_handler(std::function<void(bool)> handler){on_main([&]{state->crt_handler=std::move(handler);state->crt_handler(state->video.crt);});}
HostVideoOptions GameHost::video_options()const{return on_main([&]{return state->video;});}
void GameHost::set_internal_resolution(InternalResolution mode){on_main([&]{state->set_resolution(mode);});}
InternalResolution GameHost::internal_resolution()const{return on_main([&]{return state->resolution;});}
void GameHost::set_startup_loading(bool loading,uint64_t cycles){if(!loading)queued_audio.clear();on_main([&]{state->set_startup_loading(loading,cycles);});}
HostCabinetInput GameHost::controls()const{return cached_controls;}
void GameHost::inject_diagnostic_controls(HostCabinetInput pins){on_main([&]{state->inject(pins);cached_controls=state->controls();});}
void GameHost::capture_diagnostic_frame(const std::filesystem::path& directory){on_main([&]{
 std::lock_guard lock(*state->queue_mutex);
 if(!state->diagnostic)throw std::logic_error("Window readback is diagnostic only");
 state->captures=directory;std::filesystem::create_directories(directory);state->draw();state->verify_gpu_screenshot();
});}
void GameHost::capture_diagnostic_ui(const std::filesystem::path& path){on_main([&]{
 std::lock_guard lock(*state->queue_mutex);
 if(!state->diagnostic)throw std::logic_error("UI capture is diagnostic only");
 std::filesystem::create_directories(path.parent_path());state->draw();state->screenshot(path.string().c_str());
});}
void GameHost::audio(int16_t sample,unsigned rate){queued_audio.push_back({sample,rate});if(queued_audio.size()>=4096)flush_audio();}
bool GameHost::running()const{return cached_running;}
HostExecutionStats GameHost::execution_stats()const{return on_main([&]{return state->stats;});}
void GameHost::enable_performance_log(const std::filesystem::path& path){on_main([&]{state->enable_performance_log(path);});}

HostLinkExchange GameHost::exchange_link(std::vector<CabinetPacket> outgoing,std::size_t receive_limit,bool pump){
 auto result=state->network->exchange(std::move(outgoing),receive_limit,pump,diagnostic::milliseconds());
 return HostLinkExchange{std::move(result.info),std::move(result.packets),state->link_restart.load(),std::move(result.unsent)};
}

void GameHost::show_link_failure(std::string status){
 if(status=="OFFLINE")return;
 on_main([&]{
  if(!state->menu->is_open())state->menu->open(true);
  if(state->menu->page()!="online")state->menu->navigate("online");
  state->menu->notice(status);
 });
}

void GameHost::mark_link_boot_ready(){on_main([&]{state->network->mark_boot_ready();});}

bool GameHost::submit_race_result(const NativeRaceResult& result){
 return on_main([&]{return state->network->submit_result({result.track,result.place,result.time_centiseconds});});
}

void GameHost::report_network(const std::filesystem::path& p){on_main([&]{state->network->report(p);});}
