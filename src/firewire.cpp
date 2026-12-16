// license:BSD-3-Clause
// copyright-holders:Ryan Holtz
#include "firewire.hpp"
#include <stdexcept>
#define LOGMASKED(...) ((void)0)
#define COMBINE_DATA(p) (*(p)=(*(p)&~mem_mask)|(data&mem_mask))
void Firewire::reset()
{
	m_version = 0x30313042;
	m_node_address = 0xffff0000;
	m_ctrl = 0x00000000;
	m_int_status = 0x10000000;
	m_int_mask = 0x00000000;
	m_cycle_timer = 0x00000000;
	m_isoch_port_num = 0x00000000;
	m_fifo_ctrl = 0x00000000;
	m_diag_ctrl = 0x00000000;
	m_phy_access = 0x00000000;
	m_atf_status = 0x00000000;
	m_itf_status = 0x00000000;
	m_grf_status = 0x00000000;
 phy.fill(0);phy[0]=3;phy[1]=0x3f;phy[2]=0xa3;phy[3]=4;phy[6]=0x4b;
 cycles=0;reset_deadline=0;reset_high=false;
 link_active=false;link_node=0;link_roster=0;atf.clear();itf.clear();grf.clear();transmit={};link_tx_packets=link_rx_packets=link_rejected=0;
}

void Firewire::phy_reset_w(int state)
{
	if (state)
	{
		set_interrupt(INT_PHRST);
	}
}

void Firewire::set_interrupt(uint32_t bit)
{
	m_int_status |= bit;
	LOGMASKED(LOG_IRQS, "Setting IRQ: %08x\n", bit);
	check_interrupts();
}

void Firewire::check_interrupts()
{
	const uint32_t active_bits = m_int_status & m_int_mask;
	if (active_bits & 0x7fffffff)
		m_int_status |= INT_INT;
	else
		m_int_status &= ~INT_INT;

	const int state = (m_int_status & m_int_mask & INT_INT) ? 1 : 0;
	LOGMASKED(LOG_IRQS, "Active IRQs: %08x, %sing IRQ\n", active_bits, state ? "rais" : "lower");
	m_int_cb(state);
}

void Firewire::reset_tx()
{
 if(link_active){atf.clear();itf.clear();update_fifo_status();}
	set_interrupt(INT_TXRDY);
}

void Firewire::reset_rx()
{
 if(link_active){grf.clear();update_fifo_status();}
}

void Firewire::clear_atf()
{
 if(link_active)atf.clear();
	const uint32_t atf_size = (m_fifo_ctrl & FIFO_CTRL_ATF_SIZE_MASK) >> FIFO_CTRL_ATF_SIZE_SHIFT;
	m_atf_status &= ~(ATF_STATUS_FULL | ATF_STATUS_CONERR | ATF_STATUS_ADRCOUNTER_MASK | ATF_STATUS_ATFSPACE_MASK);
	m_atf_status |= ATF_STATUS_EMPTY;
	m_atf_status |= (atf_size << ATF_STATUS_ATFSPACE_SHIFT);
}

void Firewire::clear_itf()
{
 if(link_active)itf.clear();
	const uint32_t itf_size = (m_fifo_ctrl & FIFO_CTRL_ITF_SIZE_MASK) >> FIFO_CTRL_ITF_SIZE_SHIFT;
	m_itf_status &= ~(ITF_STATUS_FULL | ITF_STATUS_ITFSPACE_MASK);
	m_itf_status |= ITF_STATUS_EMPTY;
	m_itf_status |= (itf_size << ITF_STATUS_ITFSPACE_SHIFT);
}

void Firewire::clear_grf()
{
 if(link_active)grf.clear();
	const uint32_t atf_size = (m_fifo_ctrl & FIFO_CTRL_ATF_SIZE_MASK) >> FIFO_CTRL_ATF_SIZE_SHIFT;
	const uint32_t itf_size = (m_fifo_ctrl & FIFO_CTRL_ITF_SIZE_MASK) >> FIFO_CTRL_ITF_SIZE_SHIFT;
	const uint32_t grf_size = 0x200 - (atf_size + itf_size);
	m_grf_status &= ~(GRF_STATUS_CD | GRF_STATUS_PACCOM | GRF_STATUS_GRFTOTAL_MASK | GRF_STATUS_WRITECOUNT_MASK);
	m_grf_status |= GRF_STATUS_EMPTY;
	m_grf_status |= grf_size << GRF_STATUS_GRFSIZE_SHIFT;
}

uint32_t Firewire::read(offs_t offset)
{
 if(link_active){
  if(offset==0xc0){if(grf.empty())return 0;auto v=grf.front().value;grf.pop_front();update_fifo_status();return v;}
  if(offset==0x04){auto v=m_node_address;m_node_address&=~NODE_ADDR_ACKV;return v;}
 }
	switch (offset)
	{
		case 0x00:
			LOGMASKED(LOG_READS, "%s: TSB12 Version register read: %08x\n", machine().describe_context(), m_version);
			return m_version;
		case 0x04:
			LOGMASKED(LOG_READS, "%s: TSB12 Node Address register read: %08x\n", machine().describe_context(), m_node_address);
			return m_node_address;
		case 0x08:
			LOGMASKED(LOG_READS, "%s: TSB12 Control register read: %08x\n", machine().describe_context(), m_ctrl);
			return m_ctrl;
		case 0x0c:
			LOGMASKED(LOG_READS, "%s: TSB12 Interrupt Status register read: %08x\n", machine().describe_context(), m_int_status);
			return m_int_status;
		case 0x10:
			LOGMASKED(LOG_READS, "%s: TSB12 Interrupt Mask register read: %08x\n", machine().describe_context(), m_int_mask);
			return m_int_mask;
		case 0x14:
			LOGMASKED(LOG_READS, "%s: TSB12 Cycle Timer register read: %08x\n", machine().describe_context(), m_cycle_timer);
			return m_cycle_timer;
		case 0x18:
			LOGMASKED(LOG_READS, "%s: TSB12 Isochronous Receive-Port Number register read: %08x\n", machine().describe_context(), m_isoch_port_num);
			return m_isoch_port_num;
		case 0x1c:
			LOGMASKED(LOG_READS, "%s: TSB12 FIFO Control register read: %08x\n", machine().describe_context(), m_fifo_ctrl);
			return m_fifo_ctrl;
		case 0x20:
			LOGMASKED(LOG_READS, "%s: TSB12 Diagnostic Control register read: %08x\n", machine().describe_context(), m_diag_ctrl);
			return m_diag_ctrl;
		case 0x24:
			LOGMASKED(LOG_READS, "%s: TSB12 Phy-Chip Access register read: %08x\n", machine().describe_context(), m_phy_access);
			return m_phy_access;
		case 0x30:
			LOGMASKED(LOG_READS, "%s: TSB12 Asynchronous Transmit-FIFO (ATF) register read: %08x\n", machine().describe_context(), m_atf_status);
			return m_atf_status;
		case 0x34:
			LOGMASKED(LOG_READS, "%s: TSB12 Isochronous Transmit-FIFO (ITF) register read: %08x\n", machine().describe_context(), m_itf_status);
			return m_itf_status;
		case 0x3c:
			LOGMASKED(LOG_READS, "%s: TSB12 General Receive-FIFO (GRF) register read: %08x\n", machine().describe_context(), m_grf_status);
			return m_grf_status;
		default:
			LOGMASKED(LOG_READS | LOG_UNKNOWNS, "%s: TSB12 Unknown read: %08x\n", machine().describe_context(), offset << 2);
			return 0;
	}
}

void Firewire::write(offs_t offset, uint32_t data, uint32_t mem_mask)
{
 if(link_active){
  if(offset==0x80||offset==0x84||offset==0x8c||offset==0x90||offset==0x94||offset==0x9c){
   if(mem_mask!=0xffffffff){++link_rejected;return;}
   fifo_write(offset>=0x90,(offset&0xf)==0,(offset&0xf)==0xc,data);return;
  }
  if(offset==0x04){m_node_address=(m_node_address&0x7fff)|(data&0xffff8000);return;}
 }
	switch (offset)
	{
		case 0x00:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Version register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			break;
		case 0x04:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Node Address register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			break;
		case 0x08:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Control register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			if (data & CTRL_RSTTX)
			{
				data &= ~CTRL_RSTTX;
				reset_tx();
			}
			if (data & CTRL_RSTRX)
			{
				data &= ~CTRL_RSTRX;
				reset_rx();
			}
			COMBINE_DATA(&m_ctrl);
			break;
		case 0x0c:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Interrupt Status register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			m_int_status &= ~data;
			check_interrupts();
			break;
		case 0x10:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Interrupt Mask register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			COMBINE_DATA(&m_int_mask);
			check_interrupts();
			break;
		case 0x14:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Cycle Timer register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			break;
		case 0x18:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Isochronous Receive-Port Number register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			break;
		case 0x1c:
			LOGMASKED(LOG_WRITES, "%s: TSB12 FIFO Control register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			m_fifo_ctrl &= ~FIFO_CTRL_RW_BITS;
			m_fifo_ctrl |= data & FIFO_CTRL_RW_BITS;
			if (data & FIFO_CTRL_CLRATF)
				clear_atf();
			if (data & FIFO_CTRL_CLRITF)
				clear_itf();
			if (data & FIFO_CTRL_CLRGRF)
				clear_grf();
			break;
		case 0x20:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Diagnostic Control register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			break;
		case 0x24:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Phy-Chip Access register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			if (data & PHY_WRPHY)
			{
				const uint8_t phy_addr = (data & PHY_PHYRGAD_MASK) >> PHY_PHYRGAD_SHIFT;
				const uint8_t phy_data = (data & PHY_PHYRGDATA_MASK) >> PHY_PHYRGDATA_SHIFT;
				m_phy_write_cb(phy_addr, phy_data);
			}
			if (data & PHY_RDPHY)
			{
				const uint8_t phy_addr = (data & PHY_PHYRGAD_MASK) >> PHY_PHYRGAD_SHIFT;
				m_phy_access &= ~PHY_PHYRXAD_MASK;
				m_phy_access |= phy_addr << PHY_PHYRXAD_SHIFT;
				m_phy_access &= ~PHY_PHYRXDATA_MASK;
				m_phy_access |= m_phy_read_cb(phy_addr);

				if (phy_addr == 0)
				{
				}

				m_int_status |= INT_PHYRRX;
				check_interrupts();
			}

			m_phy_access &= ~(PHY_PHYRGAD_MASK | PHY_PHYRGDATA_MASK);
			m_phy_access |= data & (PHY_PHYRGAD_MASK | PHY_PHYRGDATA_MASK);
			break;
		case 0x30:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Asynchronous Transmit-FIFO (ATF) register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			break;
		case 0x34:
			LOGMASKED(LOG_WRITES, "%s: TSB12 Isochronous Transmit-FIFO (ITF) register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			break;
		case 0x3c:
			LOGMASKED(LOG_WRITES, "%s: TSB12 General Receive-FIFO (GRF) register write: %08x & %08x\n", machine().describe_context(), data, mem_mask);
			break;
		default:
			LOGMASKED(LOG_WRITES | LOG_UNKNOWNS, "%s: TSB12 Unknown write: %08x = %08x & %08x\n", machine().describe_context(), offset << 2, data, mem_mask);
			break;
	}
}

void Firewire::advance(uint64_t now){
 cycles=now;
 if(link_active&&(m_ctrl&CTRL_CYTEN)){
  uint64_t ticks=uint64_t((__uint128_t(now)*24576000)/30000000);
  m_cycle_timer=uint32_t(((ticks/(3072*8000))%128)<<25)|uint32_t(((ticks/3072)%8000)<<12)|uint32_t(ticks%3072);
 }
 if(now>=reset_deadline){
  if(!reset_high){reset_high=true;phy_reset_w(1);reset_deadline=now+26266ULL*30;}
  else {reset_high=false;reset_deadline=~uint64_t(0);phy_reset_w(0);}
 }
}
void Firewire::phy_write(unsigned a,uint8_t v){
 switch(a){
 case 1:phy[1]=v&~0x40;break;
 case 13:case 14:phy[a]=v;break;
 case 15:if(v&0x80){v&=~0x80;reset_high=false;reset_deadline=cycles;}phy[15]=v;break;
 default:break;
 }
}
uint64_t Firewire::digest()const{
 uint64_t h=14695981039346656037ULL;
 auto mix=[&](uint64_t v){for(unsigned i=0;i<8;++i){h=(h^uint8_t(v>>(i*8)))*1099511628211ULL;}};
 for(uint32_t v:{m_version,m_node_address,m_ctrl,m_int_status,m_int_mask,m_cycle_timer,m_isoch_port_num,m_fifo_ctrl,m_diag_ctrl,m_phy_access,m_atf_status,m_itf_status,m_grf_status})mix(v);
 for(auto v:phy)mix(v);mix(cycles);mix(reset_deadline);mix(reset_high);return h;
}

// TI SLLS332A sections 3.3 and 4: normal first/continue/update FIFO
// aliases, packet tokens, and asynchronous transmit-to-receive framing.
void Firewire::configure_link(bool active,unsigned node,unsigned roster){
 if(node>3)throw std::invalid_argument("Cabinet ID must be 0 through 3");
 link_active=active;link_node=node;link_roster=active?roster:0;atf.clear();itf.clear();grf.clear();
 if(active){
  // PHY register zero and the link node register must agree on the root.
  // The guest takes different enumeration paths based on PHY bit 1.
  const bool root=node==0;
  phy[0]=uint8_t((node<<2)|1|(root?2:0));
  m_node_address=0xffc00000|(node<<16)|(root?NODE_ADDR_ROOT:0);
  update_fifo_status();
 }
}
bool Firewire::valid_packet(bool iso,std::span<const uint32_t> w){
 if(w.empty()||w.size()>511)return false;
 if(iso)return w.size()==1+((w[0]>>16)+3)/4;
 if(w.size()<3)return false;unsigned t=(w[0]>>4)&15;
 switch(t){
 case 0:case 6:return w.size()==4;
 case 2:case 4:return w.size()==3;
 case 5:return w.size()==4;
 case 1:case 7:case 9:case 11:return w.size()>=4&&w.size()==4+((w[3]>>16)+3)/4;
 default:return false;
 }
}
void Firewire::update_fifo_status(){
 unsigned a=(m_fifo_ctrl&FIFO_CTRL_ATF_SIZE_MASK)>>FIFO_CTRL_ATF_SIZE_SHIFT;
 unsigned i=(m_fifo_ctrl&FIFO_CTRL_ITF_SIZE_MASK)>>FIFO_CTRL_ITF_SIZE_SHIFT;
 m_atf_status=(atf.empty()?ATF_STATUS_EMPTY:0)|(atf.size()>=a?ATF_STATUS_FULL:0)|unsigned(a>=atf.size()?a-atf.size():0);
 m_itf_status=(itf.empty()?ITF_STATUS_EMPTY:0)|(itf.size()>=i?ITF_STATUS_FULL:0)|unsigned(i>=itf.size()?i-itf.size():0);
 unsigned capacity=a+i<=512?512-a-i:0;
 m_grf_status=(grf.empty()?GRF_STATUS_EMPTY:0)|(capacity<<GRF_STATUS_GRFSIZE_SHIFT)|(unsigned(grf.size())<<GRF_STATUS_GRFTOTAL_SHIFT);
 if(!grf.empty()&&grf.front().token){m_grf_status|=GRF_STATUS_CD|GRF_STATUS_PACCOM|((grf.front().value>>8)&511);}
 if(grf.empty())m_int_status&=~INT_RXDTA;else m_int_status|=INT_RXDTA;
 check_interrupts();
}
void Firewire::fifo_write(bool iso,bool first,bool update,uint32_t value){
 auto& fifo=iso?itf:atf;unsigned capacity=iso?(m_fifo_ctrl&FIFO_CTRL_ITF_SIZE_MASK):((m_fifo_ctrl&FIFO_CTRL_ATF_SIZE_MASK)>>FIFO_CTRL_ATF_SIZE_SHIFT);
 if(first)fifo.clear();
 if((!first&&fifo.empty())||fifo.size()>=capacity||fifo.size()>=511){++link_rejected;set_interrupt(iso?INT_ITBADF:INT_ATBADF);return;}
 fifo.push_back(value);update_fifo_status();if(!update)return;
 bool valid=valid_packet(iso,fifo)&&bool(m_ctrl&(iso?CTRL_TXIEN:CTRL_TXAEN));
 bool accepted=valid&&transmit&&transmit(iso,fifo,cycles);
 if(accepted)++link_tx_packets;else ++link_rejected;
 fifo.clear();update_fifo_status();
 if(!iso){m_node_address=(m_node_address&~NODE_ADDR_ATACK_MASK)|(uint32_t(accepted?1:16)<<NODE_ADDR_ATACK_SHIFT)|NODE_ADDR_ACKV;set_interrupt(INT_ACKRCV);}
 set_interrupt(INT_TXRDY);
 if(!valid)set_interrupt(iso?INT_ITBADF:INT_ATBADF);
}
Firewire::Receive Firewire::ingest_packet(bool iso,std::span<const uint32_t> w,unsigned source_node){
 if(!link_active||source_node>3||!(link_roster&(1u<<source_node))||source_node==link_node||!valid_packet(iso,w)){++link_rejected;return Receive::Ignored;}
 if(!(m_ctrl&(iso?CTRL_RXIEN:CTRL_RXAEN)))return Receive::Ignored;
 unsigned t=iso?10:((w[0]>>4)&15);
 if(!iso){unsigned dest=w[1]>>16;if(dest!=0xffff&&dest!=(0xffc0|link_node))return Receive::Ignored;}
 else {
  unsigned channel=(w[0]>>8)&63;
  bool port1=(m_ctrl&CTRL_IRP1EN)&&channel==((m_isoch_port_num>>24)&63);
  bool port2=(m_ctrl&CTRL_IRP2EN)&&channel==((m_isoch_port_num>>16)&63);
  if(!port1&&!port2)return Receive::Ignored;
 }
 unsigned a=(m_fifo_ctrl&FIFO_CTRL_ATF_SIZE_MASK)>>FIFO_CTRL_ATF_SIZE_SHIFT,i=m_fifo_ctrl&FIFO_CTRL_ITF_SIZE_MASK;
 unsigned capacity=a+i<=512?512-a-i:0;
 if(w.size()+1>capacity){++link_rejected;set_interrupt(INT_SNTRJ);return Receive::Ignored;}
 if(grf.size()>capacity-w.size()-1)return Receive::Busy;
 // MSB-first bit numbers in TI's register diagrams. Tokens include count,
 // complete flag, tcode and local ACK, never remote-supplied status bits.
 uint32_t token=0x00100000|(uint32_t(w.size())<<8)|(t<<4)|(iso?0:1);
 grf.push_back({token,true});
 if(iso){grf.push_back({(w[0]&~0xf0u)|0xa0u,false});for(unsigned n=1;n<w.size();++n)grf.push_back({w[n],false});}
 else {
  grf.push_back({(w[1]&0xffff0000)|(w[0]&0xffff),false});
  grf.push_back({((0xffc0|source_node)<<16)|(w[1]&0xffff),false});
  for(unsigned n=2;n<w.size();++n)grf.push_back({w[n],false});
 }
 ++link_rx_packets;update_fifo_status();return Receive::Accepted;
}
bool Firewire::receive_packet(bool iso,std::span<const uint32_t> words,unsigned source_node){
 const auto result=ingest_packet(iso,words,source_node);
 if(result==Receive::Busy){++link_rejected;set_interrupt(INT_SNTRJ);}
 return result==Receive::Accepted;
}
