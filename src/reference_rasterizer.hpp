// license:BSD-3-Clause
// copyright-holders:Aaron Giles
// Zeus command projection and triangle setup from the supplied rasterizer.
// Production coverage/shading is Vulkan; the CPU rasterizer is reference-only.
#pragma once
#include "zeus_adapter.hpp"
#include "presentation_surface.hpp"
#include "model_anchor_reference.hpp"
#include <cmath>
#include <limits>
#include <cstdlib>

struct ReferenceVertex {float x=0,y=0;float p[4]{};};
struct ReferenceExtent {
 int32_t startx=0,stopx=0;
 struct Parameter {float start=0,dpdx=0;} param[4];
};
struct ReferenceTriangle {
 int ymin=0,ymax=0,xmin=0,xmax=0;
 float x1=0,y1=0,x2=0,y2=0,dx12=0,dx13=0,dx23=0;
 float start[4]{},dx[4]{},dy[4]{};
};
struct ReferencePolyData {
 const void* texbase=nullptr;
 const uint32_t* palette=nullptr;
 uint32_t target_base=0,target_stride=0;
 uint16_t texwidth=0;
 uint32_t solid_color=0,srcAlpha=0,dstAlpha=0;
 int32_t zbuf_min=0,depth_tolerance=0;
 bool depth_test_enable=false,depth_write_enable=false,depth_clear_enable=false;
 uint32_t sampler_mode=0,sampler_flags=0;
};
template<class T> struct ReferenceSlot {
 T value{};T& next(){return value;}T& last(){return value;}
};
class ReferenceRasterizer {
public:
 using vertex_t=ReferenceVertex;
 using extent_t=ReferenceExtent;
 using zeus2_poly_extra_data=ReferencePolyData;
 PortableZeus* m_state;
 bool m_palette_dirty=true;
 uint64_t palette_revision=~uint64_t(0),quads=0,triangles=0,pixels=0;
 ReferenceSlot<ReferencePolyData> objects;
 ReferenceSlot<std::array<uint32_t,256>> m_palettes;
 std::unique_ptr<PresentationSurface> presentation;
 bool presentation_pass=false,presentation_hud=false,presentation_gpu_only=false;
 bool native_gpu_only=false;
 uint64_t native_cpu_shaded_pixels=0;
 uint64_t cpu_raster_scanlines=0;
 std::function<void(int,const ReferenceVertex*,const ReferencePolyData&,uint32_t)> native_quad_probe;
 std::function<void(int32_t,const ReferenceExtent&,const ReferencePolyData&,int32_t,int32_t)> native_span_probe;
 std::function<void(const ReferenceTriangle&,const ReferencePolyData&)> native_triangle_probe,presentation_triangle_probe;
 // Independent, read-only geometry diagnostics; these never replace drawing.
 std::function<void(const uint32_t*,uint32_t)> raw_geometry_probe;
 std::function<void(int,const ReferenceVertex*)> projected_geometry_probe;
 std::function<void(const ReferenceTriangle&)> prepared_geometry_probe;
 std::function<void(int,const ReferenceVertex*)> high_geometry_probe;
 std::function<void(const ReferenceTriangle&)> prepared_high_geometry_probe;
 std::function<void(int,const ReferenceVertex*,const ReferencePolyData&,uint32_t)> quad_probe;
 std::function<void(int32_t,const ReferenceExtent&,const ReferencePolyData&,int32_t,int32_t)> span_probe;
 std::function<void(uint32_t,uint32_t,uint32_t,int32_t,uint8_t)> frame_probe;
#ifdef CRUISN_SAMPLING_PROBE
 std::function<void(int32_t,int32_t,int32_t,int32_t)> sampling_probe;
#endif
 void enable_presentation(){
  if(presentation)return;
  presentation=std::make_unique<PresentationSurface>(*m_state);
  m_state->renderer.presentation_write=[this](uint32_t a,uint32_t c,int32_t z,uint8_t mask){if(frame_probe)frame_probe(a,1,c,z,mask);presentation->write(a,c,z,mask);};
  m_state->renderer.presentation_clear=[this](uint32_t a,uint32_t n,uint32_t c,int32_t z){if(frame_probe)frame_probe(a,n,c,z,3);presentation->clear(a,n,c,z,m_state->frame_addr_from_xy(0,0,true));};
 }
 uint32_t* color_data(){return presentation_pass?presentation->color.data():m_state->m_frameColor.get();}
 int32_t* depth_data(){return presentation_pass?presentation->depth.data():m_state->m_frameDepth.get();}
 struct render_delegate {
  std::function<void(int32_t,const extent_t&,const ReferencePolyData&,int)> callback;
  render_delegate()=default;
  template<class Method> render_delegate(Method method,ReferenceRasterizer* self){
   callback=[=](int32_t y,const extent_t& e,const ReferencePolyData& o,int t){(self->*method)(y,e,o,t);};
  }
  void operator()(int32_t y,const extent_t& e,const ReferencePolyData& o,int t)const{callback(y,e,o,t);}
 };
 explicit ReferenceRasterizer(PortableZeus& state):m_state(&state){
  state.renderer.draw=[this](const uint32_t* data,uint32_t texture,int log){
   if(raw_geometry_probe)raw_geometry_probe(data,texture);
   if(palette_revision!=m_state->renderer.palette_revision){m_palette_dirty=true;palette_revision=m_state->renderer.palette_revision;}
   ++quads;zeus2_draw_quad(data,texture,log);
  };
 }
 ~ReferenceRasterizer(){m_state->renderer.draw={};m_state->renderer.presentation_write={};m_state->renderer.presentation_clear={};}
 ReferenceRasterizer(const ReferenceRasterizer&)=delete;
 ReferenceRasterizer& operator=(const ReferenceRasterizer&)=delete;
 auto& object_data(){return objects;}
 void zeus2_draw_quad(const uint32_t* data,uint32_t texture,int log);
 template<auto GetTexel,bool Blend,bool ColorKey=false,auto GetAlpha=nullptr,bool Solid=false>
 void render_poly(int32_t scanline,const extent_t& extent,const ReferencePolyData& object,int threadid);
 template<int Params> void render_triangle_fan(const rectangle& clip,const render_delegate& draw,int count,const vertex_t* vertices){
  for(int i=2;i<count;++i)render_triangle<Params>(clip,draw,vertices[0],vertices[i-1],vertices[i]);
 }
 template<int Params> void render_triangle(const rectangle&,const render_delegate&,const vertex_t&,const vertex_t&,const vertex_t&);
 bool uniform_screen_texture(int,const vertex_t*,uint32_t)const;
 void render_presentation(const rectangle& clip,const render_delegate& draw,int numverts,const vertex_t* vertices,uint32_t texture_descriptor){
        if(objects.value.target_stride!=PresentationSurface::native_pitch||m_state->m_yScale!=0)
            throw GraphicsDependency("Unsupported high-resolution render stride");
        const auto saved_base=objects.value.target_base,saved_stride=objects.value.target_stride;
        const float ox=float(saved_base%PresentationSurface::native_pitch);
        // The observed race HUD is submitted in screen space at exactly z=0.
        // Move whole existing quads by their anchor; do not widen their artwork.
        bool screen_space=true;
        bool flat_depth=true;
        float xmin=vertices[0].x,xmax=xmin,ymin=vertices[0].y,ymax=ymin;
        for(int i=0;i<numverts;++i){
            screen_space&=vertices[i].p[0]==0.0f;
            flat_depth&=vertices[i].p[0]==vertices[0].p[0];
            xmin=std::min(xmin,vertices[i].x);xmax=std::max(xmax,vertices[i].x);
            ymin=std::min(ymin,vertices[i].y);ymax=std::max(ymax,vertices[i].y);
        }
        const float center=(xmin+xmax)*0.5f;
        const float margin=PresentationSurface::side_extension;
        // Optional read-only diagnostic: capture one actual car-stat material.
        static const char* export_path=std::getenv("CRUISN_MATERIAL_EXPORT");
        static bool exported=false;
        if(export_path&&!exported&&screen_space&&(texture_descriptor&3)==1&&(texture_descriptor&0x180)&&
           xmin>=235&&xmax<=450&&ymin>=50&&ymax<=110&&m_state->display.cycles>=1110000000ULL){
            const std::filesystem::path directory(export_path);std::filesystem::create_directories(directory);
            const auto* first=reinterpret_cast<const char*>(objects.value.texbase);
            const auto* wave=reinterpret_cast<const char*>(m_state->m_waveram.get());
            const auto offset=first-wave;
            constexpr size_t wave_bytes=WAVERAM0_WIDTH*WAVERAM0_HEIGHT*8ULL;
            if(offset<0||size_t(offset)>=wave_bytes)throw GraphicsDependency("Material export texture out of bounds");
            const size_t bytes=std::min(size_t(131072),wave_bytes-size_t(offset));
            std::ofstream texture(directory/"texture.bin",std::ios::binary);texture.write(first,bytes);
            std::ofstream palette(directory/"palette.bin",std::ios::binary);palette.write(reinterpret_cast<const char*>(objects.value.palette),256*4);
            float u0=1e9f,u1=-1e9f,v0=1e9f,v1=-1e9f;
            const float bias=std::bit_cast<int16_t>(uint16_t(texture_descriptor>>16));
            for(int i=0;i<numverts;++i){
                const float u=vertices[i].p[1]/vertices[i].p[3]/256,v=vertices[i].p[2]/vertices[i].p[3]/256-bias;
                u0=std::min(u0,u);u1=std::max(u1,u);v0=std::min(v0,v);v1=std::max(v1,v);
            }
            std::ofstream material(directory/"material.txt");material<<texture_descriptor<<' '<<objects.value.texwidth<<' '<<u0<<' '<<u1<<' '<<v0<<' '<<v1<<'\n';
            std::ofstream metadata(directory/"capture.json");metadata<<"{\"cycles\":"<<m_state->display.cycles<<",\"texture_byte_offset\":"<<offset<<",\"bytes\":"<<bytes<<",\"x\":"<<xmin<<",\"y\":"<<ymin<<",\"screen_space\":true}\n";
            if(!texture||!palette||!material||!metadata)throw GraphicsDependency("Material export failed");
            exported=true;
        }
        presentation_hud=screen_space;
        if(screen_space)++presentation->hud_draws;else ++presentation->world_draws;
        // Observed menu backplanes are opaque, constant-depth rectangles that
        // cover the full original viewport. Cover the wider canvas uniformly;
        // foreground logos, text, icons and the race HUD retain their scale.
        const bool full_viewport=flat_depth&&
            xmin>=-1&&xmin<=1&&xmax>=511&&xmax<=513&&
            ymin>=-1&&ymin<=1&&ymax>=399&&ymax<=401;
        // TRANS SELECT and the attract crossfade share this additive backplane
        // format. The high descriptor word is a V offset; blend alpha animates.
        const bool additive_menu_backdrop=full_viewport&&!screen_space&&
            m_state->m_renderRegs[0x14]==0x4062&&m_state->m_renderRegs[0x40]==0x20202&&
            (texture_descriptor&0xffff)==0x5d&&
            std::abs(vertices[0].p[0]-33751.2f)<1.0f;
        const bool backdrop=(full_viewport&&!screen_space&&
            m_state->m_renderRegs[0x14]==0x4000&&m_state->m_renderRegs[0x40]==0)||additive_menu_backdrop;
        // The panoramic sky pass precedes the race HUD. Recognize that pass
        // per render target so zero-depth menu lettering stays centered.
        const bool sky=flat_depth&&!screen_space&&m_state->m_renderRegs[0x14]==0x4ca1&&
            std::abs(vertices[0].p[0]-33751.2f)<1.0f;
        // A loading/menu image can crossfade over an already rendered race.
        // It covers the canvas but must not reset that race's HUD anchors.
        const bool scene_backdrop=backdrop&&!(additive_menu_backdrop&&(uint8_t(presentation->scene(saved_base))&2)!=0);
        presentation->note_scene(saved_base,scene_backdrop,sky);
        // Original RECORD TIME caption, observed before all result-panel parts.
        // Match its atlas footprint as well as descriptor/control; individual
        // digits use the same descriptor but a different UV footprint.
        bool result_caption=false;
        if(screen_space&&texture_descriptor==0x21011du&&m_state->m_renderRegs[0x14]==0x4062&&m_state->m_renderRegs[0x40]==0&&xmax>0&&xmin<512&&ymax>0&&ymin<400){
            float u0=1e9f,u1=-1e9f,v0=1e9f,v1=-1e9f;
            for(int i=0;i<numverts;++i){float u=vertices[i].p[1]/vertices[i].p[3]/256,v=vertices[i].p[2]/vertices[i].p[3]/256;u0=std::min(u0,u);u1=std::max(u1,u);v0=std::min(v0,v);v1=std::max(v1,v);}
            result_caption=std::abs(u0-1)<.01f&&std::abs(u1-190)<.01f&&std::abs(v0-33)<.01f&&std::abs(v1-59)<.01f;
        }
        if(result_caption)presentation->note_results(saved_base);
        const bool race=(uint8_t(presentation->scene(saved_base))&2)!=0;
        const float model_center=screen_space&&presentation->scene(saved_base)==PresentationSurface::Scene::Race?reference_model_anchor_x(*m_state,center):center;
        const float anchor=screen_space&&presentation->scene(saved_base)==PresentationSurface::Scene::Race?(model_center<160?-margin:model_center>352?margin:0):0;
        // Exotica's fade uses a small uniform palette-texture patch rather
        // than a solid primitive. Verify all bilinear taps in that footprint
        // before extending it; never widen a nonuniform image as a fade.
        const bool uniform_texture=full_viewport&&uniform_screen_texture(numverts,vertices,texture_descriptor);
        const bool overlay=full_viewport&&((texture_descriptor&0xc00)==0xc00||uniform_texture);
        if(full_viewport){
            static const char* path=std::getenv("CRUISN_FULLSCREEN_TRACE");
            if(path){
                static std::ofstream log(path);static bool header=false;
                if(!header){log<<"cycles,depth,pixel_alu,texture,scene,backdrop,overlay,src_alpha,dst_alpha,depth_control,texture_base,u0,v0,u1,v1,u2,v2,u3,v3,uniform_texture\n";header=true;}
                log<<m_state->display.cycles<<','<<vertices[0].p[0]<<','<<m_state->m_renderRegs[0x40]<<','<<texture_descriptor
                   <<','<<int(presentation->scene(saved_base))<<','<<backdrop<<','<<overlay<<','<<objects.value.srcAlpha<<','<<objects.value.dstAlpha
                   <<','<<m_state->m_renderRegs[0x14]<<','<<m_state->zeus_texbase;
                for(int i=0;i<4;++i)log<<','<<vertices[i].p[1]/vertices[i].p[3]<<','<<vertices[i].p[2]/vertices[i].p[3];
                log<<','<<uniform_texture<<'\n';
            }
        }
        const float width=float(PresentationSurface::width),height=float(PresentationSurface::height);
        float sx=PresentationSurface::scale_x,sy=PresentationSurface::scale_y;
        const int page_top=int(saved_base/PresentationSurface::native_pitch*PresentationSurface::height/400);
        const float page_x=ox*sx,page_y=float(page_top);
        float source_x=0,source_y=0,dest_x=page_x+margin+anchor,dest_y=page_y;
        if(overlay){
            sx=width/(xmax-xmin);sy=height/(ymax-ymin);
            source_x=xmin;source_y=ymin;dest_x=page_x;
        }else if(backdrop){
            const float cover=width/((xmax-xmin)*sx);
            sx*=cover;sy*=cover;source_x=(xmin+xmax)*.5f;source_y=(ymin+ymax)*.5f;
            dest_x=page_x+width*.5f;dest_y=page_y+height*.5f;
        }else if(!screen_space&&race){
            sx*=4.0f/3.0f;sy*=4.0f/3.0f;source_x=256;source_y=400;
            dest_x=page_x+width*.5f;dest_y=page_y+height;
        }
        if(backdrop)++presentation->backdrops;
        const auto map_x=[&](float x){return (x-source_x)*sx+dest_x;};
        const auto map_y=[&](float y){return (y-source_y)*sy+dest_y;};
        vertex_t high[8];
        for(int i=0;i<numverts;++i){
            high[i]=vertices[i];high[i].x=map_x(vertices[i].x);high[i].y=map_y(vertices[i].y);
        }
        rectangle high_clip(clip.min_x<=0?0:int(std::floor(map_x(clip.min_x))),
                            clip.max_x>=511?int(width)-1:int(std::ceil(map_x(clip.max_x+1)))-1,
                            std::max(int(std::floor(page_y)),int(std::floor(map_y(clip.min_y)))),
                            std::min(int(std::ceil(page_y+height)),int(std::ceil(map_y(clip.max_y+1))))-1);
        if(!screen_space&&race&&!overlay&&!backdrop){
            const int lower=std::max(clip.min_y*4-400,0)*int(height);
            const int upper=std::max((clip.max_y+1)*4-400,0)*int(height);
            high_clip.min_y=page_top+lower/1200;
            high_clip.max_y=std::min(page_top+int(height),page_top+(upper+1199)/1200)-1;
        }
        if(clip.min_y<=0)high_clip.min_y=int(std::floor(page_y));
        if(clip.max_y>=399)high_clip.max_y=int(std::ceil(page_y+height))-1;
        const auto scene=presentation->scene(saved_base);
        const uint32_t control=m_state->m_renderRegs[0x14];
        const bool panel=flat_depth&&vertices[0].p[0]>=33000.0f&&vertices[0].p[0]<33750.0f&&
            (control==0x4000||control==0x1000);
        if((scene==PresentationSurface::Scene::Menu||
            (scene==PresentationSurface::Scene::Unknown&&panel)||
            (scene==PresentationSurface::Scene::Results&&(screen_space||panel)))&&!backdrop&&!overlay){
            high_clip.min_x=std::max(high_clip.min_x,int(std::ceil(margin)));
            high_clip.max_x=std::min(high_clip.max_x,int(std::floor(width-margin))-1);
        }
        high_clip.min_x=std::max(high_clip.min_x,0);high_clip.max_x=std::min(high_clip.max_x,int(PresentationSurface::width)-1);
        high_clip.min_y=std::max(high_clip.min_y,0);high_clip.max_y=std::min(high_clip.max_y,int(PresentationSurface::storage_rows)-1);
        objects.value.target_base=0;objects.value.target_stride=PresentationSurface::width;presentation_pass=true;
        if(high_geometry_probe)high_geometry_probe(numverts,high);
        if(quad_probe)quad_probe(numverts,high,objects.value,saved_base);
        try{render_triangle_fan<4>(high_clip,draw,numverts,high);}
        catch(...){presentation_pass=false;objects.value.target_base=saved_base;objects.value.target_stride=saved_stride;throw;}
        presentation_pass=false;objects.value.target_base=saved_base;objects.value.target_stride=saved_stride;
 }
 template<int Params> static int zclip_if_less(int count,const vertex_t* vertices,vertex_t* out,float near_plane);
 static int32_t round_coordinate(float value){
  if(value>=float(std::numeric_limits<int32_t>::max()))return std::numeric_limits<int32_t>::max();
  float integral=std::floor(value);
  if(integral<float(std::numeric_limits<int32_t>::min()))return std::numeric_limits<int32_t>::min();
  return int32_t(integral)+((value-integral>0.5f)?1:0);
 }
 static uint8_t get_texel_4bit_2x2(const void*,int,int,int);
 static uint8_t get_texel_8bit_2x2(const void*,int,int,int);
 static uint8_t get_texel_8bit_4x2(const void*,int,int,int);
 static uint8_t get_texel_8bit_2x2_alpha(const void*,int,int,int);
 static uint8_t get_alpha_8bit_2x2_alpha(const void*,int,int,int);
 static uint32_t get_rgb555(const void*,int,int,int);
};
