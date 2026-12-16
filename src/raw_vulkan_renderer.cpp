#include "raw_vulkan_renderer.hpp"
#include "raw_command_batch.hpp"
#include "startup_feedback_cache.hpp"
#include "framebuffer_feedback_forwarding.hpp"
#include "native_asset_manifest.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <iomanip>

struct RawVulkanRenderer::State {
 static constexpr uint32_t wave_base=RawWaveVersions::wave_base,wave_words=RawWaveVersions::pages*RawWaveVersions::page_words;
 static constexpr uint32_t native_pixels=512*2048,scene_slots=2048;
 InternalRenderSize render_size;
 PortableZeus& z;
 MainThreadExecutor* owner;
 FramebufferFeedbackForwarding feedback;uint64_t feedback_forwarded_reads=0,feedback_GPU_reads=0;
 StartupFeedbackCache startup_cache;bool hidden_startup=false;uint64_t skipped_hidden_HD_draws=0,skipped_hidden_HD_fills=0;
 bool direct_gpu=false;
 void cache_resources(){startup_cache.resources(std::span<const uint32_t>(z.m_waveram.get(),wave_words));}
 void begin_startup_cache(const std::filesystem::path& directory){
  AssetSha256 h;auto add=[&](auto bytes){h.update(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()*sizeof(bytes[0])));};
  const std::string version="Exotica_GPU_feedback_v1";add(version);for(const auto& a:native_asset_manifest)add(std::string(a.sha256));
  for(const auto* code:{&native_geometry,&raster,&dispatch,&palette_decoder})add(*code);add(native->info().device_cache_key);
  startup_cache.begin(directory,h.finish());hidden_startup=true;
 }
 void finish_startup_cache(){
  native_stream.flush();
  if(hidden_startup){
   on_gpu([&]{hd->seed_startup_from(*native,render_size.height,resample,resident_copy);});
   // Hidden initialization changed texture RAM while the HD stream was idle.
   // Re-upload its current resource contents before the first visible draw.
   hd_stream.dirty.fill(true);hd_stream.palette_revision=~uint64_t(0);hd_stream.versions=RawWaveVersions{};
   hd_stream.initialized=true;hidden_startup=false;image_dirty=true;
  }
  startup_cache.finish();on_gpu([&]{native->save_pipeline_cache();});
 }

 template<class F> auto on_gpu(F&& f)const->std::invoke_result_t<std::decay_t<F>>{if(direct_gpu||!owner)return std::forward<F>(f)();return owner->invoke(std::forward<F>(f));}
 std::unique_ptr<NativeWorker> resource_worker;
 template<class F> auto on_main(F&& f)const->std::invoke_result_t<std::decay_t<F>>{if(owner)return owner->invoke(std::forward<F>(f));return std::forward<F>(f)();}
 std::shared_ptr<VulkanTransferSurface> native,hd,view,ui_classifier;
 std::vector<RawCommandBatch> deferred_hd;size_t deferred_hd_bytes=0;bool ui_summary_initialized=false;uint64_t ui_classified_frames=0,ui_classification_input_bytes=0;
 std::vector<uint32_t> geometry,native_geometry,raster,dispatch,palette_decoder,resample,resident_copy,view_shader,ui_summary;
 std::array<uint32_t,512> raw_palette{};
 struct Stream {
  State& state;
  bool high,initialized=false;
  std::vector<gpu_raw::Command> commands;
  std::vector<std::array<uint32_t,512>> palettes;
  RawWaveVersions versions;
  std::array<bool,4096> dirty{};
  uint64_t palette_revision=~uint64_t(0),batches=0,resource_bytes=0,submission_wall_ns=0;
  uint64_t saved_wave_pages=0,capacity_flushes=0,combined_feedback_reads=0;
  uint64_t inline_pack_jobs=0,worker_pack_jobs=0,packing_wall_ns=0;
  uint32_t current_palette=0;
  Stream(State& s,bool h):state(s),high(h){dirty.fill(true);}
  void reserve(){if(commands.size()>=256){++capacity_flushes;flush();}}
  void fill(uint32_t address,uint32_t count,uint32_t color,int32_t depth,uint8_t channels,bool clear){
   if(!clear&&!commands.empty()){
    auto& previous=commands.back();
    if(previous[56]==1&&previous[62]==0&&previous[57]+previous[58]==address&&previous[61]==channels&&(!(channels&1)||previous[59]==color)&&(!(channels&2)||previous[60]==uint32_t(depth))){previous[58]+=count;return;}
   }
   reserve();auto command=gpu_raw::fill(address,count,color,depth,channels,clear);
   command[53]=state.z.frame_addr_from_xy(0,0,true);commands.push_back(command);
  }
  void draw(gpu_raw::Command command){
   reserve();
   if(palette_revision!=state.z.renderer.palette_revision){current_palette=uint32_t(palettes.size());palettes.push_back(state.raw_palette);palette_revision=state.z.renderer.palette_revision;}
   command[13]=3;command[51]=wave_base+state.z.zeus_texbase*2;command[52]=current_palette;command[54]=versions.draw_epoch();
   commands.push_back(command);
  }
  void before_write(uint32_t first,uint32_t last){
   if(!versions.can_write(first)||!versions.can_write(last)){++capacity_flushes;flush();}
   const auto wave=std::span<const uint32_t>(state.z.m_waveram.get(),wave_words);
   for(uint32_t page=first;page<=last;++page){if(versions.before_write(page,wave))++saved_wave_pages;dirty.at(page)=true;}
  }
  std::vector<uint32_t> flush(std::span<const uint32_t> device_indices={}){
   if(commands.empty()){
    if(device_indices.empty())return {};
    return state.on_gpu([&]{return state.native->read_resident_words_for_device(device_indices);});
   }
   if(high&&!device_indices.empty())throw GraphicsDependency("Only the native framebuffer supplies hardware feedback");
   if(!device_indices.empty())++combined_feedback_reads;
   const auto packing_start=std::chrono::steady_clock::now();
   const uint64_t pack_bytes=commands.size()*sizeof(gpu_raw::Command)+palettes.size()*sizeof(palettes[0])+versions.words.size()*4+versions.tables.size()*RawWaveVersions::pages*4+std::count(dirty.begin(),dirty.end(),true)*4096;
   auto prepare=[commands=std::move(commands),palettes=std::move(palettes),dirty=dirty,versions=std::move(versions),wave=std::span<const uint32_t>(state.z.m_waveram.get(),wave_words),initialized=initialized]()mutable{
    return pack_raw_commands(std::move(commands),std::move(palettes),dirty,wave,initialized,std::move(versions));
   };
   // A worker round trip costs more than copying a small command packet. Keep
   // the resource role for large uploads; this threshold changes scheduling
   // only, never packet bytes or any GPU graphics computation.
   const bool worker=state.resource_worker&&pack_bytes>=256*1024;
   auto batch=worker?state.resource_worker->submit(std::move(prepare)).get():prepare();
   if(worker)++worker_pack_jobs;else ++inline_pack_jobs;
   packing_wall_ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-packing_start).count());
   auto& input=batch.input;auto resources=batch.resources();resource_bytes+=batch.resource_words.size()*4;
   input[1]=high?2:0;input[3]=high?state.render_size.width:512;input[4]=high?state.render_size.storage_rows():2048;input[8]=1;input[9]=state.render_size.height;
   const auto start=std::chrono::steady_clock::now();
   if(high){
    state.deferred_hd_bytes+=(batch.input.size()+batch.resource_words.size())*4;
    if(state.deferred_hd_bytes>256u*1024u*1024u)throw GraphicsDependency("HD field resource queue exceeds256MiB");
    state.deferred_hd.push_back(std::move(batch));
    ++batches;initialized=true;commands.clear();palettes.clear();versions=RawWaveVersions{};palette_revision=~uint64_t(0);dirty.fill(false);
    return {};
   }
   auto result=state.on_gpu([&]{
    diagnostic::Phase phase(high?"vulkan-HD-batch":"vulkan-native-batch",batches);
    if(std::getenv("CRUISN_RAW_GPU_TRACE"))std::cerr<<"raw_gpu batch="<<batches<<" hd="<<high<<" commands="<<input[0]<<" cycles="<<state.z.display.cycles<<'\n'<<std::flush;
    const auto pixels=high?state.render_size.storage_pixels():native_pixels;auto& gpu=high?state.hd:state.native;
    const uint32_t bin_start=input[0]*256+16,bin_words=(input[3]/64)*((input[4]+15)/16)*8;
    const VulkanDispatchSetup setup{state.dispatch,input[0]*256+2,bin_start,bin_words};
    const auto& geometry=high?state.geometry:state.native_geometry;
    if(!device_indices.empty())return gpu->execute_pair_to_resident_and_read(geometry,state.raster,input,bin_start+bin_words,pixels*2+scene_slots,input[0],pixels,device_indices,initialized,resources,setup);
    gpu->execute_pair_to_resident(geometry,state.raster,input,bin_start+bin_words,pixels*2+scene_slots,input[0],pixels,initialized,resources,setup);
    return std::vector<uint32_t>{};
   });
   submission_wall_ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());
   ++batches;initialized=true;commands.clear();palettes.clear();versions=RawWaveVersions{};palette_revision=~uint64_t(0);dirty.fill(false);
   if(high)state.image_dirty=true;
   return result;
  }
 };
 Stream native_stream{*this,false},hd_stream{*this,true};
 void finish_hd_field(){
  hd_stream.flush();if(deferred_hd.empty())return;
  on_gpu([&]{
   for(auto& batch:deferred_hd){
    // Classifying the layout only reads command geometry and render state.
    // Palette and texture epochs are consumed by the raster pass below.
    const auto command_end=batch.input.begin()+16+batch.input[0]*64;
    std::vector<uint32_t> classification(batch.input.begin(),command_end);
    ui_classification_input_bytes+=classification.size()*sizeof(uint32_t);
    classification[10]=0x5549434cu;classification[12]=0;classification[14]=ui_summary_initialized?1:0;
    ui_classifier->execute_pair_to_resident(geometry,ui_summary,classification,256,4096,classification[0],2048,ui_summary_initialized);ui_summary_initialized=true;
   }
   for(auto& batch:deferred_hd){
    auto& input=batch.input;input[3]=render_size.width;input[4]=render_size.storage_rows();input[9]=render_size.height;
    input[12]=uint32_t(input.size());
    constexpr uint32_t metadata_words=2048;
    if(input.size()+metadata_words>wave_base)throw GraphicsDependency("HD UI metadata exceeds raw command arena");
    const uint32_t bin_start=input[0]*256+16,bin_words=(input[3]/64)*((input[4]+15)/16)*8;
    const VulkanDispatchSetup setup{dispatch,input[0]*256+2,bin_start,bin_words};
    hd->execute_pair_to_resident(geometry,raster,input,bin_start+bin_words,render_size.storage_pixels()*2+scene_slots,input[0],render_size.storage_pixels(),input[5]!=0,batch.resources(),setup,{ui_classifier.get(),input[12],metadata_words});
   }
   // Queue consumers before the next field overwrites the shared summary.
   hd->submit_pending();
  });
  deferred_hd.clear();deferred_hd_bytes=0;image_dirty=true;++ui_classified_frames;
 }
 uint64_t draws=0,fills=0,frame_reads=0,frame_latch_cpu_reads=0,scalar_color_reads=0,wave_writes=0,resolution_switches=0;
 bool mirror_dirty=true,image_dirty=true,palette_mirror_dirty=false,crt=false;
 uint32_t view_y=~uint32_t(0);
 static std::vector<uint32_t> module(const std::filesystem::path& p){
  std::ifstream f(p,std::ios::binary|std::ios::ate);auto n=f.tellg();if(!f||n<20||n%4)throw GraphicsDependency("Missing raw Vulkan shader");
  std::vector<uint32_t> data(size_t(n)/4);f.seekg(0);f.read(reinterpret_cast<char*>(data.data()),n);if(!f)throw GraphicsDependency("Cannot read raw Vulkan shader");return data;
 }
 State(PortableZeus& zeus,const std::filesystem::path& shaders,bool software,bool validation,VulkanDeviceContext context,MainThreadExecutor* main,InternalResolution mode):render_size(internal_render_size(mode)),z(zeus),owner(main),geometry(module(shaders/"zeus_geometry.spv")),native_geometry(module(shaders/"zeus_geometry_native.spv")),raster(module(shaders/"zeus_geometry_textured.spv")),dispatch(module(shaders/"zeus_dispatch.spv")),palette_decoder(module(shaders/"zeus_palette.spv")),resample(module(shaders/"zeus_resample.spv")),resident_copy(module(shaders/"zeus_resident_copy.spv")),view_shader(module(shaders/"zeus_view.spv")),ui_summary(module(shaders/"zeus_ui_summary.spv")){
#ifdef _WIN32
  if(software)throw GraphicsDependency("Software Vulkan is unsupported by the Windows build.");
#endif
  direct_gpu=bool(context.queue_mutex);
  if(owner||std::getenv("CRUISN_RESOURCE_THREAD"))resource_worker=std::make_unique<NativeWorker>(2,"graphics-resources");
  try{on_main([&]{
   if(context.device)native=std::make_shared<VulkanTransferSurface>(512,2048,context,32*1024*1024);
   else native=std::make_shared<VulkanTransferSurface>(512,2048,software,32*1024*1024,validation);
   if(!software&&native->info().software_device)throw GraphicsDependency("A hardware Vulkan GPU is required; software rendering is diagnostic only");
   const auto device=native->info();std::cerr<<"Vulkan device="<<device.device_name<<" api="<<device.api_version<<" software="<<device.software_device<<" native=512x2048 internal="<<render_size.width<<'x'<<render_size.height<<'\n'<<std::flush;
   hd=std::make_shared<VulkanTransferSurface>(render_size.width,render_size.storage_rows(),native->device_context(),render_size.buffer_capacity());
   view=std::make_shared<VulkanTransferSurface>(render_size.width,render_size.height,native->device_context());
   ui_classifier=std::make_shared<VulkanTransferSurface>(1,2048,native->device_context(),32*1024*1024);
  });
  native_stream.fill(0,native_pixels,0,0,3,true);hd_stream.fill(0,native_pixels,0,0,3,true);native_stream.flush();hd_stream.flush();feedback.literal_write(0,native_pixels,0,0,3);
  }catch(...){on_main([&]{view.reset();hd.reset();ui_classifier.reset();native.reset();});throw;}
  z.renderer.draw=[this](const uint32_t* packet,uint32_t descriptor,int){const auto command=gpu_raw::draw(z,packet,descriptor);feedback.invalidate();cache_resources();startup_cache.event(command);native_stream.draw(command);if(hidden_startup)++skipped_hidden_HD_draws;else hd_stream.draw(command);mirror_dirty=true;++draws;};
  z.renderer.gpu_frame_write=[this](uint32_t address,uint32_t count,uint32_t color,int32_t depth,uint8_t channels,bool clear){auto command=gpu_raw::fill(address,count,color,depth,channels,clear);command[53]=z.frame_addr_from_xy(0,0,true);startup_cache.event(command);native_stream.fill(address,count,color,depth,channels,clear);feedback.literal_write(address,count,color,depth,channels);if(hidden_startup)++skipped_hidden_HD_fills;else hd_stream.fill(address,count,color,depth,channels,clear);mirror_dirty=true;++fills;};
  z.renderer.gpu_frame_read=[this](uint32_t address){
   ++frame_reads;
   const std::array<uint32_t,3> indices{address,address+1,native_pixels+address};
   cache_resources();auto cached=startup_cache.lookup(1,address);std::array<uint32_t,3> answer;
   if(cached){answer=*cached;feedback.observe(address,answer);}
   else if(auto forwarded=feedback.lookup(address)){answer=*forwarded;++feedback_forwarded_reads;}
   else {
    const uint32_t first=address&~63u,last=std::min(native_pixels,((address+2u+63u)/64u)*64u),n=last-first;
    std::array<uint32_t,256> request{};for(uint32_t i=0;i<n;++i){request[i]=first+i;request[n+i]=native_pixels+first+i;}
    auto value=native_stream.flush(std::span<const uint32_t>(request.data(),n*2u));
    feedback.observe_range(first,std::span<const uint32_t>(value).first(n),std::span<const uint32_t>(value).subspan(n,n));
    answer={value[address-first],value[address-first+1],value[n+address-first]};++feedback_GPU_reads;
   }
   startup_cache.answer(answer);return answer;
  };
  z.renderer.gpu_palette_load=[this](const void* source,uint32_t address,uint32_t count,int type){
   for(uint32_t i=0;i<count;++i){raw_palette[(address+i)*2]=type==0?static_cast<const uint16_t*>(source)[i]:static_cast<const uint32_t*>(source)[i];raw_palette[(address+i)*2+1]=type==0?1u:0u;}
   const std::array<uint32_t,4> tag{0x50414c45u,address,count,uint32_t(type)};startup_cache.event(tag);startup_cache.event(raw_palette);
   palette_mirror_dirty=true;
  };
  z.renderer.gpu_rgb555_decode=[this](uint16_t color){++scalar_color_reads;cache_resources();auto cached=startup_cache.lookup(2,color);std::array<uint32_t,3> answer;
   if(cached)answer=*cached;else{native_stream.flush();const std::array<uint32_t,2> input{color,1};answer={on_gpu([&]{return native->compute(palette_decoder,input,1,1).at(0);}),0,0};}
   startup_cache.answer(answer);return answer[0];};
  z.renderer.native_barrier_event=[this](const char* reason){
   if(!std::strcmp(reason,"Framebuffer latch CPU read")){++frame_latch_cpu_reads;return;}
   if(std::strcmp(reason,"Wave RAM write"))return;
   const auto* p=static_cast<const uint32_t*>(z.waveram0_ptr_from_expanded_addr(z.m_zeusbase[0x41]));const auto offset=size_t(p-z.m_waveram.get())*4;
   startup_cache.mark_dirty(uint32_t(offset/4096),uint32_t((offset+7)/4096));
   native_stream.before_write(uint32_t(offset/4096),uint32_t((offset+7)/4096));
   if(!hidden_startup)hd_stream.before_write(uint32_t(offset/4096),uint32_t((offset+7)/4096));++wave_writes;
  };
 }
 ~State(){z.renderer.draw={};z.renderer.gpu_frame_write={};z.renderer.gpu_frame_read={};z.renderer.gpu_palette_load={};z.renderer.gpu_rgb555_decode={};z.renderer.native_barrier_event={};if(resource_worker)resource_worker->stop();on_main([&]{view.reset();hd.reset();ui_classifier.reset();native.reset();});}
 void finish_image(){
  const auto base=z.frame_addr_from_xy(0,0,false);const uint32_t y=render_size.yedge(base/512);
  if(base%512||uint64_t(y)+render_size.height>render_size.storage_rows())throw GraphicsDependency("Invalid visible GPU scanout origin");
  if(image_dirty||y!=view_y){on_gpu([&]{view->render_view_from(*hd,y,crt,view_shader);});image_dirty=false;view_y=y;}
 }
 void set_resolution(InternalResolution mode){
  const auto requested=internal_render_size(mode);
  if(requested.height==render_size.height)return;
  finish_hd_field();
  auto replacement=on_main([&]{
   auto surface=std::make_shared<VulkanTransferSurface>(requested.width,requested.storage_rows(),native->device_context(),requested.buffer_capacity());
   surface->resample_resident_from(*hd,render_size.height,requested.height,resample,resident_copy);
   return surface;
  });
  hd=std::move(replacement);render_size=requested;
  view=on_main([&]{return std::make_shared<VulkanTransferSurface>(requested.width,requested.height,native->device_context());});view_y=~uint32_t(0);
  hd_stream.commands.clear();hd_stream.palettes.clear();hd_stream.versions=RawWaveVersions{};hd_stream.dirty.fill(true);hd_stream.palette_revision=~uint64_t(0);hd_stream.current_palette=0;hd_stream.initialized=true;
  image_dirty=true;++resolution_switches;
 }
 void synchronize_diagnostic_mirror(){
  native_stream.flush();if(mirror_dirty){auto data=on_gpu([&]{return native->read_resident_for_verification();});std::copy_n(data.begin(),native_pixels,z.m_frameColor.get());
   for(uint32_t p=0;p<native_pixels;++p)z.m_frameDepth[p]=int32_t(data[p+native_pixels]);mirror_dirty=false;}
  if(palette_mirror_dirty){auto decoded=on_gpu([&]{return native->compute(palette_decoder,raw_palette,256,256);});std::copy(decoded.begin(),decoded.end(),z.m_pal_table);palette_mirror_dirty=false;}
 }
 uint64_t capture_hd(const std::filesystem::path& path){
  on_gpu([&]{hd->finish_resident_image();});auto data=on_gpu([&]{return hd->read_image_for_verification();});const auto base=z.frame_addr_from_xy(0,0,false);const uint32_t y0=render_size.yedge(base/512);
  if(base%512||y0+render_size.height>render_size.storage_rows())throw GraphicsDependency("Invalid raw Vulkan capture scanout");
  uint64_t hash=14695981039346656037ULL;std::ofstream f(path,std::ios::binary);f<<"P6\n"<<render_size.width<<' '<<render_size.height<<"\n255\n";
  for(uint32_t y=0;y<render_size.height;++y)for(uint32_t x=0;x<render_size.width;++x){const auto c=data[size_t(y+y0)*render_size.width+x];const char rgb[]{char(c>>16),char(c>>8),char(c)};f.write(rgb,3);hash=(hash^(c&0xffffff))*1099511628211ULL;}
  if(!f)throw GraphicsDependency("Raw GPU screenshot write failed");return hash;
 }
};
RawVulkanRenderer::RawVulkanRenderer(PortableZeus& z,const std::filesystem::path& shaders,bool software,bool validation,VulkanDeviceContext context,MainThreadExecutor* owner,InternalResolution mode):state(std::make_unique<State>(z,shaders,software,validation,context,owner,mode)){}
RawVulkanRenderer::~RawVulkanRenderer()=default;
void RawVulkanRenderer::begin_startup_cache(const std::filesystem::path& p){state->begin_startup_cache(p);}
void RawVulkanRenderer::finish_startup_cache(){state->finish_startup_cache();}
void RawVulkanRenderer::flush(){state->finish_image();}
void RawVulkanRenderer::set_crt(bool enabled){if(state->crt!=enabled){state->crt=enabled;state->image_dirty=true;}}
void RawVulkanRenderer::submit_commands(){state->native_stream.flush();state->finish_hd_field();state->on_gpu([&]{state->native->submit_pending();});}
void RawVulkanRenderer::set_internal_resolution(InternalResolution mode){state->set_resolution(mode);}
InternalResolution RawVulkanRenderer::internal_resolution()const{return state->render_size.height==720?InternalResolution::HD720:InternalResolution::FullHD1080;}
void RawVulkanRenderer::synchronize_diagnostic_mirror(){state->synchronize_diagnostic_mirror();}
uint64_t RawVulkanRenderer::capture_hd(const std::filesystem::path& path){return state->capture_hd(path);}
std::shared_ptr<VulkanTransferSurface> RawVulkanRenderer::presentation_surface()const{return state->view;}
void RawVulkanRenderer::report(const std::filesystem::path& path)const{
 state->startup_cache.report(path.parent_path()/"startup_cache.json");
 {std::ofstream f(path.parent_path()/"startup_render.json");f<<"{\"skipped_hidden_HD_draws\":"<<state->skipped_hidden_HD_draws<<",\"skipped_hidden_HD_fills\":"<<state->skipped_hidden_HD_fills<<",\"GPU_seeded_at_ready\":"<<(state->skipped_hidden_HD_draws?"true":"false")<<"}\n";}
 {const auto n=state->native->info(),h=state->hd->info(),v=state->view->info();std::ofstream f(path.parent_path()/"pipeline_cache.json");f<<"{\"loaded_bytes\":"<<n.pipeline_cache_loaded_bytes<<",\"saved_bytes\":"<<n.pipeline_cache_saved_bytes<<",\"pipeline_creation_nanoseconds\":"<<n.pipeline_creation_nanoseconds+h.pipeline_creation_nanoseconds+v.pipeline_creation_nanoseconds<<"}\n";}
 if(state->resource_worker)state->resource_worker->stop();
 const auto a=state->on_gpu([&]{return state->native->info();}),b=state->on_gpu([&]{return state->hd->info();});std::ofstream f(path);
 const auto& n=state->native_stream;const auto& h=state->hd_stream;
 const auto v=state->view->info();
 std::ofstream device_log(path.parent_path()/"vulkan_device.json");device_log<<"{\"backend\":\"Vulkan\",\"device_name\":"<<std::quoted(a.device_name)<<",\"physical_device_type\":"<<a.device_type<<",\"vendor_id\":"<<a.vendor_id<<",\"device_id\":"<<a.device_id<<",\"driver_version\":"<<a.driver_version<<",\"hardware_device\":"<<((a.device_type>=1&&a.device_type<=3)?"true":"false")<<",\"CPU_frame_uploads\":0}\n";device_log.close();

 f<<"{\"queue_lock_wait_nanoseconds\":"<<a.queue_lock_wait_nanoseconds+b.queue_lock_wait_nanoseconds+v.queue_lock_wait_nanoseconds<<",\"Vulkan_operation_wall_nanoseconds\":"<<a.operation_wall_nanoseconds+b.operation_wall_nanoseconds+v.operation_wall_nanoseconds<<",\"Vulkan_operation_calls\":"<<a.operation_calls+b.operation_calls+v.operation_calls<<",\"GPU_batch_limit_flushes\":"<<a.batch_limit_flushes+b.batch_limit_flushes+v.batch_limit_flushes<<",\"recorded_GPU_compute_batches\":"<<a.recorded_compute_batches+b.recorded_compute_batches+v.recorded_compute_batches<<",\"GPU_staging_arena_capacity_flushes\":"<<a.arena_capacity_flushes+b.arena_capacity_flushes+v.arena_capacity_flushes<<",\"maximum_staging_arena_bytes\":"<<std::max({a.maximum_staging_arena_bytes,b.maximum_staging_arena_bytes,v.maximum_staging_arena_bytes})<<",\"view_GPU_submissions\":"<<v.completed_submissions<<",\"inline_resource_pack_jobs\":"<<n.inline_pack_jobs+h.inline_pack_jobs<<",\"worker_resource_pack_jobs\":"<<n.worker_pack_jobs+h.worker_pack_jobs<<",\"resource_packing_wall_nanoseconds\":"<<n.packing_wall_ns+h.packing_wall_ns<<",\"direct_game_thread_GPU_submission\":"<<(state->direct_gpu?"true":"false")<<",\"native_GPU_execution_nanoseconds\":"<<a.gpu_execution_nanoseconds<<",\"HD_GPU_execution_nanoseconds\":"<<b.gpu_execution_nanoseconds<<",\"view_GPU_execution_nanoseconds\":"<<v.gpu_execution_nanoseconds<<",\"GPU_timestamped_submissions\":"<<a.timestamped_submissions+b.timestamped_submissions+v.timestamped_submissions<<",\"queue_submit_CPU_nanoseconds\":"<<a.queue_submit_nanoseconds+b.queue_submit_nanoseconds+v.queue_submit_nanoseconds<<",\"fence_wait_wall_nanoseconds\":"<<a.fence_wait_nanoseconds+b.fence_wait_nanoseconds+v.fence_wait_nanoseconds<<",\"visible_image_width\":"<<state->render_size.width<<",\"visible_image_height\":"<<state->render_size.height<<",\"backend\":\"vulkan_raw_commands\",\"internal_width\":"<<state->render_size.width<<",\"internal_height\":"<<state->render_size.height<<",\"backing_rows\":"<<state->render_size.storage_rows()<<",\"resolution_switches\":"<<state->resolution_switches<<",\"draws\":"<<state->draws<<",\"fills\":"<<state->fills<<",\"batches\":"<<n.batches<<",\"native_batches\":"<<n.batches<<",\"native_GPU_submissions\":"<<a.completed_submissions<<",\"hd_GPU_submissions\":"<<b.completed_submissions<<",\"combined_feedback_reads\":"<<n.combined_feedback_reads<<",\"hd_batches\":"<<h.batches<<",\"native_submission_wall_nanoseconds\":"<<n.submission_wall_ns<<",\"hd_submission_wall_nanoseconds\":"<<h.submission_wall_ns<<",\"wave_resource_upload_bytes_per_target\":"<<n.resource_bytes<<",\"hd_resource_upload_bytes\":"<<h.resource_bytes<<",\"wave_writes\":"<<state->wave_writes<<",\"native_version_pages\":"<<n.saved_wave_pages<<",\"hd_version_pages\":"<<h.saved_wave_pages<<",\"scalar_rgb555_reads\":"<<state->scalar_color_reads<<",\"ui_classification_input_bytes\":"<<state->ui_classification_input_bytes<<",\"ui_metadata_cpu_readbacks\":"<<state->ui_classifier->info().device_readbacks<<",\"render_frame_cpu_readbacks\":0,\"literal_feedback_forwarded_reads\":"<<state->feedback_forwarded_reads<<",\"literal_feedback_GPU_reads\":"<<state->feedback_GPU_reads<<",\"literal_feedback_cache_bytes\":"<<state->feedback.memory_bytes()<<",\"framebuffer_read_commands\":"<<state->frame_reads<<",\"framebuffer_latch_CPU_reads\":"<<state->frame_latch_cpu_reads<<",\"device_framebuffer_reads\":"<<a.device_readbacks<<",\"validation_errors\":"<<a.validation_errors+b.validation_errors+v.validation_errors<<",\"validation_layer\":"<<(a.validation_layer?"true":"false")<<",\"synchronization_validation\":"<<(a.synchronization_validation?"true":"false")<<",\"software_device\":"<<(a.software_device?"true":"false")<<",\"cpu_palette_load_decode\":false,\"cpu_projected_geometry_supplied\":false,\"four_thread_runtime_qualified\":false,\"hardware_fps_qualified\":false}\n";
 if(!f)throw GraphicsDependency("Raw Vulkan report write failed");
}
NativeWorkerStats RawVulkanRenderer::resource_thread_stats()const{return state->resource_worker?state->resource_worker->stats():NativeWorkerStats{};}
