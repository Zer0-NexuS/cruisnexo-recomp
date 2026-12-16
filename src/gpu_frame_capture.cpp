#include "gpu_frame_capture.hpp"
#include "reference_rasterizer.hpp"
#include <map>
#include <chrono>

struct GpuFrameCapture::State {
 using Job=std::array<uint32_t,16>;
 struct Texture {std::vector<uint64_t> versions;uint32_t word_offset;};
 ReferenceRasterizer& raster;PortableZeus& zeus;std::filesystem::path output;
 uint64_t start,begin_cycles=0,revision=0;bool armed=false,active=false,finished=false;
 uint32_t base=0,first_row=0,material=0,clear_color=0,clear_depth=0;
 uint64_t spans=0,quads=0;
 std::array<uint64_t,4096> pages{};
 std::vector<uint32_t> data;
 std::array<std::vector<Job>,1080> rows;
 std::map<std::pair<uint32_t,uint32_t>,std::vector<Texture>> textures;
 std::map<std::array<uint32_t,256>,uint32_t> palettes;
 std::vector<uint64_t> schedule;size_t capture_index=0;
 std::ofstream diagnostic;
 Consumer consumer;
 bool guest=false;
 uint32_t width=1920,height=1080;
 uint64_t processed_batches=0;
 uint64_t peak_bytes=0;
 double process_seconds=0;
 unsigned events=0;
 State(ReferenceRasterizer& r,std::filesystem::path path,uint64_t cycles,std::vector<uint64_t> additional,Consumer process={},bool native=false):raster(r),zeus(*r.m_state),output(std::move(path)),start(cycles),consumer(std::move(process)),guest(native){
  if(guest){
   width=512;height=400;raster.native_gpu_only=true;
   raster.native_quad_probe=[this](int n,const ReferenceVertex* v,const ReferencePolyData& p,uint32_t target){quad(n,v,p,target);};
   raster.native_span_probe=[this](int32_t y,const ReferenceExtent& e,const ReferencePolyData&,int32_t z,int32_t dz){span(y,e,z,dz);};
   raster.native_triangle_probe=[this](const ReferenceTriangle& t,const ReferencePolyData& p){triangle(t,p);};
   zeus.renderer.native_barrier_event=[this](const char* reason){
    // Textures are snapshotted before Wave RAM changes. All framebuffer
    // consumers and CPU writes must observe the completed Vulkan work.
    if(!std::strcmp(reason,"Wave RAM write")){wave_write();return;}
    // Ucode loads and REND_WAIT do not read framebuffer memory in this
    // adapter. Material/texture snapshots already preserve their ordering.
    // Draining to host here would submit once per primitive/ucode change.
    if(!std::strcmp(reason,"UCODE_LOAD")||!std::strcmp(reason,"REND_WAIT"))return;
    if(active)finish();
   };
   return;
  }
  schedule.push_back(cycles);
  for(auto next:additional){if(next<=schedule.back())throw std::invalid_argument("GPU frame schedule must increase");schedule.push_back(next);}
  if(!consumer){std::filesystem::create_directories(output);diagnostic.open(output/"events.csv");diagnostic<<"cycles,address,count,channels,render_base\n";}
  else raster.presentation_gpu_only=true;
  if(consumer)raster.presentation_triangle_probe=[this](const ReferenceTriangle& t,const ReferencePolyData& p){triangle(t,p);};
  raster.quad_probe=[this](int n,const ReferenceVertex* v,const ReferencePolyData& p,uint32_t target){quad(n,v,p,target);};
  raster.span_probe=[this](int32_t y,const ReferenceExtent& e,const ReferencePolyData&,int32_t z,int32_t dz){span(y,e,z,dz);};
  raster.frame_probe=[this](uint32_t a,uint32_t n,uint32_t c,int32_t z,uint8_t channels){write(a,n,c,z,channels);};
  zeus.renderer.barrier_event=[this](const char* reason){
   if(finished)return;
   if(!std::strcmp(reason,"render page change")){
    if(active)finish();
    else if(zeus.display.cycles>=start&&raster.presentation)armed=true;
    return;
   }
   if(!active||std::strcmp(reason,"Wave RAM write"))return;
   wave_write();
  };
 }
 void wave_write(){
  auto* p=static_cast<const char*>(zeus.waveram0_ptr_from_expanded_addr(zeus.m_zeusbase[0x41]));
  auto offset=size_t(p-reinterpret_cast<const char*>(zeus.m_waveram.get()));
  ++revision;for(size_t page=offset/4096;page<=(offset+7)/4096;++page)pages.at(page)=revision;
 }
 ~State(){
  if(guest){raster.native_quad_probe={};raster.native_span_probe={};raster.native_triangle_probe={};zeus.renderer.native_barrier_event={};raster.native_gpu_only=false;return;}
  raster.presentation_triangle_probe={};
  raster.quad_probe={};raster.span_probe={};raster.frame_probe={};zeus.renderer.barrier_event={};if(consumer)raster.presentation_gpu_only=false;
 }
 void begin(uint32_t target){
  if((!guest&&!raster.presentation)||target%512)throw GraphicsDependency("GPU capture has unsupported render origin");
  if(guest){
   if(zeus.m_yScale||raster.objects.value.target_stride!=512||zeus.zeus_cliprect.max_y<0||zeus.zeus_cliprect.max_y>=1080)
    throw GraphicsDependency("Unsupported Vulkan guest framebuffer layout");
   height=uint32_t(zeus.zeus_cliprect.max_y+1);
   if(uint64_t(target)+uint64_t(width)*height>WAVERAM1_WIDTH*WAVERAM1_HEIGHT*2ULL)throw GraphicsDependency("Vulkan guest framebuffer bounds");
  }
  active=true;armed=false;base=target;first_row=guest?0:PresentationSurface::yedge(base/512);begin_cycles=zeus.display.cycles;
  data.assign(16,0);data[5]=uint32_t(data.size());
  for(uint32_t y=0;y<height;++y){auto* p=guest?zeus.m_frameColor.get()+base+size_t(y)*width:raster.presentation->color.data()+size_t(y+first_row)*width;data.insert(data.end(),p,p+width);}
  data[6]=uint32_t(data.size());
  for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x)data.push_back(uint32_t(guest?zeus.m_frameDepth[base+size_t(y)*width+x]:raster.presentation->depth[size_t(y+first_row)*width+x]));
 }
 uint32_t palette(const uint32_t* source){
  std::array<uint32_t,256> values{};std::copy_n(source,256,values.begin());
  auto found=palettes.find(values);if(found!=palettes.end())return found->second;
  uint32_t offset=uint32_t(data.size());data.insert(data.end(),values.begin(),values.end());palettes.emplace(values,offset);return offset;
 }
 uint32_t texture(const ReferencePolyData& object,int n,const ReferenceVertex* vertices){
  float umax=0,vmax=0;
  for(int i=0;i<n;++i){
   if(!(vertices[i].p[3]>0))throw GraphicsDependency("GPU capture has invalid reciprocal depth");
   float u=vertices[i].p[1]/vertices[i].p[3]/256,v=vertices[i].p[2]/vertices[i].p[3]/256;
   if(!std::isfinite(u)||!std::isfinite(v)||u>16777216||v>16777216)throw GraphicsDependency("GPU capture has unbounded UVs");
   umax=std::max(umax,u);vmax=std::max(vmax,v);
  }
  const uint64_t x=uint64_t(std::ceil(umax))+2,y=uint64_t(std::ceil(vmax))+2,w=object.texwidth;
  uint64_t end=0;
  switch(object.sampler_mode){
   case 0:end=(y/4)*(w*4)+((x/4)<<3)+((y&3)<<1)+((x/2)&1)+1;break;
   case 1:end=(y/2)*(w*2)+((x/4)<<3)+((y&1)<<2)+(x&3)+1;break;
   case 2:end=(y/4)*(w*4)+((x/2)<<3)+((y&3)<<1)+(x&1)+1;break;
   default:end=((y/2)*(w*2)+((x/2)<<2)+((y&1)<<1)+(x&1))*2+2;break;
  }
  auto byte_offset=static_cast<const char*>(object.texbase)-reinterpret_cast<const char*>(zeus.m_waveram.get());
  constexpr uint64_t memory_bytes=WAVERAM0_WIDTH*WAVERAM0_HEIGHT*8ULL;
  if(byte_offset<0||uint64_t(byte_offset)>=memory_bytes)throw GraphicsDependency("GPU texture base out of range");
  const uint32_t required=uint32_t((std::min(end,memory_bytes-uint64_t(byte_offset))+3)/4);
  const uint32_t length=std::min(std::bit_ceil(std::max(required,1024u)),uint32_t((memory_bytes-uint64_t(byte_offset))/4));
  const uint32_t first=uint32_t(byte_offset)/4096,last=(uint32_t(byte_offset)+length*4-1)/4096;
  std::vector<uint64_t> versions(pages.begin()+first,pages.begin()+last+1);
  auto& candidates=textures[{uint32_t(byte_offset),length}];
  for(const auto& saved:candidates)if(saved.versions==versions)return saved.word_offset;
  const uint32_t offset=uint32_t(data.size());const auto* words=static_cast<const uint32_t*>(object.texbase);
  data.insert(data.end(),words,words+length);candidates.push_back({std::move(versions),offset});return offset;
 }
 void quad(int n,const ReferenceVertex* vertices,const ReferencePolyData& object,uint32_t target){
  if(guest&&active&&height!=uint32_t(zeus.zeus_cliprect.max_y+1))finish();
  if(consumer&&active&&target!=base)finish();
  if(consumer&&!active)begin(target);
  if(armed&&!active)begin(target);
  if(!active||target!=base)return;
  std::array<uint32_t,18> item{};
  if(object.sampler_mode!=5)item[0]=texture(object,n,vertices);
  if(object.sampler_mode<4)item[1]=palette(object.palette);
  item[3]=object.texwidth;item[4]=object.sampler_mode;item[5]=(object.sampler_flags>>1)&1;
  item[6]=!guest&&raster.presentation_hud;item[7]=object.srcAlpha;item[8]=object.dstAlpha;item[9]=object.sampler_flags&1;
  item[10]=object.solid_color;item[12]=object.depth_test_enable;item[13]=object.depth_write_enable;
  item[14]=object.depth_clear_enable;item[15]=uint32_t(std::max(object.zbuf_min,0)-object.depth_tolerance);
  item[16]=uint32_t(0xffffff-object.depth_tolerance);
  material=uint32_t(data.size());data.insert(data.end(),item.begin(),item.end());++quads;
 }
 void span(int32_t y,const ReferenceExtent& extent,int32_t z,int32_t dz){
  if(!active||zeus.frame_addr_from_xy(0,0,true)!=base)return;
  y-=int32_t(first_row);if(y<0||uint32_t(y)>=height)return;
  Job job{};job[0]=uint32_t(extent.startx);job[1]=uint32_t(extent.stopx);job[2]=material;job[3]=uint32_t(z);job[4]=uint32_t(dz);
  for(unsigned i=0;i<3;++i){job[5+i]=std::bit_cast<uint32_t>(extent.param[i+1].start);job[8+i]=std::bit_cast<uint32_t>(extent.param[i+1].dpdx);}
  rows[size_t(y)].push_back(job);++spans;
 }
 void triangle(const ReferenceTriangle& t,const ReferencePolyData& object){
  if(!active||zeus.frame_addr_from_xy(0,0,true)!=base)throw GraphicsDependency("Vulkan triangle has no material/target");
  const uint32_t offset=uint32_t(data.size());
  for(float value:{t.x1,t.y1,t.x2,t.y2,t.dx12,t.dx13,t.dx23})data.push_back(std::bit_cast<uint32_t>(value));
  data.push_back(uint32_t(t.xmin));data.push_back(uint32_t(t.xmax));
  for(unsigned p=0;p<4;++p){data.push_back(std::bit_cast<uint32_t>(t.start[p]));data.push_back(std::bit_cast<uint32_t>(t.dx[p]));data.push_back(std::bit_cast<uint32_t>(t.dy[p]));}
  data.push_back(uint32_t(object.depth_tolerance));
  for(int y=std::max(t.ymin,int(first_row));y<std::min(t.ymax,int(first_row+height));++y){
   Job job{};job[2]=material;job[11]=2;job[15]=offset;job[14]=first_row;
   rows[size_t(y)-first_row].push_back(job);++spans;
  }
 }
 void fill(uint32_t y0,uint32_t y1,uint32_t x0,uint32_t x1,uint32_t color,int32_t depth,uint8_t channels){
  for(uint32_t y=std::max(y0,first_row);y<std::min(y1,first_row+1080);++y){
   Job job{};job[0]=x0;job[1]=x1;job[11]=1;job[12]=color;job[13]=uint32_t(depth);job[14]=channels;
   rows[y-first_row].push_back(job);
  }
 }
 void write(uint32_t address,uint32_t count,uint32_t color,int32_t depth,uint8_t channels){
  if(finished)return;
  if(!consumer&&zeus.display.cycles>=start&&events++<40)diagnostic<<zeus.display.cycles<<','<<address<<','<<count<<','<<unsigned(channels)<<','<<zeus.frame_addr_from_xy(0,0,true)<<'\n'<<std::flush;
  if(consumer&&!active)begin(zeus.frame_addr_from_xy(0,0,true));
  if(armed&&!active)begin(zeus.frame_addr_from_xy(0,0,true));
  if(!active)return;
  while(count){
   uint32_t x=address%512,y=address/512;
   if(!x&&count>=512){
    uint32_t native_rows=count/512;
    uint32_t top=PresentationSurface::yedge(y),bottom=PresentationSurface::yedge(y+native_rows);
    if(channels==3)raster.presentation->expand_world_clear(y,y+native_rows,zeus.frame_addr_from_xy(0,0,true),top,bottom);
    fill(top,bottom,0,1920,color,depth,channels);
    address+=native_rows*512;count-=native_rows*512;
   }else{
    uint32_t length=std::min(count,512-x);
    fill(PresentationSurface::yedge(y),PresentationSurface::yedge(y+1),PresentationSurface::xedge(x),PresentationSurface::xedge(x+length),color,depth,channels);
    address+=length;count-=length;
   }
  }
 }
 void finish(){
  if(!spans&&!consumer)throw GraphicsDependency("GPU frame capture contains no geometry");
  const uint32_t table=uint32_t(data.size());data.resize(data.size()+height*2);
  for(uint32_t y=0;y<height;++y){
   data[table+y*2]=uint32_t(data.size());data[table+y*2+1]=uint32_t(rows[y].size());
   for(const auto& job:rows[y])data.insert(data.end(),job.begin(),job.end());
  }
  data[0]=width;data[1]=height;data[2]=table;data[3]=clear_color;data[4]=clear_depth;
  if(consumer){
   const auto started=std::chrono::steady_clock::now();
   peak_bytes=std::max(peak_bytes,uint64_t(data.size())*4);
   auto result=consumer(data);
   process_seconds+=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
   if(result.size()!=size_t(width)*height*2)throw GraphicsDependency("GPU frame consumer returned invalid dimensions");
   for(uint32_t y=0;y<height;++y){
    const size_t source=size_t(y)*width,target=guest?base+source:size_t(y+first_row)*width;
    auto* color=guest?zeus.m_frameColor.get():raster.presentation->color.data();
    auto* depth=guest?zeus.m_frameDepth.get():raster.presentation->depth.data();
    std::copy_n(result.data()+source,width,color+target);
    for(uint32_t x=0;x<width;++x)depth[target+x]=int32_t(result[size_t(width)*height+source+x]);
   }
   ++processed_batches;active=false;armed=false;reset();return;
  }
  std::vector<uint32_t> expected(1920*1080*2);
  for(uint32_t y=0;y<1080;++y){
   const size_t source=size_t(y+first_row)*1920,target=size_t(y)*1920;
   std::copy_n(raster.presentation->color.data()+source,1920,expected.data()+target);
   for(uint32_t x=0;x<1920;++x)expected[1920*1080+target+x]=uint32_t(raster.presentation->depth[source+x]);
  }
  const auto directory=schedule.size()>1?output/("frame_"+std::to_string(capture_index)):output;
  std::filesystem::create_directories(directory);
  std::ofstream input(directory/"input.bin",std::ios::binary);input.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()*4));
  std::ofstream reference(directory/"expected.bin",std::ios::binary);reference.write(reinterpret_cast<const char*>(expected.data()),std::streamsize(expected.size()*4));
  std::ofstream image(directory/"expected.ppm",std::ios::binary);image<<"P6\n1920 1080\n255\n";
  for(size_t i=0;i<1920*1080;++i){auto c=expected[i];const char rgb[3]{char(c>>16),char(c>>8),char(c)};image.write(rgb,3);}
  std::ofstream legacy(directory/"legacy.ppm",std::ios::binary);legacy<<"P6\n512 400\n255\n";
  for(size_t i=0;i<512*400;++i){auto c=zeus.m_frameColor[base+i];const char rgb[3]{char(c>>16),char(c>>8),char(c)};legacy.write(rgb,3);}
  std::ofstream meta(directory/"capture.json");meta<<"{\"width\":1920,\"height\":1080,\"native_base\":"<<base<<",\"begin_cycles\":"<<begin_cycles
   <<",\"end_cycles\":"<<zeus.display.cycles<<",\"quads\":"<<quads<<",\"spans\":"<<spans<<",\"input_words\":"<<data.size()
   <<",\"texture_windows\":"<<textures.size()<<",\"palettes\":"<<palettes.size()<<",\"wave_write_epochs\":"<<revision<<"}\n";
  if(!input||!reference||!image||!legacy||!meta)throw GraphicsDependency("GPU frame capture write failed");
  active=false;armed=false;
  if(++capture_index==schedule.size()){finished=true;return;}
  start=schedule[capture_index];reset();
 }
 void reset(){
  data.clear();textures.clear();palettes.clear();pages.fill(0);revision=0;spans=quads=0;
  for(auto& row:rows)row.clear();
 }
};

GpuFrameCapture::GpuFrameCapture(ReferenceRasterizer& raster,std::filesystem::path path,uint64_t start,std::vector<uint64_t> additional):state(std::make_unique<State>(raster,std::move(path),start,std::move(additional))){}
GpuFrameCapture::GpuFrameCapture(ReferenceRasterizer& raster,Consumer consumer,bool guest):state(std::make_unique<State>(raster,std::filesystem::path{},0,std::vector<uint64_t>{},std::move(consumer),guest)){}
GpuFrameCapture::~GpuFrameCapture()=default;
bool GpuFrameCapture::complete()const{return state->finished;}
void GpuFrameCapture::flush(){if(state->consumer&&state->active)state->finish();}
uint64_t GpuFrameCapture::batches()const{return state->processed_batches;}
double GpuFrameCapture::processing_seconds()const{return state->process_seconds;}
uint64_t GpuFrameCapture::peak_packet_bytes()const{return state->peak_bytes;}
