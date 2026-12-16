// Native machine runtime and diagnostic runner.
#include "c32.hpp"
#include "main_thread_executor.hpp"
#include "native_startup.hpp"
#ifdef CRUISN_ROM_FIRST_RECOMP
#include "native_opcode_cache.hpp"
#include "rom_import.hpp"
#include "native_asset_location.hpp"
#include "native_assets.hpp"
#endif
#include "crash_log.hpp"
#include "reference_rasterizer.hpp"
#include "build_identity.hpp"
#include "dcs_address_wait.hpp"
#include "native_frame_wait.hpp"
#include "native_boot_wait.hpp"
#include "native_sorted_pass.hpp"
#include "gpu_frame_capture.hpp"
#include "gpu_geometry_probe.hpp"
#ifdef CRUISN_WITH_VULKAN
#include "vulkan_transfer.hpp"
#include "raw_vulkan_renderer.hpp"
#endif
#ifdef CRUISN_WITH_HOSTKIT
#include "game_host.hpp"
#include "native_host_timing.hpp"
#endif
#ifdef CRUISN_DRIVING_PROBE
#include "road_input_probe.hpp"
#endif
#include <chrono>
#include <thread>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <unordered_set>
#include <cstdlib>
#include <memory>

// Repeated instructions use a bounded page lookup. The set retains all opcode
// variants, including instructions that change and later change back. Ordered
// instruction hashing still runs for every instruction independently of this.
class InstructionDiscovery {
 struct Page {uint32_t opcode[256]{};uint64_t valid[4]{};};
 std::vector<std::unique_ptr<Page>> pages{65536};
 std::unordered_set<uint64_t> variants;
public:
 bool insert(uint32_t pc,uint32_t opcode){
  const uint64_t key=(uint64_t(pc)<<32)|opcode;
  if(pc>0xffffff)return variants.insert(key).second;
  auto& page=pages[pc>>8];
  const unsigned offset=pc&255,word=offset>>6;
  const uint64_t bit=uint64_t(1)<<(offset&63);
  if(page&&(page->valid[word]&bit)&&page->opcode[offset]==opcode)return false;
  if(!page)page=std::make_unique<Page>();
  page->valid[word]|=bit;page->opcode[offset]=opcode;
  return variants.insert(key).second;
 }
 size_t size()const{return variants.size();}
};

static void nvram_read(const std::filesystem::path& path,void* data,size_t bytes){
 std::ifstream f(path,std::ios::binary|std::ios::ate);
 if(!f||f.tellg()!=std::streamoff(bytes))throw std::runtime_error("Missing or invalid operator NVRAM: "+path.string());
 f.seekg(0);f.read(static_cast<char*>(data),std::streamsize(bytes));
 if(!f)throw std::runtime_error("Operator NVRAM read failed");
}
static void load_operator_nvram(BootstrapBus& bus,const std::filesystem::path& path){
 std::array<uint8_t,0x8000> timekeeper;
 nvram_read(path/"m48t35",timekeeper.data(),timekeeper.size());
 // Restore operator settings while retaining the deterministic RTC seed.
 std::copy_n(timekeeper.begin(),0x7ff8,bus.timekeeper.ram.begin());
 nvram_read(path/"nvram",bus.zpram.data(),bus.zpram.size()*sizeof(uint32_t));
 nvram_read(path/"ioasic",bus.ioasic.pic.m_nvram,sizeof(bus.ioasic.pic.m_nvram));
}
static void save_operator_nvram(const BootstrapBus& bus,const std::filesystem::path& path){
 std::filesystem::create_directories(path);
 auto save=[&](const char* name,const void* data,size_t bytes){
  std::ofstream f(path/name,std::ios::binary);f.write(static_cast<const char*>(data),std::streamsize(bytes));
  if(!f)throw std::runtime_error("Operator NVRAM write failed");
 };
 save("m48t35",bus.timekeeper.ram.data(),bus.timekeeper.ram.size());
 save("nvram",bus.zpram.data(),bus.zpram.size()*sizeof(uint32_t));
 save("ioasic",bus.ioasic.pic.m_nvram,sizeof(bus.ioasic.pic.m_nvram));
}

struct InputEvent {
 uint64_t cycles;
 uint16_t system=0xffff,buttons=0xffff;
 uint8_t wheel=128,gas=0,brake=0;
};

static std::vector<InputEvent> read_inputs(const std::filesystem::path& path){
 std::vector<InputEvent> events;
 if(path.empty())return events;
 std::ifstream f(path);if(!f)throw std::runtime_error("Cannot open input timeline");
 std::string line;
 while(std::getline(f,line)){
  if(line.empty()||line[0]=='#')continue;
  std::replace(line.begin(),line.end(),',',' ');
  std::istringstream row(line);double seconds;std::string system,buttons;unsigned wheel,gas,brake;
  if(!(row>>seconds>>system>>buttons>>wheel>>gas>>brake)||seconds<0||wheel>255||gas>255||brake>255)
   throw std::runtime_error("Invalid input timeline row");
  unsigned long s=std::stoul(system,nullptr,0),b=std::stoul(buttons,nullptr,0);
  if(s>65535||b>65535)throw std::runtime_error("Invalid cabinet bits");
  InputEvent e{uint64_t(seconds*30000000.0),uint16_t(s),uint16_t(b),uint8_t(wheel),uint8_t(gas),uint8_t(brake)};
  if(!events.empty()&&e.cycles<events.back().cycles)throw std::runtime_error("Timeline must be ordered");
  events.push_back(e);
 }
 return events;
}

static uint64_t capture(PortableZeus& z,const std::filesystem::path& path){
 unsigned w=z.display.width,h=z.display.height;
 if(!w||!h||w>2048||h>2048)throw std::runtime_error("Invalid display dimensions");
 std::vector<char> pixels(size_t(w)*h*3);uint64_t hash=14695981039346656037ULL;
 for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
  unsigned addr=z.frame_addr_from_xy(x,y,false);
  if(addr>=WAVERAM1_WIDTH*WAVERAM1_HEIGHT*2)throw std::runtime_error("Display framebuffer out of bounds");
  uint32_t p=z.m_frameColor[addr];size_t i=(size_t(y)*w+x)*3;
  pixels[i]=char(p>>16);pixels[i+1]=char(p>>8);pixels[i+2]=char(p);
  hash=(hash^(p&0xffffff))*1099511628211ULL;
 }
 std::ofstream out(path,std::ios::binary);out<<"P6\n"<<w<<' '<<h<<"\n255\n";
 out.write(pixels.data(),std::streamsize(pixels.size()));
 if(!out)throw std::runtime_error("Framebuffer write failed");
 return hash;
}

#ifdef CRUISN_WITH_HOSTKIT
// Created on the application thread and touched only through GameHost's main
// thread RPC. Keeps authenticated session keys alive across a cabinet restart.
static std::shared_ptr<CabinetLink> application_link;
#endif
#ifdef CRUISN_CABINET_PROBE
#include "cabinet_link.hpp"
#endif
#if defined(CRUISN_CABINET_PROBE) || defined(CRUISN_WITH_HOSTKIT)
#include "cabinet_receive_queue.hpp"
#endif
static int run_runtime(int argc,char** argv,MainThreadExecutor* app_main){
 diagnostic::thread("game-logic");diagnostic::phase("runtime-initialization");
 try{
  bool live_session=false,finite_session=true;
#ifdef CRUISN_WITH_HOSTKIT
  std::array<std::string,5> session_args;
  std::array<char*,5> session_argv;
  if(argc==1){
   live_session=true;finite_session=false;
   const auto base=std::filesystem::absolute(argv[0]).parent_path();
   const auto prefs=app_main?app_main->invoke([]{return GameHost::preferences_path();}):GameHost::preferences_path();
   auto regions=base/"regions";
#ifdef CRUISN_ROM_FIRST_RECOMP
   if(const auto bundled=bundled_native_asset_location(base))regions=*bundled;
   else regions=rom_import::ensure_assets(prefs);
#endif
   session_args={argv[0],regions.string(),prefs.string(),"3600","aot"};
   if(std::getenv("CRUISN_HOST_DIAGNOSTIC"))if(const char* value=std::getenv("CRUISN_SESSION_SECONDS")){session_args[3]=value;finite_session=true;}
   for(size_t i=0;i<session_args.size();++i)session_argv[i]=session_args[i].data();
   argc=int(session_argv.size());argv=session_argv.data();
  }
#endif
  if(argc<5){std::cerr<<"usage: cruisn_probe REGIONS OUTPUT_DIR SECONDS reference|aot [INPUT.csv] [CAPTURE_SECONDS]\n";return 2;}
  const bool untraced_verification=std::getenv("CRUISN_UNTRACED_VERIFY")!=nullptr;
  std::filesystem::path output=argv[2];std::filesystem::create_directories(output);
  const double seconds=std::stod(argv[3]);
  if(seconds<=0||seconds>3600)throw std::runtime_error("Invalid run duration");
  const std::string mode=argv[4];if(mode!="reference"&&mode!="aot")throw std::runtime_error("Invalid execution mode");
  auto events=read_inputs(argc>5?std::filesystem::path(argv[5]):std::filesystem::path{});
  double capture_period=argc>6?std::stod(argv[6]):1;
  if(capture_period<0.01)throw std::runtime_error("Invalid capture interval");
  const bool operator_setup=std::getenv("CRUISN_OPERATOR_SETUP")!=nullptr;
  crash_log::event("assets",argv[1]);

#ifdef CRUISN_ROM_FIRST_RECOMP
  const auto startup_preflight=verify_native_assets(argv[1]);
#endif
  BootstrapBus bus;bus.load(argv[1]);
#if defined(CRUISN_CABINET_PROBE) || defined(CRUISN_WITH_HOSTKIT)
  CabinetReceiveQueue pending_rx;
#endif
#ifndef CRUISN_WITH_HOSTKIT
  // Offline CPU diagnostic only: replay the real link-enable/identity DIP pins.
  if(const char* node=std::getenv("CRUISN_LINK_DIAGNOSTIC_NODE")){
   unsigned n=unsigned(std::stoul(node));if(n>3)throw std::runtime_error("Invalid diagnostic cabinet ID");
   bus.ioasic.inputs[0]=0xdfff-(n<<14);
  }
#endif
  // Full memory hashing belongs to verification, not the live instruction path.
  bus.trace_enabled=(!live_session&&!untraced_verification)||std::getenv("CRUISN_BUS_TRACE")!=nullptr;
  if(operator_setup){
   if(const char* source=std::getenv("CRUISN_NVRAM_INPUT"))load_operator_nvram(bus,source);
  }else{
   if(std::getenv("CRUISN_NVRAM_INPUT"))throw std::runtime_error("Custom NVRAM import is limited to operator setup");
   load_operator_nvram(bus,std::filesystem::absolute(argv[0]).parent_path()/"defaults");
   // The supplied preset remains Freeplay ON. User service-menu settings,
   // including their own coin/freeplay choice, are loaded after that check.
   if(bus.timekeeper.ram[0x73]!=1)throw std::runtime_error("Default Freeplay operator preset is invalid");
   if(live_session&&std::filesystem::exists(output/"nvram/m48t35"))load_operator_nvram(bus,output/"nvram");
   for(const auto& event:events)if((event.system&0x8183)!=0x8183)
    throw std::runtime_error("Freeplay replay must not inject coin or bill inputs");
  }
#ifdef CRUISN_CABINET_PROBE
  CabinetLink diagnostic_link;std::vector<CabinetPacket> diagnostic_tx;
  const unsigned diagnostic_node=unsigned(std::stoul(std::getenv("CRUISN_LINK_DIAGNOSTIC_NODE")));
  auto network_ms=[](){return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());};
  const char* mesh_port=std::getenv("CRUISN_LINK_PROBE_MESH_PORT");
  if(mesh_port){
   const auto port=std::stoul(mesh_port);
   if(port>65532)throw std::runtime_error("Invalid diagnostic mesh port");
   diagnostic_link.diagnostic_mesh(diagnostic_node,uint16_t(port));
  }else{
   const char* invitation_path=std::getenv("CRUISN_LINK_PROBE_INVITATION_FILE");if(!invitation_path)throw std::runtime_error("Missing diagnostic invitation path");
   if(!diagnostic_node){diagnostic_link.host_direct(29871);std::ofstream f(invitation_path);f<<diagnostic_link.info(true).invitation;}
   else {std::ifstream f(invitation_path);std::string invite;std::getline(f,invite);diagnostic_link.join_direct("127.0.0.1:29871",invite);}
  }
  const auto connect_deadline=network_ms()+10000;
  while(!diagnostic_link.info().connected&&network_ms()<connect_deadline){diagnostic_link.poll(network_ms());std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  if(!diagnostic_link.info().connected)throw std::runtime_error("Diagnostic cabinets could not authenticate");
  bus.fw.configure_link(true,diagnostic_node,diagnostic_link.info().roster);
  bus.fw.transmit=[&](bool iso,std::span<const uint32_t> words,uint64_t cycles){if(diagnostic_tx.size()>=16)return false;diagnostic_tx.push_back({cycles,iso,{words.begin(),words.end()}});return true;};
  uint64_t next_network=0;
#endif
  tms320c3x_device cpu(bus);
#ifdef CRUISN_ROM_FIRST_RECOMP
  native_opcodes::initialize(cpu,output/"cache");
#endif
  ReferenceRasterizer raster(bus.zeus);
  std::unique_ptr<GpuGeometryProbe> geometry_probe;
  const char* geometry_export=std::getenv("CRUISN_GEOMETRY_EXPORT");
  if(geometry_export){
   if(live_session||std::getenv("CRUISN_VULKAN")||std::getenv("CRUISN_PRESENTATION"))
    throw std::runtime_error("Geometry oracle capture requires the separate CPU diagnostic probe");
   std::vector<std::pair<uint64_t,uint64_t>> windows;
   for(double t:{54.5,56.0,59.0,62.0,65.0,67.0})windows.emplace_back(uint64_t((t-.01)*30000000),uint64_t((t+.15)*30000000));
   geometry_probe=std::make_unique<GpuGeometryProbe>(raster,std::move(windows),128,4);
  }
#ifdef CRUISN_DRIVING_PROBE
  std::unique_ptr<RoadInputProbe> road_inputs;
  if(const char* path=std::getenv("CRUISN_DRIVE_LOG"))road_inputs=std::make_unique<RoadInputProbe>(bus.zeus,path);
#endif
  const char* vulkan_mode=std::getenv("CRUISN_VULKAN");
#ifdef CRUISN_WITH_HOSTKIT
  if(!vulkan_mode)vulkan_mode="1";
  if(mode!="aot")throw std::runtime_error("The game host requires strict native execution");
#ifdef _WIN32
  if(std::getenv("CRUISN_ALLOW_SOFTWARE_VULKAN"))throw std::runtime_error("Software Vulkan overrides are unsupported by the Windows build.");
#endif
  const bool host_diagnostic=std::getenv("CRUISN_HOST_DIAGNOSTIC")!=nullptr;
  const bool virtual_host_inputs=std::getenv("CRUISN_HOST_VIRTUAL_INPUT")!=nullptr;
  if(virtual_host_inputs&&!host_diagnostic)throw std::runtime_error("Virtual host inputs require diagnostic mode");
#ifdef CRUISN_ROM_FIRST_RECOMP
  // Only the verified 2.4 PC input path uses calibrated neutral feedback.
  // Raw cabinet captures and reference replays keep their original ADC values.
  bus.stabilize_pc_steering_center=events.empty()||virtual_host_inputs;
#endif
  std::filesystem::path preferences;
  if(const char* path=std::getenv("CRUISN_HOST_PREFS"))preferences=path;
  GameHost host(preferences,host_diagnostic,app_main,application_link);
  std::vector<CabinetPacket> cabinet_outgoing;
  NativeRaceResultReader race_result;bool result_submitted=false;
  auto initial_link=host.exchange_link({},0);
  if(initial_link.info.playing&&initial_link.info.connected){
   unsigned node=initial_link.info.node;bus.ioasic.inputs[0]=0xdfff-(node<<14);bus.fw.configure_link(true,node,initial_link.info.roster);
   bus.fw.transmit=[&](bool iso,std::span<const uint32_t> words,uint64_t cycles){
    if(cabinet_outgoing.size()>=16)return false;
    cabinet_outgoing.push_back({cycles,iso,{words.begin(),words.end()}});return true;
   };
  }
  host.enable_performance_log(output/"performance.csv");
  bool last_operator_freeplay=bus.timekeeper.ram[0x73]!=0;host.set_operator_freeplay(last_operator_freeplay);
  HostCabinetInput cached_host_controls;
#endif
  const bool vulkan_requested=vulkan_mode!=nullptr;
  bool raw_requested=std::getenv("CRUISN_RAW_GPU")!=nullptr;
#ifdef CRUISN_WITH_HOSTKIT
#ifdef _WIN32
  raw_requested=true;
#else
  if(!host_diagnostic)raw_requested=true;
#endif
#endif
  if(raw_requested&&!vulkan_requested)throw std::runtime_error("Raw GPU command mode requires Vulkan");
  if(vulkan_requested&&std::string(vulkan_mode)!="1")throw std::runtime_error("Invalid Vulkan mode");
#ifdef CRUISN_WITH_VULKAN
  std::unique_ptr<VulkanTransferSurface> gpu_surface;
  uint64_t gpu_capacity=0;
  std::vector<uint32_t> frame_shader;
  std::unique_ptr<RawVulkanRenderer> raw_renderer;
#endif
  std::unique_ptr<GpuFrameCapture> gpu_frame_capture;
  std::unique_ptr<GpuFrameCapture> gpu_native_framebuffer;
  if(vulkan_requested){
#ifdef CRUISN_WITH_VULKAN
   if(std::getenv("CRUISN_FRAME_EXPORT"))throw std::runtime_error("Live Vulkan and diagnostic frame export are mutually exclusive");
   if(raw_requested){
    VulkanDeviceContext context;
#ifdef CRUISN_WITH_HOSTKIT
    context=host.vulkan_context();
#endif
    InternalResolution selected_resolution=InternalResolution::FullHD1080;
    if(const char* value=std::getenv("CRUISN_INTERNAL_RESOLUTION"))selected_resolution=parse_internal_resolution(value);
#ifdef CRUISN_WITH_HOSTKIT
    selected_resolution=host.internal_resolution();
#endif
    raw_renderer=std::make_unique<RawVulkanRenderer>(bus.zeus,std::filesystem::absolute(argv[0]).parent_path()/"defaults",std::getenv("CRUISN_ALLOW_SOFTWARE_VULKAN")!=nullptr,!live_session,context,app_main,selected_resolution);
#ifdef CRUISN_WITH_HOSTKIT
    host.use_gpu_surface(raw_renderer->presentation_surface());
    host.set_resolution_handler([&](InternalResolution mode){raw_renderer->set_internal_resolution(mode);return raw_renderer->presentation_surface();});
    host.set_crt_handler([&](bool value){raw_renderer->set_crt(value);});
#endif
   }else{
   const auto path=std::filesystem::absolute(argv[0]).parent_path()/"defaults/zeus_frame.spv";
   std::ifstream shader(path,std::ios::binary|std::ios::ate);
   const auto bytes=shader.tellg();
   if(!shader||bytes<=0||uint64_t(bytes)%4)throw std::runtime_error("Missing or invalid Vulkan frame shader");
   frame_shader.resize(size_t(bytes)/4);shader.seekg(0);
   shader.read(reinterpret_cast<char*>(frame_shader.data()),bytes);
   if(!shader)throw std::runtime_error("Cannot read Vulkan frame shader");
   const bool allow_software=std::getenv("CRUISN_ALLOW_SOFTWARE_VULKAN")!=nullptr;
   auto process_gpu_frame=[&,allow_software](std::span<const uint32_t> input){
    auto compute=[&]{
    const uint32_t output_words=input[0]*input[1]*2;
    const uint64_t required=std::bit_ceil(std::max({uint64_t(input.size_bytes()),uint64_t(output_words)*4,uint64_t(64)*1024*1024}));
    if(!gpu_surface||required>gpu_capacity){
     const bool validation=!live_session||std::getenv("CRUISN_HOST_DIAGNOSTIC")||std::getenv("CRUISN_VULKAN_VALIDATION");
     gpu_surface=std::make_unique<VulkanTransferSurface>(1920,1080,allow_software,required,validation);gpu_capacity=required;
    }
    return gpu_surface->compute(frame_shader,input,output_words,input[1]);
    };
    return app_main?app_main->invoke(compute):compute();
   };
   gpu_frame_capture=std::make_unique<GpuFrameCapture>(raster,process_gpu_frame);
   gpu_native_framebuffer=std::make_unique<GpuFrameCapture>(raster,process_gpu_frame,true);
   }
#else
   throw std::runtime_error("This executable was built without Vulkan support");
#endif
  }
  if(const char* path=std::getenv("CRUISN_FRAME_EXPORT")){
   double begin=54;
   if(const char* value=std::getenv("CRUISN_FRAME_START"))begin=std::stod(value);
   std::vector<uint64_t> additional;
   if(const char* value=std::getenv("CRUISN_FRAME_TIMES")){
    std::istringstream list(value);std::string item;std::vector<double> times;
    while(std::getline(list,item,',')){
     double t=std::stod(item);
     if(!std::isfinite(t)||t<0||t>=seconds||(!times.empty()&&t<=times.back()))throw std::runtime_error("Invalid GPU frame schedule");
     times.push_back(t);
    }
    if(times.empty())throw std::runtime_error("Empty GPU frame schedule");
    begin=times[0];for(size_t i=1;i<times.size();++i)additional.push_back(uint64_t(times[i]*30000000));
   }
   if(!std::isfinite(begin)||begin<0||begin>=seconds)throw std::runtime_error("Invalid GPU frame-capture start");
   gpu_frame_capture=std::make_unique<GpuFrameCapture>(raster,path,uint64_t(begin*30000000),std::move(additional));
  }
  const char* presentation_mode=std::getenv("CRUISN_PRESENTATION");
#ifdef CRUISN_WITH_HOSTKIT
  if(!presentation_mode)presentation_mode="1080p";
#endif
  const bool presentation_requested=presentation_mode!=nullptr;
  if(vulkan_requested&&!presentation_requested)throw std::runtime_error("Vulkan requires native 1080p presentation");
  if(presentation_requested&&std::string(presentation_mode)!="1080p")throw std::runtime_error("Unknown presentation mode");
  double presentation_start=0;
  if(const char* value=std::getenv("CRUISN_PRESENTATION_START")){
   if(!presentation_requested)throw std::runtime_error("Presentation start requires a presentation mode");
   presentation_start=std::stod(value);
   if(!std::isfinite(presentation_start)||presentation_start<0||presentation_start>=seconds)
    throw std::runtime_error("Invalid presentation start time");
  }
  std::ofstream presentation_frames;
  if(presentation_requested&&!live_session){
   std::filesystem::create_directories(output/"presentation");
   presentation_frames.open(output/"presentation/frames.csv");
   presentation_frames<<"cycles,instructions,geometry_triangles,shaded_pixels,clears,framebuffer_hash,file\n";
  }
  std::ofstream pcm;
  if(!live_session){pcm.open(output/"audio.s16le",std::ios::binary);if(!pcm)throw std::runtime_error("Cannot create PCM capture");}
  uint64_t pcm_samples=0,pcm_nonzero=0;int16_t pcm_min=0,pcm_max=0;
  auto consume_pcm=[&](int16_t sample,unsigned sample_rate){
#ifdef CRUISN_WITH_HOSTKIT
   host.audio(sample,sample_rate);
#endif
   const char bytes[2]={char(uint16_t(sample)&255),char(uint16_t(sample)>>8)};
   if(!live_session)pcm.write(bytes,2);++pcm_samples;if(sample)++pcm_nonzero;
   pcm_min=std::min(pcm_min,sample);pcm_max=std::max(pcm_max,sample);
  };
  bus.dcs.pcm_sink=[&](int16_t sample){consume_pcm(sample,bus.dcs.sample_rate);};
  struct DcsShutdown {BootstrapBus& bus;~DcsShutdown(){bus.dcs_worker.reset();}} dcs_shutdown{bus};
  const bool threaded_dcs=app_main||std::getenv("CRUISN_DCS_THREAD")!=nullptr;
  if(threaded_dcs)bus.start_dcs_worker(consume_pcm);
  cpu.aot=mode=="aot";cpu.record_visited=false;
  std::ofstream device_log;
  std::map<uint64_t,uint32_t> last_device_value;
  if(std::getenv("CRUISN_DEVICE_TRACE")){
   device_log.open(output/"device_transitions.csv");
   if(!device_log)throw std::runtime_error("Cannot create device trace");
   device_log<<"seconds,pc,direction,address,value,mask\n";
   bus.device_trace=[&](bool write,uint32_t address,uint32_t value){
    bool selected=(address>=0x990000&&address<=0x99000f)||(address>=0x8a0000&&address<=0x8a00cf)
              ||(address>=0x9d0000&&address<=0x9d000f)||(address>=0x9f0000&&address<=0x9f7fff);
    if(!selected)return;
    uint64_t key=address|(uint64_t(write)<<32);
    auto it=last_device_value.find(key);if(it!=last_device_value.end()&&it->second==value)return;
    last_device_value[key]=value;
    device_log<<std::fixed<<std::setprecision(9)<<double(bus.cpu_cycles)/30000000<<','<<std::hex<<cpu.m_pc
              <<','<<(write?'W':'R')<<','<<address<<','<<value<<",ffffffff\n";
   };
  }
  size_t event_index=0;
  // MAME ioport_field::set_value queues digital overrides until the next
  // frame update. Analog overrides are read immediately. Commit the queued
  // cabinet pins at VBLANK before the CPU IRQ, matching that host-input policy.
  uint16_t pending_system=0xffff,pending_buttons=0xffff;
  auto hardware_irq=std::move(bus.zeus.irq_sink);
  bus.zeus.irq_sink=[&,hardware_irq=std::move(hardware_irq)](unsigned line,bool state){
   if(line==0&&state){bus.ioasic.inputs[1]=pending_system;bus.ioasic.inputs[2]=pending_buttons;}
#ifdef CRUISN_WITH_VULKAN
   if(line==0&&state&&raw_renderer)raw_renderer->submit_commands();
#endif
   hardware_irq(line,state);
  };
  bus.input_poll=[&](uint64_t cycles){
   while(event_index<events.size()&&events[event_index].cycles<=cycles){
    const auto& e=events[event_index++];
#ifdef CRUISN_WITH_HOSTKIT
    if(virtual_host_inputs){
     host.inject_diagnostic_controls({e.system,e.buttons,e.wheel,e.gas,e.brake});
     const auto pins=host.controls();pending_system=pins.system;pending_buttons=pins.buttons;
     bus.cabinet.analog[3]=pins.wheel;bus.cabinet.analog[2]=pins.gas;bus.cabinet.analog[1]=pins.brake;
    }else
#endif
    {
    pending_system=e.system;pending_buttons=e.buttons;
    bus.cabinet.analog[3]=e.wheel;bus.cabinet.analog[2]=e.gas;bus.cabinet.analog[1]=e.brake;
    }
#ifdef CRUISN_DRIVING_PROBE
    if(road_inputs)road_inputs->record(cycles,pending_system,pending_buttons,bus.cabinet.analog[3],bus.cabinet.analog[2],bus.cabinet.analog[1]);
#endif
    std::cout<<"input "<<event_index<<" at "<<double(cycles)/30000000<<" s\n"<<std::flush;
   }
#ifdef CRUISN_DRIVING_PROBE
   if(road_inputs)road_inputs->update(cycles,pending_system,pending_buttons,bus.cabinet.analog[3],bus.cabinet.analog[2],bus.cabinet.analog[1]);
#endif
  };
#ifdef CRUISN_WITH_HOSTKIT
  // Live controls change only at SDL service points. Avoid calling a cabinet
  // mapper/copy callback for every instruction when no replay is active.
  if(events.empty())bus.input_poll={};
#endif
  std::ofstream trace;
  if(!live_session){trace.open(output/"trace.csv");trace<<"pc,opcode\n";}
  InstructionDiscovery seen;
  uint64_t instruction_hash=14695981039346656037ULL;
  if(!live_session&&!untraced_verification)cpu.before_instruction=[&](uint32_t pc,uint32_t op){
   instruction_hash=(instruction_hash^pc)*1099511628211ULL;instruction_hash=(instruction_hash^op)*1099511628211ULL;
   if(seen.insert(pc,op))trace<<std::hex<<pc<<','<<op<<'\n';
  };
  std::ofstream frames;
  if(!live_session){frames.open(output/"frames.csv");frames<<"cycles,instructions,pc,framebuffer_hash,file\n";}
  uint64_t next_capture=uint64_t(capture_period*30000000),next_progress=30000000;
  std::vector<uint64_t> selected_captures;size_t selected_capture=0;
  if(const char* value=std::getenv("CRUISN_CAPTURE_TIMES")){
   std::istringstream list(value);std::string item;
   while(std::getline(list,item,',')){const double t=std::stod(item);const uint64_t cycle=uint64_t(t*30000000);if(!std::isfinite(t)||t<=0||t>=seconds||(!selected_captures.empty()&&cycle<=selected_captures.back()))throw std::runtime_error("Invalid selected capture times");selected_captures.push_back(cycle);}
   if(selected_captures.empty())throw std::runtime_error("Empty selected capture times");next_capture=selected_captures.front();
  }
  unsigned capture_index=0;
  auto snap=[&](){
   if(live_session)return;
   if(gpu_native_framebuffer)gpu_native_framebuffer->flush();
   if(gpu_frame_capture&&vulkan_requested)gpu_frame_capture->flush();
#ifdef CRUISN_WITH_VULKAN
   if(raw_renderer)raw_renderer->synchronize_diagnostic_mirror();
#endif
   std::ostringstream name;name<<"frame_"<<std::setfill('0')<<std::setw(5)<<capture_index++<<".ppm";
   if(std::getenv("CRUISN_PHASE_AUDIT")){
    std::ofstream ram(output/(name.str()+".ram"),std::ios::binary);ram.write(reinterpret_cast<const char*>(bus.ram.data()),std::streamsize(std::min<size_t>(bus.ram.size(),0x1400)*4));
   }
   auto hash=capture(bus.zeus,output/name.str());
   frames<<std::dec<<cpu.cycles<<','<<cpu.instructions<<','<<std::hex<<cpu.m_pc<<','<<hash<<','<<name.str()<<'\n'<<std::flush;
   if(raster.presentation){
    auto& surface=*raster.presentation;
    auto high_hash=surface.capture(bus.zeus,output/"presentation"/name.str());
    presentation_frames<<std::dec<<cpu.cycles<<','<<cpu.instructions<<','<<surface.triangles<<','<<surface.pixels<<','<<surface.clears
                       <<','<<std::hex<<high_hash<<','<<name.str()<<'\n'<<std::flush;
   }
#ifdef CRUISN_WITH_VULKAN
   else if(raw_renderer){auto high_hash=raw_renderer->capture_hd(output/"presentation"/name.str());presentation_frames<<std::dec<<cpu.cycles<<','<<cpu.instructions<<",0,0,0,"<<std::hex<<high_hash<<','<<name.str()<<'\n'<<std::flush;}
#endif
  };
  std::string stop="duration_complete";uint32_t boundary_address=0;
#ifdef CRUISN_WITH_HOSTKIT
  uint64_t next_host=0,next_cabinet_exchange=0,last_game_frame_wait=0;
  constexpr auto cabinet_exchange_cycles=native_host_timing::cpu_hz/500;
#endif
  bool attract_camera_guard_installed=false;
  bool native_startup_requested=std::getenv("CRUISN_PC_STARTUP")!=nullptr;
#ifdef CRUISN_WITH_HOSTKIT
  if(!host_diagnostic)native_startup_requested=true;
#endif
  std::unique_ptr<NativePcStartup> native_startup;
  if(native_startup_requested){
   if(operator_setup)throw std::runtime_error("Native PC startup and diagnostic operator setup cannot be combined");
#ifdef CRUISN_WITH_HOSTKIT
   host.set_startup_loading(true,cpu.cycles);
   host.service(raster.presentation.get(),bus.zeus,cpu.cycles,[&]{if(raw_renderer)raw_renderer->flush();else gpu_frame_capture->flush();});
#endif
#ifdef CRUISN_ROM_FIRST_RECOMP
   native_startup=std::make_unique<NativePcStartup>(startup_preflight);
#else
   native_startup=std::make_unique<NativePcStartup>(argv[1]);
#endif
#ifdef CRUISN_WITH_VULKAN
   if(raw_renderer&&!std::getenv("CRUISN_DISABLE_STARTUP_CACHE")){
    auto directory=output/"cache";
#ifdef CRUISN_WITH_HOSTKIT
    directory=(preferences.empty()?GameHost::preferences_path():preferences)/"cache";
#endif
    if(const char* value=std::getenv("CRUISN_STARTUP_CACHE_DIR"))directory=value;
    raw_renderer->begin_startup_cache(directory);
   }
#endif
  }
  const bool fast_boot=!std::getenv("CRUISN_DISABLE_BOOT_FAST_FORWARD");
  uint64_t boot_status_polls_batched=0;
  auto start=std::chrono::steady_clock::now();
  uint64_t execution_wall_ns=0,host_service_wall_ns=0,collapsed_wait_loops=0,collapsed_sorted_passes=0;auto execution_chunk_start=start;
  diagnostic::game(cpu.m_pc,cpu.cycles,cpu.instructions);diagnostic::game_active=true;diagnostic::phase("game-execution");
  try{
#ifdef CRUISN_WITH_HOSTKIT
   if(initial_link.info.playing&&initial_link.info.connected){
    host.mark_link_boot_ready();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(45);
    while(true){
     host.service(raster.presentation.get(),bus.zeus,cpu.cycles,[&]{
      if(raw_renderer)raw_renderer->flush();else gpu_frame_capture->flush();
     },false);
     auto link=host.exchange_link(std::move(cabinet_outgoing),pending_rx.space(),true);
     cabinet_outgoing=std::move(link.unsent);
     pending_rx.deliver(bus.fw,std::move(link.packets));
     if(!host.running())break;
     if(!link.info.connected||std::chrono::steady_clock::now()>=deadline)throw std::runtime_error("A cabinet could not finish starting");
     if(link.info.boot_ready)break;
     std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
   }
#endif
#ifdef CRUISN_CABINET_PROBE
   if(mesh_port){
    diagnostic_link.mark_boot_ready();const auto deadline=network_ms()+45000;
    while(!diagnostic_link.info().boot_ready){
     if(network_ms()>=deadline)throw std::runtime_error("Diagnostic cabinet boot barrier expired");
     diagnostic_link.poll(network_ms());
     pending_rx.deliver(bus.fw,diagnostic_link.receive(pending_rx.space()));
     std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
   }
#endif
   execution_chunk_start=std::chrono::steady_clock::now();
   while(!finite_session||cpu.cycles<uint64_t(seconds*30000000)){
#ifdef CRUISN_CABINET_PROBE
    if(cpu.cycles>=next_network){
     diagnostic_link.poll(network_ms());
     for(auto it=diagnostic_tx.begin();it!=diagnostic_tx.end();){
      if(!diagnostic_link.send(*it))break;
      it=diagnostic_tx.erase(it);
     }
     pending_rx.deliver(bus.fw,diagnostic_link.receive(pending_rx.space()));
     next_network=cpu.cycles+250000;
    }
#endif

    if(native_startup&&!native_startup->is_ready()){
     native_startup->replace_post_if_entered(cpu);
     if(native_startup->observe_ready(cpu)){
      // The attract-only roadside shot holds its fixed camera while the
      // race advances the streamed terrain window. Cut back to the native
      // moving camera before the road behind the cars is discarded.
      constexpr size_t fixed_camera_routine=0x863b,fixed_camera_duration=0x864f;
      if(local_rom_code_matches<22>(bus.ram,fixed_camera_routine,
             "43097e177bf888f57eb4ac5073f37f6c5fd7f53c3daf3104078c5da01c687769")){
       constexpr uint32_t roadside_shot_ticks=90;
       bus.ram[fixed_camera_duration]=(bus.ram[fixed_camera_duration]&0xffff0000u)|roadside_shot_ticks;
       attract_camera_guard_installed=true;
      }
#ifdef CRUISN_WITH_VULKAN
      if(raw_renderer)raw_renderer->finish_startup_cache();
#endif
      native_startup->complete_ready();
#ifdef CRUISN_WITH_HOSTKIT
      host.set_startup_loading(false,cpu.cycles);
#endif
     }
    }
    if(presentation_requested&&!raw_requested&&!raster.presentation&&cpu.cycles>=uint64_t(presentation_start*30000000))raster.enable_presentation();
#ifdef CRUISN_WITH_HOSTKIT
    if(bus.fw.link_active&&cpu.cycles>=next_cabinet_exchange){
     auto link=host.exchange_link(std::move(cabinet_outgoing),pending_rx.space(),true);
     if(!link.info.connected){
      bus.fw.configure_link(false);pending_rx.clear();cabinet_outgoing.clear();
      host.show_link_failure(link.info.status);
     }
     else{
      cabinet_outgoing=std::move(link.unsent);
      pending_rx.deliver(bus.fw,std::move(link.packets));
      if(!result_submitted&&link.info.playing&&link.info.relayed)
       if(const auto result=race_result.sample(bus.ram,link.info.roster))result_submitted=host.submit_race_result(*result);
     }
     next_cabinet_exchange=cpu.cycles+cabinet_exchange_cycles;
    }
    if(cpu.cycles>=next_host){
     const auto host_begin=std::chrono::steady_clock::now();execution_wall_ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(host_begin-execution_chunk_start).count());
     diagnostic::game(cpu.m_pc,cpu.cycles,cpu.instructions);
     diagnostic::Phase phase("host-service",cpu.m_pc);
     host.service(raster.presentation.get(),bus.zeus,cpu.cycles,[&]{if(raw_renderer)raw_renderer->flush();else gpu_frame_capture->flush();},cpu.cycles-last_game_frame_wait<1050000);
     if(events.empty()){
      cached_host_controls=host.controls();const auto pins=cached_host_controls;
      pending_system=pins.system;pending_buttons=pins.buttons;
      bus.cabinet.analog[3]=pins.wheel;bus.cabinet.analog[2]=pins.gas;bus.cabinet.analog[1]=pins.brake;
     }
     const bool current_freeplay=bus.timekeeper.ram[0x73]!=0;if(current_freeplay!=last_operator_freeplay){last_operator_freeplay=current_freeplay;host.set_operator_freeplay(current_freeplay);}
     if(!bus.fw.link_active&&host.exchange_link({},0).restart){stop="link_restart";break;}
     const bool keep_running=host.running();
     next_host=cpu.cycles+250000;
     execution_chunk_start=std::chrono::steady_clock::now();host_service_wall_ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(execution_chunk_start-host_begin).count());
     if(!keep_running){stop="user_quit";break;}
    }
#endif
    uint64_t collapsed=0;bool sorted_collapsed=false;
    const bool startup_audio_poll=cpu.m_pc==0xc663&&fast_boot&&native_startup&&
                                  native_startup->post_replaced()&&!native_startup->is_ready();
    if(startup_audio_poll||((cpu.m_pc==0x82a2||cpu.m_pc==0xbdea)&&native_startup&&native_startup->is_ready())){
#ifdef CRUISN_WITH_HOSTKIT
     if(cpu.m_pc==0x82a2)last_game_frame_wait=cpu.cycles;
#endif
     uint64_t limit=next_capture;
#ifdef CRUISN_CABINET_PROBE
     limit=std::min(limit,next_network);
#endif
     if(!live_session)limit=std::min(limit,next_progress);
     if(finite_session)limit=std::min(limit,uint64_t(seconds*30000000));
     if(event_index<events.size())limit=std::min(limit,events[event_index].cycles);
#ifdef CRUISN_WITH_HOSTKIT
     limit=std::min(limit,next_host);
     if(bus.fw.link_active)limit=std::min(limit,next_cabinet_exchange);
#endif
     if(startup_audio_poll){
      const auto polls=collapse_startup_audio_wait(cpu,limit);
      boot_status_polls_batched+=polls;
      sorted_collapsed=polls!=0;
     }else if(cpu.m_pc==0x82a2)collapsed=collapse_frame_wait(cpu,limit);
     else {auto passes=collapse_sorted_pass(cpu,limit);if(passes){collapsed_sorted_passes+=passes;sorted_collapsed=true;}}
    }
    if(collapsed)collapsed_wait_loops+=collapsed;else if(!sorted_collapsed)cpu.step();
    if(cpu.cycles>=next_capture){snap();if(selected_captures.empty())next_capture+=uint64_t(capture_period*30000000);else next_capture=++selected_capture<selected_captures.size()?selected_captures[selected_capture]:~uint64_t(0);}
    if(!live_session&&cpu.cycles>=next_progress){
     diagnostic::game(cpu.m_pc,cpu.cycles,cpu.instructions);
     bus.synchronize_dcs();
     std::cout<<"guest_s="<<cpu.cycles/30000000<<" instructions="<<cpu.instructions<<" pc="<<std::hex<<cpu.m_pc<<std::dec
              <<" dsp_pc="<<bus.dcs.dsp.m_pc<<"\n"<<std::flush;
     next_progress+=30000000;
    }
   }
  }catch(const BusBoundary& e){stop=e.what();boundary_address=e.address;}
   catch(const std::exception& e){stop=e.what();std::cerr<<"Runtime stopped: "<<stop<<'\n';}
  execution_wall_ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-execution_chunk_start).count());
  diagnostic::game(cpu.m_pc,cpu.cycles,cpu.instructions);diagnostic::game_active=false;
  crash_log::event("runtime_stop",stop.c_str());crash_log::snapshot("runtime stopped");
  const bool completed=stop=="duration_complete"||stop=="user_quit"||stop=="link_restart";
#ifdef CRUISN_CABINET_PROBE
  diagnostic_link.report(output/"network.json");
  {std::ofstream f(output/"cabinet_fifo.json");f<<"{\"tx\":"<<bus.fw.link_tx_packets<<",\"rx\":"<<bus.fw.link_rx_packets<<",\"rejected\":"<<bus.fw.link_rejected<<"}\n";}
#endif
#ifdef CRUISN_WITH_HOSTKIT
  host.report_network(output/"network.json");
#endif
  const auto dcs_thread_stats=bus.stop_dcs_worker();
  const auto dcs_wait_stats=dcs_address_wait_snapshot();
  if(native_startup)native_startup->report(output/"native_startup.json");
  if(!raw_requested||completed){
   if(live_session&&gpu_frame_capture)gpu_frame_capture->flush();
   if(gpu_native_framebuffer)gpu_native_framebuffer->flush();
   snap();
  }
#ifdef CRUISN_WITH_VULKAN
  if(gpu_surface){
   const auto info=gpu_surface->info();
   std::ofstream report(output/"vulkan.json");
   report<<"{\n\"device\":"<<std::quoted(info.device_name)
         <<",\n\"software_device\":"<<(info.software_device?"true":"false")
         <<",\n\"validation_layer\":"<<(info.validation_layer?"true":"false")
         <<",\n\"synchronization_validation\":"<<(info.synchronization_validation?"true":"false")
         <<",\n\"validation_errors\":"<<info.validation_errors
         <<",\n\"completed_submissions\":"<<info.completed_submissions
         <<",\n\"rasterization\":\"vulkan_triangle_coverage_sampling_depth\""
         <<",\n\"compute_input_device_local\":"<<(info.compute_input_device_local?"true":"false")
         <<",\n\"compute_output_device_local\":"<<(info.compute_output_device_local?"true":"false")
         <<",\n\"geometry_setup\":\"cpu_projection_and_triangle_setup\""
         <<",\n\"cpu_raster_scanlines\":"<<raster.cpu_raster_scanlines
         <<",\n\"native_cpu_shaded_pixels\":"<<raster.native_cpu_shaded_pixels<<"\n}\n";
   if(!report)throw std::runtime_error("Vulkan report write failed");
   if(info.validation_errors)throw std::runtime_error("Vulkan runtime validation failed");
  }
  if(raw_renderer){
   if(completed)raw_renderer->flush();
#ifdef CRUISN_WITH_HOSTKIT
   if(host_diagnostic&&std::getenv("CRUISN_DIAGNOSTIC_FINAL_MIRROR"))raw_renderer->synchronize_diagnostic_mirror();
#endif
   raw_renderer->report(output/"raw_vulkan.json");
  }
#endif
  if(gpu_frame_capture&&!vulkan_requested&&!gpu_frame_capture->complete())throw std::runtime_error("GPU frame capture did not complete a cleared frame");
  save_operator_nvram(bus,output/"nvram");
#ifdef CRUISN_ROM_FIRST_RECOMP
  native_opcodes::finish(cpu,output/"native_code_cache.json");
#endif
  if(geometry_probe)geometry_probe->save(geometry_export);
  if(presentation_requested&&!live_session){
   std::ofstream report(output/"presentation/result.json");
   report<<"{\n\"stop\":"<<std::quoted(stop)<<",\n\"output_width\":1920,\n\"output_height\":1080,\n\"viewport_width\":1920,\n\"viewport_height\":1080,"
         <<"\n\"aspect\":\"16:9\",\n\"renderer\":"<<std::quoted(vulkan_requested?"vulkan_compute_triangles":"cpu_geometry_rasterizer")<<",\n\"activation_seconds\":"<<presentation_start
         <<",\n\"triangles\":"<<(raster.presentation?raster.presentation->triangles:0)
         <<",\n\"shaded_pixels\":"<<(raster.presentation?raster.presentation->pixels:0)
         <<",\n\"world_draws\":"<<(raster.presentation?raster.presentation->world_draws:0)
         <<",\n\"hud_draws\":"<<(raster.presentation?raster.presentation->hud_draws:0)
         <<",\n\"backdrops\":"<<(raster.presentation?raster.presentation->backdrops:0)
         <<",\n\"world_left_samples\":"<<(raster.presentation?raster.presentation->world_left_samples:0)
         <<",\n\"world_right_samples\":"<<(raster.presentation?raster.presentation->world_right_samples:0)
         <<",\n\"upscaled_framebuffer_output\":false,\n\"vulkan\":"<<(vulkan_requested?"true":"false")
         <<",\n\"gpu_batches\":"<<(gpu_frame_capture?gpu_frame_capture->batches():0)<<"\n}\n";
  }
  double wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
  NativeWorkerStats resource_thread_stats;
#ifdef CRUISN_WITH_VULKAN
  if(raw_renderer)resource_thread_stats=raw_renderer->resource_thread_stats();
#endif
  std::ofstream result(output/"result.json");
  result<<"{\n\"build_id\":"<<std::quoted(cruisn_build_id)<<",\n\"mode\":"<<std::quoted(mode)<<",\n\"stop\":"<<std::quoted(stop)
        <<",\n\"operator_setup\":"<<(operator_setup?"true":"false")
        <<",\n\"native_pc_startup_enabled\":"<<(native_startup?"true":"false")
        <<",\n\"attract_camera_guard_installed\":"<<(attract_camera_guard_installed?"true":"false")
        <<",\n\"arcade_post_replaced\":"<<(native_startup&&native_startup->post_replaced()?"true":"false")
        <<",\n\"native_startup_ready\":"<<(native_startup&&native_startup->is_ready()?"true":"false")
        <<",\n\"native_asset_files_verified\":"<<(native_startup?native_startup->verified_asset_files():0)
        <<",\n\"bus_trace_recorded\":"<<(bus.trace_enabled?"true":"false")
        <<",\n\"application_execution_threads\":"<<(1+(app_main?1:0)+(threaded_dcs?1:0)+(resource_thread_stats.completed_jobs?1:0))
        <<",\n\"resource_thread_id\":"<<resource_thread_stats.thread_id
        <<",\n\"resource_thread_jobs\":"<<resource_thread_stats.completed_jobs
        <<",\n\"resource_thread_cpu_nanoseconds\":"<<resource_thread_stats.thread_cpu_nanoseconds
        <<",\n\"dcs_thread_id\":"<<dcs_thread_stats.worker.thread_id
        <<",\n\"game_execution_wall_nanoseconds\":"<<execution_wall_ns
        <<",\n\"host_service_wall_nanoseconds\":"<<host_service_wall_ns
        <<",\n\"frame_wait_collapsed_loops\":"<<collapsed_wait_loops
        <<",\n\"sorted_passes_collapsed\":"<<collapsed_sorted_passes
        <<",\n\"boot_status_polls_batched\":"<<boot_status_polls_batched
        <<",\n\"dcs_thread_cpu_nanoseconds\":"<<dcs_thread_stats.worker.thread_cpu_nanoseconds
        <<",\n\"dcs_clock_publications\":"<<dcs_thread_stats.clock_publications
        <<",\n\"dcs_device_transactions\":"<<dcs_thread_stats.device_transactions
        <<",\n\"dcs_backpressure_waits\":"<<dcs_thread_stats.backpressure_waits
        <<",\n\"dcs_synchronize_calls\":"<<dcs_thread_stats.synchronize_calls
        <<",\n\"dcs_client_wait_count\":"<<dcs_thread_stats.client_wait_count
        <<",\n\"dcs_client_wait_nanoseconds\":"<<dcs_thread_stats.client_wait_nanoseconds
        <<",\n\"dcs_max_client_wait_nanoseconds\":"<<dcs_thread_stats.max_client_wait_nanoseconds
        <<",\n\"dcs_wait_backend\":"<<std::quoted(dcs_address_wait_backend())
        <<",\n\"dcs_wake_timing_enabled\":"<<(dcs_wait_stats.timing_enabled?"true":"false")
        <<",\n\"dcs_client_address_wait_calls\":"<<dcs_wait_stats.client.wait_calls
        <<",\n\"dcs_client_OS_wait_calls\":"<<dcs_wait_stats.client.os_wait_calls
        <<",\n\"dcs_client_notify_calls\":"<<dcs_wait_stats.client.notify_calls
        <<",\n\"dcs_client_address_wait_ns\":"<<dcs_wait_stats.client.wait_nanoseconds
        <<",\n\"dcs_client_notify_ns\":"<<dcs_wait_stats.client.notify_nanoseconds
        <<",\n\"dcs_worker_address_wait_calls\":"<<dcs_wait_stats.worker.wait_calls
        <<",\n\"dcs_worker_OS_wait_calls\":"<<dcs_wait_stats.worker.os_wait_calls
        <<",\n\"dcs_worker_notify_calls\":"<<dcs_wait_stats.worker.notify_calls
        <<",\n\"dcs_worker_address_wait_ns\":"<<dcs_wait_stats.worker.wait_nanoseconds
        <<",\n\"dcs_worker_notify_ns\":"<<dcs_wait_stats.worker.notify_nanoseconds
        <<",\n\"cycles\":"<<cpu.cycles<<",\n\"instructions\":"<<cpu.instructions<<",\n\"pc\":"<<cpu.m_pc
        <<",\n\"boundary_address\":"<<boundary_address<<",\n\"unique_pc_opcodes\":"<<seen.size()
        <<",\n\"inputs_applied\":"<<event_index
#ifdef CRUISN_DRIVING_PROBE
        +(road_inputs?road_inputs->generated_events():0)
#endif
        <<",\n\"instruction_hash\":\""<<std::hex<<instruction_hash
        <<"\",\n\"cpu_digest\":\""<<cpu.digest()<<"\",\n\"bus_digest\":\""<<bus.digest()
        <<"\",\n\"bus_trace_digest\":\""<<bus.trace_digest<<"\",\n"<<std::dec
        <<"\"dsp_instructions\":"<<bus.dcs.dsp.instructions<<",\n\"sample_frames\":"<<bus.dcs.sample_frames
        <<",\n\"pcm_samples\":"<<pcm_samples<<",\n\"pcm_nonzero\":"<<pcm_nonzero
        <<",\n\"pcm_min\":"<<pcm_min<<",\n\"pcm_max\":"<<pcm_max
        <<",\n\"rendered_quads\":"<<raster.quads<<",\n\"rendered_triangles\":"<<raster.triangles
        <<",\n\"native_cpu_shaded_pixels\":"<<raster.native_cpu_shaded_pixels
        <<",\n\"cpu_raster_scanlines\":"<<raster.cpu_raster_scanlines
#ifdef CRUISN_WITH_HOSTKIT
        <<",\n\"host_control_snapshots\":"<<host.execution_stats().control_snapshots
        <<",\n\"host_presented_frames\":"<<host.execution_stats().presented_frames
        <<",\n\"host_cpu_texture_uploads\":"<<host.execution_stats().cpu_texture_uploads
        <<",\n\"host_gpu_texture_presents\":"<<host.execution_stats().gpu_texture_presents
        <<",\n\"host_verified_gpu_capture_pixels\":"<<host.execution_stats().verified_gpu_capture_pixels
#endif
        <<",\n\"guest_vulkan_batches\":"<<(gpu_native_framebuffer?gpu_native_framebuffer->batches():0)
        <<",\n\"guest_vulkan_processing_seconds\":"<<(gpu_native_framebuffer?gpu_native_framebuffer->processing_seconds():0)
        <<",\n\"presentation_vulkan_processing_seconds\":"<<(gpu_frame_capture?gpu_frame_capture->processing_seconds():0)
        <<",\n\"guest_peak_packet_bytes\":"<<(gpu_native_framebuffer?gpu_native_framebuffer->peak_packet_bytes():0)
        <<",\n\"presentation_peak_packet_bytes\":"<<(gpu_frame_capture?gpu_frame_capture->peak_packet_bytes():0)
        <<",\n\"wall_seconds\":"<<wall<<"\n}\n";
  if(!live_session){pcm.flush();if(!pcm)throw std::runtime_error("PCM capture write failed");}
#ifdef CRUISN_WITH_HOSTKIT
  if(live_session&&stop!="duration_complete"&&stop!="user_quit"&&stop!="link_restart"){if(app_main)app_main->invoke([&]{GameHost::report_error(stop.c_str());});else GameHost::report_error(stop.c_str());}
#endif
  std::cout<<"STOP "<<stop<<" boundary=0x"<<std::hex<<boundary_address<<std::dec<<" wall_seconds="<<wall<<'\n';
  return stop=="link_restart"?73:(stop=="duration_complete"||stop=="user_quit"?0:1);
 }catch(const std::exception& e){diagnostic::game_active=false;crash_log::event("runtime_error",e.what());crash_log::snapshot("runtime error");std::cerr<<e.what()<<'\n';
#ifdef CRUISN_WITH_HOSTKIT
  if(!std::getenv("CRUISN_HOST_DIAGNOSTIC")){if(app_main)app_main->invoke([&]{GameHost::report_error(e.what());});else GameHost::report_error(e.what());}
#endif
  return 2;}
}

static int application_main(int argc,char** argv){
#ifdef CRUISN_WITH_HOSTKIT
 application_link=std::make_shared<CabinetLink>();
#endif
 bool native_threads=std::getenv("CRUISN_NATIVE_THREADS")!=nullptr;
#ifdef CRUISN_WITH_HOSTKIT
#ifdef _WIN32
 native_threads=true;
#else
 if(!std::getenv("CRUISN_HOST_DIAGNOSTIC"))native_threads=true;
#endif
#endif
 if(!native_threads){int result;do{result=run_runtime(argc,argv,nullptr);}while(result==73);return result;}
 MainThreadExecutor main_thread;NativeWorker game_thread{2,"game-logic"};
 int code;do{auto result=game_thread.submit([&]{return run_runtime(argc,argv,&main_thread);});code=main_thread.finish(result);}while(code==73);game_thread.stop();
 const auto ui=main_thread.stats(),logic=game_thread.stats();
 const auto dispatch=main_thread.timing_stats();
 std::filesystem::path output;
 if(argc>=3)output=argv[2];
#ifdef CRUISN_WITH_HOSTKIT
 else output=GameHost::preferences_path();
#endif
 if(!output.empty()){
  std::filesystem::create_directories(output);std::ofstream report(output/"native_threads.json");
  report<<"{\"game_thread_id\":"<<logic.thread_id<<",\"game_thread_cpu_nanoseconds\":"<<logic.thread_cpu_nanoseconds
        <<",\"main_thread_id\":"<<ui.thread_id<<",\"main_thread_jobs\":"<<ui.completed_jobs<<",\"main_thread_cpu_nanoseconds\":"<<ui.thread_cpu_nanoseconds
        <<",\"main_thread_active_wall_nanoseconds\":"<<ui.active_nanoseconds<<",\"main_RPC_roundtrip_nanoseconds\":"<<dispatch.roundtrip_nanoseconds<<",\"main_RPC_dispatch_nanoseconds\":"<<dispatch.dispatch_nanoseconds<<",\"main_RPC_max_dispatch_nanoseconds\":"<<dispatch.maximum_dispatch_nanoseconds
        <<",\"four_thread_game_qualified\":false,\"hardware_fps_qualified\":false}\n";
  if(!report){std::cerr<<"Native thread report write failed\n";return 1;}
 }
 main_thread.close();return code;
}

int main(int argc,char** argv){
 try{
  bool logging=std::getenv("CRUISN_DIAGNOSTICS")!=nullptr;
#ifdef CRUISN_WITH_HOSTKIT
  if(!std::getenv("CRUISN_HOST_DIAGNOSTIC"))logging=true;
#endif
  if(logging)crash_log::install(cruisn_build_id);
  const int code=application_main(argc,argv);crash_log::finish(code);return code;
 }catch(const std::exception& e){crash_log::event("application_error",e.what());crash_log::snapshot("application error");std::cerr<<e.what()<<'\n';crash_log::finish(2);return 2;}
}
