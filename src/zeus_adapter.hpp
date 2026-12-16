// Adapted from Aaron Giles's BSD-3-Clause MAME Zeus II source.
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#define WAVERAM0_WIDTH 1024
#define WAVERAM0_HEIGHT 2048
#define WAVERAM1_WIDTH 512
#define WAVERAM1_HEIGHT 1024
#define WAVERAM_BLOCK0(n) (static_cast<void*>(m_waveram.get()+2*(n)))
#define WAVERAM_READ32(p,n) (static_cast<const uint32_t*>(p)[n])
#define WAVERAM_WRITE32(p,n,v) (static_cast<uint32_t*>(p)[n]=(v))
struct GraphicsDependency:std::runtime_error {explicit GraphicsDependency(const char* what):std::runtime_error(what){}};
struct rectangle {int min_x=0,max_x=511,min_y=0,max_y=399;rectangle()=default;rectangle(int a,int b,int c,int d):min_x(a),max_x(b),min_y(c),max_y(d){}};
struct RendererSeam {
 uint64_t barriers=0,palette_revision=0;
 std::function<void(const uint32_t*,uint32_t,int)> draw;
 std::function<void(uint32_t,uint32_t,int32_t,uint8_t)> presentation_write;
 std::function<void(uint32_t,uint32_t,uint32_t,int32_t)> presentation_clear;
 std::function<void(const char*)> barrier_event;
 std::function<void(const char*)> native_barrier_event;
 std::function<void(uint32_t,uint32_t,uint32_t,int32_t,uint8_t,bool)> gpu_frame_write;
 std::function<std::array<uint32_t,3>(uint32_t)> gpu_frame_read;
 std::function<void(const void*,uint32_t,uint32_t,int)> gpu_palette_load;
 std::function<uint32_t(uint16_t)> gpu_rgb555_decode;
 void wait(const char* reason){++barriers;if(barrier_event)barrier_event(reason);if(native_barrier_event)native_barrier_event(reason);}
 void invalidate_palette(){++palette_revision;}
 void zeus2_draw_quad(const uint32_t* data,uint32_t texture,int log){
  if(!draw)throw GraphicsDependency("Vulkan rasterizer adapter required");draw(data,texture,log);
 }
};
#include "display_timing.hpp"
struct TimerSeam {
 uint64_t now=0,deadline=~uint64_t(0);
 void adjust(uint64_t delta){deadline=now+delta;}
};
struct attotime {static uint64_t from_usec(unsigned n){return uint64_t(n)*30;}};
class PortableZeus {
public:
 using offs_t=uint32_t;
 enum system_t { THEGRID,CRUSNEXO,MWSKINS };
 system_t m_system=CRUSNEXO;
	uint32_t m_zeusbase[0x80];
	uint32_t m_renderRegs[0x50];

	rectangle zeus_cliprect;

	int m_palSize;
	float zeus_matrix[3][3];
	float zeus_trans[4];
	float zeus_light[3];
	uint32_t zeus_texbase;
	int zeus_quad_size;
	bool m_useZOffset;

	std::unique_ptr<uint32_t[]> m_waveram;
	std::unique_ptr<uint32_t[]> m_frameColor;
	std::unique_ptr<int32_t[]> m_frameDepth;
	uint32_t m_pal_table[0x100];
	uint32_t m_ucode[0x200];
	// Destroy the renderer before the Wave RAM used by queued callbacks.
	RendererSeam renderer;RendererSeam* poly=&renderer;
	uint32_t m_curUCodeSrc;
	uint32_t m_curPalTableSrc;
	uint32_t m_texmodeReg;


 uint8_t log_fifo=0;
 uint32_t zeus_fifo[20]{};
 uint8_t zeus_fifo_words=0;
 uint32_t m_fill_color=0;
 int32_t m_fill_depth=0;
 int m_yScale=0;
 bool m_atlantis=false;
 int yoffs=0x1dc000,texel_width=256;
 float zbase=32.0f;
 DisplaySeam display;
 TimerSeam fifo_timer,blank_timer;
 TimerSeam* int_timer=&fifo_timer;
 TimerSeam* vblank_timer=&blank_timer;
 std::function<void(unsigned,bool)> irq_sink;
 uint64_t blank_index=0,display_revision=0,irq0_clear=~uint64_t(0);
 PortableZeus(){
  m_waveram=std::make_unique<uint32_t[]>(WAVERAM0_WIDTH*WAVERAM0_HEIGHT*2);
  m_frameColor=std::make_unique<uint32_t[]>(WAVERAM1_WIDTH*WAVERAM1_HEIGHT*2);
  m_frameDepth=std::make_unique<int32_t[]>(WAVERAM1_WIDTH*WAVERAM1_HEIGHT*2);reset();
 }
 void reset(){
  std::memset(m_zeusbase,0,sizeof(m_zeusbase));std::memset(m_renderRegs,0,sizeof(m_renderRegs));
  std::memset(m_pal_table,0,sizeof(m_pal_table));std::memset(m_ucode,0,sizeof(m_ucode));
  std::memset(zeus_matrix,0,sizeof(zeus_matrix));std::memset(zeus_trans,0,sizeof(zeus_trans));std::memset(zeus_light,0,sizeof(zeus_light));
  m_curUCodeSrc=m_curPalTableSrc=m_texmodeReg=m_palSize=zeus_texbase=zeus_quad_size=0;
  m_useZOffset=false;zeus_fifo_words=0;m_fill_color=0;m_fill_depth=0;m_yScale=0;
  display=DisplaySeam{};fifo_timer=TimerSeam{};blank_timer=TimerSeam{};renderer.barriers=renderer.palette_revision=0;
  blank_index=display_revision=0;irq0_clear=~uint64_t(0);
 }
 uint64_t next_blank()const{
  return display.next_start_cycle;
 }
 void advance(uint64_t cycles){
  display.cycles=cycles;fifo_timer.now=blank_timer.now=cycles;
  display_revision=display.revision;
  for(;;){
   uint64_t blank=next_blank();
   uint64_t event=std::min({blank,irq0_clear,fifo_timer.deadline});
   if(event>cycles)break;
   if(!irq_sink)throw GraphicsDependency("Zeus CPU IRQ adapter required");
   if(event==irq0_clear){irq_sink(0,false);irq0_clear=~uint64_t(0);}
   if(event==blank){display.begin_blank();irq_sink(0,true);irq0_clear=event+1;++blank_index;}
   if(event==fifo_timer.deadline){irq_sink(2,true);fifo_timer.deadline=~uint64_t(0);}
  }
 }
 DisplaySeam& screen(){return display;}
 template<class... Args> static void logerror(const char*,Args...){}
 template<class... Args> static void popmessage(const char*,Args...){}
 static float convert_float(uint32_t v){
  int32_t man=int32_t(v<<8);int8_t exp=int32_t(v)>>24;
  if(!man&&exp==-128)return 0;
  uint32_t e=uint32_t(int(exp)+127)<<23;
  uint32_t ieee=man>=0?e+uint32_t(man>>8):0x80000000u+e+((uint32_t(-int64_t(man))>>8)&0xffffff);
  return std::bit_cast<float>(ieee);
 }
 uint32_t zeus2_r(offs_t offset);
 void zeus2_w(offs_t offset,uint32_t data);
 void zeus2_register32_w(offs_t offset,uint32_t data,int logit);
 void zeus2_register_update(offs_t offset,uint32_t oldval,int logit);
 void zeus2_pointer_write(uint8_t which,uint32_t value,int logit);
 uint32_t contiguous_wave_blocks(const void* source)const;
 void load_pal_table(void* source,uint32_t control,int type,int logit);
 void load_ucode(void* source,uint32_t control,int logit);
 bool zeus2_fifo_process(const uint32_t* data,int words);
 void zeus2_draw_model(uint32_t address,uint16_t count,int logit);
 static void log_fifo_command(const uint32_t*,int,const char*){}
 static void print_fifo_command(const uint32_t*,int,const char*){}
	inline uint32_t frame_addr_from_xy(uint32_t x, uint32_t y, bool render)
	{
		uint32_t addr;
		if (render) {
			// Rendering is y location
			addr = m_renderRegs[0x4] << (9 + m_yScale);
		}
		else {
			// y.16:x.16 row/col
			// Ignore col for now
			addr = m_zeusbase[0x38] >> (16 - 9 - 2 * m_yScale);
		}
		//uint32_t addr = render ? frame_addr_from_phys_addr(m_renderRegs[0x4] << (15 + m_yScale))
		//  : frame_addr_from_phys_addr((m_zeusbase[0x38] >> 1) << (m_yScale << 1));
		addr += (y << (9 + m_yScale)) + x;
		return addr;
	}

	// Convert 0xRRRRCCCC to frame buffer address
	//inline uint32_t frame_addr_from_expanded_addr(uint32_t addr)
	//{
	//  return (((addr & 0x3ff0000) >> (16 - 9 + 1)) | (addr & 0x1ff)) << 1;
	//}

	// Convert Physical 0xRRRRCCCC to frame buffer address
	// Based on address reg 51 (no scaling)
	inline uint32_t frame_addr_from_phys_addr(uint32_t physAddr)
	{
		uint32_t addr = (((physAddr & 0x3ff0000) >> (16 - 9)) | (physAddr & 0x1ff)) << 1;
		return addr;
	}

	// Read from frame buffer
	inline void frame_read()
	{
		uint32_t addr = frame_addr_from_phys_addr(m_zeusbase[0x51]);
        if(renderer.gpu_frame_read){auto value=renderer.gpu_frame_read(addr);m_zeusbase[0x58]=value[0];m_zeusbase[0x59]=value[1];m_zeusbase[0x5a]=value[2];}
        else{m_zeusbase[0x58] = m_frameColor[addr];m_zeusbase[0x59] = m_frameColor[addr + 1];m_zeusbase[0x5a] = uint32_t(m_frameDepth[addr]);}
		if (m_zeusbase[0x5e] & 0x40)
		{
			m_zeusbase[0x51]++;
			m_zeusbase[0x51] += (m_zeusbase[0x51] & 0x200) << 7;
			m_zeusbase[0x51] &= ~0xfe00;
		}
	}

	// Write to frame buffer
	inline void frame_write()
	{
		uint32_t addr = frame_addr_from_phys_addr(m_zeusbase[0x51]);
        if(renderer.gpu_frame_write){
            uint8_t first=(m_zeusbase[0x57]&1)?1:0;
            if(!(m_zeusbase[0x5e]&0x20)&&(m_zeusbase[0x57]&0x10))first|=2;
            if(first)renderer.gpu_frame_write(addr,1,m_zeusbase[0x58],int32_t(m_zeusbase[0x5a]),first,false);
            if(m_zeusbase[0x57]&4)renderer.gpu_frame_write(addr+1,1,m_zeusbase[(m_zeusbase[0x5e]&0x20)?0x5a:0x59],0,1,false);
        }else{
		if (m_zeusbase[0x57] & 0x1)
			m_frameColor[addr] = m_zeusbase[0x58];
		if (m_zeusbase[0x5e] & 0x20) {
			if (m_zeusbase[0x57] & 0x4)
				m_frameColor[addr + 1] = m_zeusbase[0x5a];
		} else
		{
			if (m_zeusbase[0x57] & 0x4)
				m_frameColor[addr + 1] = m_zeusbase[0x59];
			if (m_zeusbase[0x57] & 0x10)
				*(uint32_t*)&m_frameDepth[addr] = m_zeusbase[0x5a];
		}

        if(renderer.presentation_write){
            uint8_t first=(m_zeusbase[0x57]&1)?1:0;
            if(!(m_zeusbase[0x5e]&0x20)&&(m_zeusbase[0x57]&0x10))first|=2;
            if(first)renderer.presentation_write(addr,m_frameColor[addr],m_frameDepth[addr],first);
            if(m_zeusbase[0x57]&4)renderer.presentation_write(addr+1,m_frameColor[addr+1],m_frameDepth[addr+1],1);
        }
        }

		if (m_zeusbase[0x5e] & 0x40)
		{
			m_zeusbase[0x51]++;
			m_zeusbase[0x51] += (m_zeusbase[0x51] & 0x200) << 7;
			m_zeusbase[0x51] &= ~0xfe00;
		}
	}

	inline void *waveram0_ptr_from_expanded_addr(uint32_t addr)
	{
		uint32_t blocknum = (addr % WAVERAM0_WIDTH) + ((addr >> 16) % WAVERAM0_HEIGHT) * WAVERAM0_WIDTH;
		return WAVERAM_BLOCK0(blocknum);
	}

	[[maybe_unused]] inline void *waveram0_ptr_from_texture_addr(uint32_t addr, int width)
	{
		uint32_t blocknum = ((addr & ~1) * width) / 8;
		return WAVERAM_BLOCK0(blocknum);
	}

	inline uint32_t conv_rgb555_to_rgb32(uint16_t color)
	{
		if(renderer.gpu_rgb555_decode)return renderer.gpu_rgb555_decode(color);
		return ((color & 0x7c00) << 9) | ((color & 0x3e0) << 6) | ((color & 0x1f) << 3);
	}

	inline uint32_t conv_rgb565_to_rgb32(uint16_t color)
	{
		return ((color & 0x7c00) << 9) | ((color & 0x3e0) << 6) | ((color & 0x8000) >> 5) | ((color & 0x1f) << 3);
	}
	inline uint32_t conv_rgb332_to_rgb32(uint8_t color)
	{
		uint32_t result;
		result =  ((((color) >> 0) & 0xe0) | (((color) >> 3) & 0x1c) | (((color) >> 6) & 0x03)) << 16;
		result |= ((((color) << 3) & 0xe0) | (((color) >> 0) & 0x1c) | (((color) >> 3) & 0x03)) << 8;
		result |= ((((color) << 6) & 0xc0) | (((color) << 4) & 0x30) | (((color) << 2) & 0x0c) | (((color) << 0) & 0x03)) << 0;
		return result;
	}


};
