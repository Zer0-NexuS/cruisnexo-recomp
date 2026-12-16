#include "cabinet_link.hpp"
#include "lobby_selection.hpp"
#include "lobby_route.hpp"
#include "lobby_browser.hpp"
#include "build_identity.hpp"
#include "recomp_hostkit/crypto.hpp"
#include "recomp_hostkit/udp.hpp"
#include "recomp_hostkit/service.hpp"
#include "recomp_hostkit/json.hpp"
#include <sodium.h>
#include <algorithm>
#include <array>
#include <bit>
#include <deque>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
using namespace rhk::net;
namespace {
constexpr unsigned fragment_words=96,max_words=512,max_fragments=6,window=32;
constexpr uint64_t gap_grace_ms=8,repair_spacing_ms=12,duplicate_ack_spacing_ms=8;
constexpr unsigned redundancy_min_rtt_ms=24,redundancy_rate=250,redundancy_burst=12;
constexpr uint64_t race_silence_timeout_ms=20000,delivery_timeout_ms=20000,buffered_timeout_ms=30000;
constexpr uint64_t receive_feedback_interval_ms=250;
constexpr uint64_t max_id=(uint64_t(1)<<40)-1;
Key game_key(){
 if(sodium_init()<0)throw std::runtime_error("Cannot initialize network encryption");
 // Protocol, native ROM identity and rules all participate in admission. No ROM
 // bytes or secrets are sent. A different executable revision cannot join.
 std::string s="CEX-CABINET/9|"+std::string(cruisn_build_id)+
 "|c52563cc72334e44dc6fd941161018061b481510113db5e23d6c7c58272ccfb9"
 "|b58212225cb270b3aa6c662edfe9da8bff3587ce2d0253f7b4dd39ba7d66593b"
 "|0ceae1c09e36daab4bd4084a3a0f9c0f8f94ae2bdd18f668f5f7be233fe0f1ba"
 "|4a94e69b518cb44ce9b66706e5069fa842066e459fd2bd2bc2f3252d95d0bd51";
 return hash32({reinterpret_cast<const u8*>(s.data()),s.size()});
}
struct Budget {
 unsigned tokens=256;uint64_t last=0,remainder=0;
 bool take(uint64_t now,unsigned rate,unsigned capacity){
  if(now>=last){const auto delta=std::min<uint64_t>(now-last,1000);remainder+=delta*rate;
   tokens=std::min<unsigned>(capacity,tokens+unsigned(remainder/1000));remainder%=1000;last=now;}
  if(!tokens)return false;--tokens;return true;
 }
};
Packet message(u8 kind,uint64_t id=0,unsigned index=0,unsigned count=0,unsigned total=0,
               uint64_t cycles=0,bool iso=false,std::span<const uint32_t> words={},unsigned source=0){
 Packet p;Writer w(p);w.u32v(0x4c584543);w.u8v(1);w.u8v(kind);w.u8v(iso);w.u8v(u8(source));
 w.u64v(id);w.u16v(index);w.u16v(count);w.u16v(total);w.u16v(unsigned(words.size()));w.u64v(cycles);
 for(auto v:words)w.u32v(v);if(!w.valid())throw std::logic_error("Cabinet message overflow");return p;
}
struct Part {u8 kind=0;uint64_t id=0,cycles=0;unsigned index=0,count=0,total=0,source=0;bool iso=false;std::vector<uint32_t> words;};
bool parse(std::span<const u8> bytes,Part& p){
 if(bytes.size()<32||bytes.size()>32+4*fragment_words)return false;
 Reader r(bytes);if(r.u32v()!=0x4c584543||r.u8v()!=1)return false;
 p.kind=r.u8v();unsigned flags=r.u8v();p.source=r.u8v();if(flags>1||p.source>3)return false;p.iso=flags;
 p.id=r.u64v();p.index=r.u16v();p.count=r.u16v();p.total=r.u16v();unsigned n=r.u16v();p.cycles=r.u64v();
 if(p.kind==1||p.kind==16){
  if(!p.id||p.id>max_id||!p.total||p.total>max_words||!p.count||p.count>max_fragments||
     p.count!=(p.total+fragment_words-1)/fragment_words)return false;
  if(p.kind==16){
   if(p.count<2||p.index!=p.count||n!=fragment_words)return false;
  }else if(p.index>=p.count||n!=std::min(fragment_words,p.total-p.index*fragment_words))return false;
  if(bytes.size()!=32+4*n)return false;
  p.words.resize(n);for(auto& v:p.words)v=r.u32v();
 }else if(p.kind==15){
  if(!p.id||p.id>max_id||p.index>=(1u<<max_fragments)||p.count||p.total||
     n||p.cycles||flags||p.source||bytes.size()!=32)return false;
 }else if((p.kind>=2&&p.kind<=14)||p.kind==17){
  if(p.index||p.count||p.total||n||p.cycles||flags||p.source||bytes.size()!=32)return false;
  switch(p.kind){
   case 2:case 17:if(!p.id||p.id>max_id)return false;break;
   case 3:case 4:if(p.id>max_id)return false;break;
   case 5:case 6:case 10:case 11:if(p.id<3||p.id>15||!(p.id&1))return false;break;
   case 7:if(p.id>1)return false;break;
   case 14:if(p.id>=16384)return false;break;
   default:if(p.id)return false;
  }
 }else return false;
 return r.done();
}
}
struct CabinetLink::State {
 mutable std::recursive_mutex mutex;
 std::condition_variable_any wake_pump;
 struct Failure {
  unsigned seat=0,attempts=0;
  uint64_t silence_ms=0,oldest_id=0,oldest_age_ms=0,rtt_ms=0;
  std::size_t incoming=0,unsent=0,reassembly=0;
  bool remote_buffered=false;
 };
 std::optional<Failure> failure;
 CabinetLinkInfo info;
 Udp udp;
 Relay relay;
 Directory directory,leaderboard;
 std::filesystem::path profile_path;
 Key profile_key{};
 std::string player_name;
 bool result_submitted=false;
 std::string directory_origin,service_origin;
 bool public_admission=false,automatic=false,relay_admitted=false;
 bool direct_room=false;
 lobby_route::Probe route;
 lobby_route::Stun stun;
 bool internet_join=false;
 std::string directory_result;
 std::string traversal_result;
 std::vector<Endpoint> join_addresses;
 unsigned direct_roster=0,direct_ready=0,direct_boot=0;
 uint64_t direct_snapshot=0;

 Endpoint broker;
 Key secret{},game=game_key();
 std::unique_ptr<lobby_browser::Identity> lobby_identity;
 lobby_browser::Browser browser{game};
 std::optional<Key> expected_host;
 SessionId id{};
 uint64_t now=0,last_register=0,connect_started=0;
 u16 local_peer=0;
 uint64_t start_deadline=0,start_retry=0,start_requested_at=0;
 unsigned starting_roster=0;
 bool committed=false,start_consumed=false,local_boot_ready=false;
 Budget handshake_budget;
 std::deque<CabinetPacket> incoming;

 struct Peer {
  State& owner;
  CabinetLinkInfo& info=owner.info;
  uint64_t& now=owner.now;
  std::deque<CabinetPacket>& incoming=owner.incoming;
  unsigned node;
  Endpoint peer,candidate;
  std::array<Endpoint,2> alternate_paths{};
  bool initiator,connected=false,ready=false,boot_ready=false,boot_ack=false,direct=false,start_ack=false,commit_ack=false;
  std::unique_ptr<Ephemeral> ephemeral;
  std::unique_ptr<Channel> channel;
  Packet hello,welcome;
  uint64_t last_hello=0,last_received=0,last_ping=0,last_ready=0,last_probe=0,last_direct_received=0,last_boot=0,last_roster=0,last_ready_sequence=0;
  unsigned published_roster=0;
  uint64_t next_send=1,next_receive=1,highest_sent=0,acknowledged_receive=0;
  uint64_t gap_id=0,gap_due=0,ping_id=0,ping_time=0,rtt_ms=0,rtt_variation_ms=0;
  Budget traffic_budget,protection_budget{redundancy_burst};
  uint64_t last_ack_ms=0,reported_buffered=0,last_buffered_report=0;
  bool repeat_ack=false;
  struct Out {CabinetPacket packet;uint64_t last=0,first=0,buffered_until=0;unsigned attempts=0;};
  using Parity=std::array<uint32_t,fragment_words>;
  struct Assembly {
   CabinetPacket packet;
   unsigned count=0,mask=0;
   std::optional<Parity> parity;
  };
  std::map<uint64_t,Out> outgoing;
  std::map<uint64_t,Assembly> assemblies;

  Peer(State& owner,unsigned node,Endpoint address):owner(owner),node(node),peer(address),initiator(owner.info.node>node){
   if(initiator){
    ephemeral=std::make_unique<Ephemeral>();
    hello=make_hello(owner.id,owner.secret,*ephemeral,Role::Player,owner.game,random_id());
   }
  }
  bool wire(const Packet& p){
   if(info.relayed&&direct&&candidate.valid()&&owner.udp.send(candidate,p.view()))return true;
   return info.relayed?owner.relay.send(u16(peer.address),p.view()):owner.udp.send(peer,p.view());
  }
  bool udp_control(u8 kind){
   if(!channel||!candidate.valid())return false;
   return owner.udp.send(candidate,channel->seal(message(kind).view()).view());
  }
  bool sealed(const Packet& p){return channel&&wire(channel->seal(p.view()));}
 static unsigned fragments(const CabinetPacket& p){return unsigned((p.words.size()+fragment_words-1)/fragment_words);}
 void transmit(uint64_t n,Out& out,unsigned present=0){
  const auto& p=out.packet;
  const unsigned count=fragments(p),source=owner.direct_room&&info.hosting?p.source:0;
  const bool protect=!out.attempts&&rtt_ms>=redundancy_min_rtt_ms&&(!info.relayed||direct)&&
                     protection_budget.take(now,redundancy_rate,redundancy_burst);
  Parity parity;
  if(protect&&count>1)parity.fill(0);
  for(unsigned i=0;i<count;++i){
   if(present&(1u<<i))continue;
   const auto start=i*fragment_words;
   const auto words=std::span<const uint32_t>(p.words).subspan(start,std::min<std::size_t>(fragment_words,p.words.size()-start));
   const auto packet=message(1,n,i,count,p.words.size(),p.guest_cycles,p.isochronous,words,source);
   sealed(packet);
   if(protect&&count==1){
    if(sealed(packet))++info.protection_datagrams;
   }else if(protect){
    for(std::size_t word=0;word<words.size();++word)parity[word]^=words[word];
   }
  }
  if(protect&&count>1&&sealed(message(16,n,count,count,p.words.size(),p.guest_cycles,p.isochronous,parity,source)))
   ++info.protection_datagrams;
  if(out.attempts++)++info.retransmitted;
  out.last=now;if(out.attempts==1)out.first=now;
  highest_sent=std::max(highest_sent,n);
 }
 uint64_t retry_ms()const{
  return rtt_ms?std::clamp(rtt_ms+3*rtt_variation_ms+4,uint64_t(24),uint64_t(700)):150;
 }
 void acknowledge(uint64_t id){
  if(id>highest_sent){reject();return;}
  outgoing.erase(outgoing.begin(),outgoing.upper_bound(id));
 }
 void observe_pong(uint64_t id){
  if(!id||id!=ping_id||!ping_time||now<ping_time)return;
  const auto sample=now-ping_time;ping_time=0;
  if(!sample||sample>2000)return;
  if(!rtt_ms){
   rtt_ms=sample;rtt_variation_ms=(sample+1)/2;
  }else{
   const auto error=sample>rtt_ms?sample-rtt_ms:rtt_ms-sample;
   rtt_variation_ms=(3*rtt_variation_ms+error+3)/4;rtt_ms=(7*rtt_ms+sample+4)/8;
  }
  info.peer_rtt_ms=std::max(info.peer_rtt_ms,rtt_ms);
 }
 void confirm_buffered(uint64_t id){
  if(id>highest_sent){reject();return;}
  const auto packet=outgoing.find(id);
  if(packet==outgoing.end()||!packet->second.attempts)return;
  packet->second.buffered_until=now+std::max<uint64_t>(1000,4*rtt_ms);
 }
 void repair(uint64_t id,unsigned present){
  auto it=outgoing.find(id);
  if(it==outgoing.end()||!it->second.attempts||now<it->second.buffered_until||now-it->second.last<repair_spacing_ms)return;
  const auto all=(1u<<fragments(it->second.packet))-1;
  if((present&~all)||present==all){reject();return;}
  transmit(id,it->second,present);++info.fast_repairs;
 }
 void acknowledge_receive(){
  if(next_receive>1&&sealed(message(2,next_receive-1))){
   acknowledged_receive=next_receive-1;last_ack_ms=now;repeat_ack=false;
  }
 }
 void report_gap(){
  if(assemblies.empty())return;
  const auto first=assemblies.find(next_receive);
  const unsigned present=first==assemblies.end()?0:first->second.mask;
  if(first!=assemblies.end()&&present==((1u<<first->second.count)-1)){
   // The complete packet is safe in the receive window. Keep its sender
   // informed while the guest FIFO or the forwarding peer catches up.
   if((reported_buffered!=next_receive||now-last_buffered_report>=receive_feedback_interval_ms)&&
      sealed(message(17,next_receive))){
    reported_buffered=next_receive;last_buffered_report=now;
   }
   return;
  }
  if(gap_id!=next_receive){gap_id=next_receive;gap_due=now+gap_grace_ms;}
  if(now>=gap_due&&sealed(message(15,next_receive,present)))
   gap_due=now+std::max<uint64_t>(24,rtt_ms?rtt_ms:60);
 }
 void expire_direct(){if(direct&&now-last_direct_received>1250)direct=false;}
 void reject(){++info.rejected;}
 bool has_out_space()const{
  return next_send<=max_id&&(outgoing.empty()||next_send-outgoing.begin()->first<window);
 }
 void enqueue(const CabinetPacket& packet,unsigned source){
  auto it=outgoing.emplace(next_send++,Out{packet}).first;
  it->second.packet.source=source;
  info.max_send_queue=std::max<uint64_t>(info.max_send_queue,outgoing.size());
 }
 void recover_fragment(Assembly& assembly){
  const unsigned missing=((1u<<assembly.count)-1)&~assembly.mask;
  if(!assembly.parity||std::popcount(missing)!=1)return;
  const auto index=std::countr_zero(missing);
  auto recovered=*assembly.parity;
  auto words=std::span(assembly.packet.words);
  for(unsigned i=0;i<assembly.count;++i){
   if(!(assembly.mask&(1u<<i)))continue;
   const auto start=i*fragment_words;
   const auto fragment=words.subspan(start,std::min<std::size_t>(fragment_words,words.size()-start));
   for(std::size_t word=0;word<fragment.size();++word)recovered[word]^=fragment[word];
  }
  const auto start=index*fragment_words;
  const auto length=std::min<std::size_t>(fragment_words,words.size()-start);
  assembly.parity.reset();
  if(std::any_of(recovered.begin()+length,recovered.end(),[](uint32_t word){return word!=0;})){
   reject();return;
  }
  std::copy_n(recovered.begin(),length,words.begin()+start);
  assembly.mask|=missing;
  ++info.parity_recovered;
 }
 void accept_data(const Part& p){
  const auto source=p.source?p.source:node;
  if(p.source&&(!owner.direct_room||info.hosting||node!=0||p.source==info.node||
                 !(owner.direct_roster&(1u<<p.source)))){reject();return;}

  if(p.id<next_receive){
   if(now-last_ack_ms>=duplicate_ack_spacing_ms)repeat_ack=true;
   return;
  }
  if(p.id-next_receive>=window){reject();return;}
  auto found=assemblies.find(p.id);
  if(found==assemblies.end()){
   if(assemblies.size()>=window){reject();return;}
   Assembly a;a.packet={p.cycles,p.iso,std::vector<uint32_t>(p.total),source};a.count=p.count;
   found=assemblies.emplace(p.id,std::move(a)).first;
  }
  auto& a=found->second;
  if(a.count!=p.count||a.packet.words.size()!=p.total||a.packet.guest_cycles!=p.cycles||a.packet.isochronous!=p.iso||a.packet.source!=source){reject();return;}
  if(p.kind==16){
   if(a.parity&&!std::equal(p.words.begin(),p.words.end(),a.parity->begin())){reject();return;}
   std::copy(p.words.begin(),p.words.end(),a.parity.emplace().begin());
  }else{
   const unsigned bit=1u<<p.index;
   const auto dest=a.packet.words.begin()+p.index*fragment_words;
   if(a.mask&bit){if(!std::equal(p.words.begin(),p.words.end(),dest)){reject();return;}}
   else{std::copy(p.words.begin(),p.words.end(),dest);a.mask|=bit;}
  }
  recover_fragment(a);
  deliver_assembled();
 }
 void deliver_assembled(){
  while(incoming.size()<64){auto first=assemblies.find(next_receive);if(first==assemblies.end()||first->second.mask!=((1u<<first->second.count)-1))break;
   if(!owner.deliver(*this,first->second.packet))break;
   assemblies.erase(first);++next_receive;++info.received;}
 }
  void packet(const Header& h,const Packet& p,bool via_direct,Endpoint source){
   if(!via_direct&&h.kind==PacketKind::Hello&&!initiator){
    if(!owner.handshake_budget.take(now,32,32)){reject();return;}
    Hello remote;
    if(!read_hello(p.view(),owner.id,owner.secret,remote)||remote.role!=Role::Player||remote.game!=owner.game){reject();return;}
    if(channel){
     if(p.size==hello.size&&std::equal(p.view().begin(),p.view().end(),hello.bytes.begin()))wire(welcome);
     else reject();
     return;
    }
    ephemeral=std::make_unique<Ephemeral>();
    auto reply=make_welcome(owner.id,owner.secret,*ephemeral,Role::Player,owner.game,{},random_id(),p.view());
    ChannelKeys keys;
    if(!derive_keys(true,*ephemeral,remote.pub,owner.secret,p.view(),reply.view(),keys)){reject();return;}
    hello=p;welcome=owner.lobby_identity?owner.lobby_identity->sign(reply):reply;channel=std::make_unique<Channel>(keys);last_received=now;wire(welcome);return;
   }
   if(!via_direct&&h.kind==PacketKind::Welcome&&initiator&&!channel){
    if(!owner.handshake_budget.take(now,32,32)){reject();return;}
    const bool signed_welcome=p.size==handshake_size+64;
    if(owner.expected_host&&!lobby_browser::Identity::verify(p,*owner.expected_host)){reject();return;}
    const auto payload=signed_welcome&&owner.direct_room?p.view().first(handshake_size):p.view();
    Welcome remote;
    if(!read_welcome(payload,owner.id,owner.secret,hello.view(),remote)||remote.role!=Role::Player||remote.game!=owner.game){reject();return;}
    ChannelKeys keys;
    if(!derive_keys(false,*ephemeral,remote.pub,owner.secret,hello.view(),payload,keys)){reject();return;}
    if(owner.direct_room)peer=source;
    welcome=p;channel=std::make_unique<Channel>(keys);last_received=now;sealed(message(3));return;
   }
   if(!channel||h.kind!=PacketKind::Traffic){reject();return;}
   if(!traffic_budget.take(now,2000,256)){reject();return;}
   Packet plain;if(!channel->open(p.view(),plain)){reject();return;}
   Part part;if(!parse(plain.view(),part)){reject();return;}
   if(via_direct){last_direct_received=now;if(part.kind==8){udp_control(9);return;}if(part.kind==9){direct=true;return;}}
   else if(part.kind==8||part.kind==9){reject();return;}
   if(owner.direct_room&&info.hosting&&!connected)peer=source;
   last_received=now;connected=true;
   switch(part.kind){
    case 1:case 16:accept_data(part);break;
    case 2:acknowledge(part.id);break;
    case 3:sealed(message(4,part.id));break;
    case 4:observe_pong(part.id);break;
    case 15:repair(part.id,part.index);break;
    case 17:confirm_buffered(part.id);break;
    case 7:
     if(h.sequence>last_ready_sequence){last_ready_sequence=h.sequence;ready=part.id!=0;}
     break;
    case 14:owner.receive_roster(*this,h.sequence,part.id);break;
    case 12:boot_ready=true;sealed(message(13));break;
    case 13:boot_ack=true;break;
    case 5:case 6:case 10:case 11:owner.start_control(*this,part);break;
   }
  }
  Failure failure_snapshot()const{
   Failure result;
   result.seat=node;result.silence_ms=now-last_received;result.rtt_ms=rtt_ms;
   result.incoming=incoming.size();result.unsent=outgoing.size();result.reassembly=assemblies.size();
   if(!outgoing.empty()){
    const auto& [id,packet]=*outgoing.begin();
    result.oldest_id=id;result.attempts=packet.attempts;
    result.oldest_age_ms=packet.attempts?now-packet.first:0;
    result.remote_buffered=now<packet.buffered_until;
   }
   return result;
  }

  const char* poll(){
   deliver_assembled();
   if(!channel){
    if(initiator&&(!last_hello||now-last_hello>=300)){
     if(owner.direct_room)for(const auto& address:owner.join_addresses)owner.udp.send(address,hello.view());
     else wire(hello);
     last_hello=now;
    }
    return nullptr;
   }
   expire_direct();
   if(candidate.valid()&&(!last_probe||now-last_probe>=250)){udp_control(8);last_probe=now;}
   if(now-last_received>(info.playing?race_silence_timeout_ms:5000u))
    return "PEER STOPPED RESPONDING";
   if(owner.direct_room&&info.hosting&&connected){
    const auto snapshot=owner.roster_snapshot(node);
    if(snapshot!=published_roster||now-last_roster>=400){
     if(sealed(message(14,snapshot))){published_roster=snapshot;last_roster=now;}
    }
   }
   if(now-last_ping>=500&&(!ping_time||now-ping_time>=2000)){
    ++ping_id;if(sealed(message(3,ping_id)))ping_time=now;last_ping=now;
   }
   if(repeat_ack||acknowledged_receive!=next_receive-1)acknowledge_receive();
   report_gap();
   if(owner.local_boot_ready&&!boot_ack&&(!last_boot||now-last_boot>=120)){sealed(message(12));last_boot=now;}
   if(!last_ready||now-last_ready>=350){sealed(message(7,info.local_ready?1:0));last_ready=now;}
   if(!outgoing.empty()){
    auto& [number,oldest]=*outgoing.begin();
    if(oldest.attempts){
     const bool buffered=now<oldest.buffered_until;
     if(now-oldest.first>(buffered?buffered_timeout_ms:delivery_timeout_ms))
      return buffered?"PEER RECEIVE QUEUE STALLED":"PACKET ACKNOWLEDGEMENT TIMED OUT";
     if(!buffered&&now-oldest.last>=retry_ms())transmit(number,oldest);
    }
    for(auto& [id,pending]:outgoing)if(!pending.attempts)transmit(id,pending);
   }
   return nullptr;
  }
 };
 std::array<std::unique_ptr<Peer>,4> peers;
 ~State(){
  try{browser.close();}catch(const std::exception&){}
  sodium_memzero(secret.data(),secret.size());
  sodium_memzero(profile_key.data(),profile_key.size());
 }
 OnlineProfile profile(std::string origin)const{
  if(player_name.empty())return {};
  if(origin.ends_with('/'))origin.pop_back();
  if(origin.ends_with(":443"))origin.resize(origin.size()-4);
  for(char& c:origin)if(c>='A'&&c<='Z')c+=32;
  Key scoped{};
  crypto_generichash(scoped.data(),scoped.size(),reinterpret_cast<const unsigned char*>(origin.data()),origin.size(),profile_key.data(),profile_key.size());
  OnlineProfile profile{hex(scoped),player_name};sodium_memzero(scoped.data(),scoped.size());return profile;
 }
 void save_profile(){
  std::filesystem::create_directories(profile_path.parent_path());
  auto stage=profile_path;stage+=".new";
  {std::ofstream file(stage,std::ios::trunc);
   if(!(file<<hex(profile_key)<<'\n'<<player_name<<'\n')||!file.flush())throw std::runtime_error("Cannot save online profile");
  }
  std::filesystem::rename(stage,profile_path);
 }
 void reset(){
  browser.close();browser.browsing(false);lobby_identity.reset();expected_host.reset();stun.stop();
  internet_join=false;directory_result.clear();traversal_result.clear();
  udp.close();route.stop();relay.close();for(auto& p:peers)p.reset();
  sodium_memzero(secret.data(),secret.size());sodium_memzero(info.invitation.data(),info.invitation.size());
  id={};broker={};service_origin.clear();incoming.clear();failure.reset();
  automatic=public_admission=relay_admitted=direct_room=false;
  join_addresses.clear();direct_roster=direct_ready=direct_boot=0;direct_snapshot=0;
  last_register=connect_started=start_deadline=start_retry=start_requested_at=0;
  local_peer=0;starting_roster=0;committed=start_consumed=result_submitted=local_boot_ready=false;
  info={};handshake_budget={};handshake_budget.tokens=32;
 }
 void fail(std::string reason,std::optional<Failure> detail={}){
  CabinetLinkInfo old=std::move(info);sodium_memzero(old.invitation.data(),old.invitation.size());
  const auto directory=browser.directory_status();
  auto traversal=std::move(traversal_result);
  reset();failure=detail;directory_result=directory;traversal_result=std::move(traversal);info.sent=old.sent;info.received=old.received;info.rejected=old.rejected;info.retransmitted=old.retransmitted;info.fast_repairs=old.fast_repairs;info.peer_rtt_ms=old.peer_rtt_ms;info.max_send_queue=old.max_send_queue;info.send_backpressure=old.send_backpressure;info.protection_datagrams=old.protection_datagrams;info.parity_recovered=old.parity_recovered;info.status=std::move(reason);
 }
 bool enqueue_local(const CabinetPacket& packet){
  if(!info.connected||packet.words.empty()||packet.words.size()>max_words)return false;
  for(const auto& peer:peers)if(peer&&!peer->has_out_space()){++info.send_backpressure;return false;}
  for(auto& peer:peers)if(peer)peer->enqueue(packet,0);
  ++info.sent;
  return true;
 }
 std::vector<CabinetPacket> drain(std::size_t count){
  std::vector<CabinetPacket> result;
  result.reserve(std::min(incoming.size(),count));
  while(!incoming.empty()&&result.size()<count){
   result.push_back(std::move(incoming.front()));incoming.pop_front();
  }
  return result;
 }
 CabinetLinkInfo snapshot(bool include_invitation)const{
  auto result=info;
  if(!include_invitation){
   sodium_memzero(result.invitation.data(),result.invitation.size());result.invitation.clear();
  }
  return result;
 }
 bool deliver(Peer& sender,CabinetPacket& packet){
  // In an invite-only room the host forwards only to authenticated cabinet
  // seats. The source comes from the admission, never from a guest payload.
  if(direct_room&&info.hosting&&info.playing){
   for(const auto& target:peers)if(target&&target.get()!=&sender&&!target->has_out_space())return false;
   for(auto& target:peers)if(target&&target.get()!=&sender)target->enqueue(packet,packet.source);
  }
  incoming.push_back(std::move(packet));
  return true;
 }
 unsigned roster_snapshot(unsigned seat)const{
  unsigned roster=1,ready=unsigned(info.local_ready),boots=unsigned(local_boot_ready);
  for(const auto& peer:peers)if(peer&&peer->connected){
   const unsigned bit=1u<<peer->node;
   roster|=bit;
   if(peer->ready)ready|=bit;
   if(peer->boot_ready)boots|=bit;
  }
  return seat|(roster<<2)|(ready<<6)|(boots<<10);
 }
 void receive_roster(Peer& sender,uint64_t sequence,uint64_t snapshot){
  if(!direct_room||info.hosting||sender.node!=0){++info.rejected;return;}
  if(sequence<=direct_snapshot)return;
  const unsigned seat=snapshot&3,roster=(snapshot>>2)&15,ready=(snapshot>>6)&15,boots=(snapshot>>10)&15;
  if(!seat||!(roster&1)||!(roster&(1u<<seat))||((ready|boots)&~roster)||
     (direct_snapshot&&seat!=info.node)){++info.rejected;return;}
  direct_snapshot=sequence;info.node=seat;direct_roster=roster;direct_ready=ready;direct_boot=boots;
 }
 void status(){
  unsigned roster=(1u<<info.node),players=1,ready=info.local_ready,connected=0,direct=0;
  for(const auto& p:peers)if(p){roster|=1u<<p->node;++players;connected+=p->connected;ready+=p->connected&&p->ready;direct+=p->connected&&(!info.relayed||p->direct);}
  info.roster=roster;info.players=players;info.ready_count=ready;info.connected=players>=2&&connected==players-1;
  info.peer_ready=info.connected&&ready==players-1+unsigned(info.local_ready);
  info.direct_path=info.connected&&direct==connected;
  info.boot_ready=info.connected&&local_boot_ready&&
    std::all_of(peers.begin(),peers.end(),[](const auto& p){return !p||p->boot_ready;});
  if(direct_room&&!info.hosting){
   const unsigned me=1u<<info.node,others=direct_roster&~me;
   info.roster=direct_roster;info.players=std::popcount(direct_roster);
   info.connected=direct_snapshot&&peers[0]&&peers[0]->connected;
   info.ready_count=std::popcount(direct_ready&others)+unsigned(info.local_ready);
   info.peer_ready=info.connected&&(direct_ready&others)==others;
   info.direct_path=info.connected;
   info.boot_ready=info.connected&&local_boot_ready&&(direct_boot&others)==others;
  }
  if(info.connected)info.status=info.playing?(info.boot_ready?"LINKED RACE":"SYNCHRONIZING CABINETS"):info.starting?"STARTING LINKED RACE":info.direct_path?"CONNECTED - DIRECT PEER TO PEER":"CONNECTED - RELAY AVAILABLE";
  else if(relay_admitted)info.status=players==1?"LOBBY OPEN - WAITING FOR PLAYERS":"CONNECTING CABINETS";
 }
 void start_control(Peer& peer,const Part& part){
  // Each sender is bound to a server-assigned cabinet seat before decryption.
  if(peer.node==0&&!info.hosting){
   if(part.kind==5&&info.local_ready&&(starting_roster==0||starting_roster==part.id)){
    status();if(info.roster!=part.id||!info.peer_ready)return;
    if(!starting_roster)start_requested_at=now;
    starting_roster=unsigned(part.id);info.starting=true;peer.sealed(message(6,part.id));
   }else if(part.kind==10&&starting_roster==part.id){
    peer.sealed(message(11,part.id));if(!start_deadline)start_deadline=now+500;
   }
  }else if(info.hosting&&starting_roster&&part.id==starting_roster){
   if(part.kind==6)peer.start_ack=true;
   else if(part.kind==11&&committed)peer.commit_ack=true;
  }
 }
 void pump_start(){
  if(!info.starting||start_consumed)return;
  if(starting_roster!=info.roster){fail("LOBBY CHANGED DURING START");return;}
  if(now-start_requested_at>8000){fail("LINK START TIMED OUT");return;}
  if(!info.hosting)return;
  if(info.relayed&&relay.start_lock()<0){fail("LOBBY CHANGED DURING START");return;}
  if(info.relayed&&relay.start_lock()!=1)return;
  if(start_retry&&now-start_retry<120)return;
  start_retry=now;
  if(!committed){
   committed=std::all_of(peers.begin(),peers.end(),[](const auto& p){return !p||p->start_ack;});
  }
  for(auto& p:peers)if(p&&!(committed?p->commit_ack:p->start_ack))p->sealed(message(committed?10:5,starting_roster));
  if(committed&&!start_deadline&&std::all_of(peers.begin(),peers.end(),[](const auto& p){return !p||p->commit_ack;}))start_deadline=now+500;
 }
 void membership(){
  const auto seats=relay.cabinet_members();if(seats.empty())return;
  unsigned mask=0;
  for(auto member:seats){
   mask|=1u<<member.seat;
   if(member.peer==local_peer)continue;
   auto& p=peers[member.seat];const auto endpoint=Endpoint::relayed(member.peer);
   if(!p||p->peer!=endpoint){
    if(info.starting||info.playing){fail("CABINET DISCONNECTED");return;}
    p=std::make_unique<Peer>(*this,member.seat,endpoint);info.local_ready=false;
   }
  }
  for(auto& p:peers)if(p&&!(mask&(1u<<p->node))){
   if(info.starting||info.playing){fail("CABINET DISCONNECTED");return;}
   p.reset();info.local_ready=false;
  }
  status();
 }
 void register_route(){
  // Admission-token hash authenticates a bounded, non-amplifying UDP registration.
  // The server sends the observed address only over the existing authenticated WS.
  if(!broker.valid())return;auto a=relay.admission();Packet p;Writer w(p);w.u32v(0x55584543);w.bytes(id);w.u16v(a.peer);
  const auto stamp=uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());w.u64v(stamp);
  Key key{};crypto_hash_sha256(key.data(),reinterpret_cast<const u8*>(a.token.data()),a.token.size());
  std::array<u8,32> mac{};crypto_auth_hmacsha256(mac.data(),p.bytes.data(),p.size,key.data());w.bytes(mac);
  udp.send(broker,p.view());sodium_memzero(key.data(),key.size());sodium_memzero(a.token.data(),a.token.size());
 }
 void packet(Endpoint source,const Packet& p,bool datagram){
  Header h;if(!read_header(p.view(),h)){++info.rejected;return;}
  for(auto& remote:peers)if(remote&&(datagram?remote->candidate==source:remote->peer==source)){
   remote->packet(h,p,datagram,source);return;
  }
  if(direct_room&&!info.hosting&&!datagram&&h.kind==PacketKind::Welcome&&peers[0]&&!peers[0]->channel&&
     std::find(join_addresses.begin(),join_addresses.end(),source)!=join_addresses.end()){
   peers[0]->packet(h,p,false,source);return;
  }
  if(!datagram&&direct_room&&info.hosting&&h.kind==PacketKind::Traffic){
   for(auto& remote:peers)if(remote&&!remote->connected&&
      std::find(remote->alternate_paths.begin(),remote->alternate_paths.end(),source)!=remote->alternate_paths.end()){
    remote->packet(h,p,false,source);return;
   }
  }
  if(!datagram&&!info.relayed&&info.hosting&&!info.starting&&!info.playing&&h.kind==PacketKind::Hello){
   if(!handshake_budget.take(now,32,32)){++info.rejected;return;}
   // A guest may reach the same host by LAN and through the router. Keep
   // one seat and accept the first path that returns authenticated traffic.
   for(auto& peer:peers)if(peer&&peer->hello.size==p.size&&
       std::equal(p.view().begin(),p.view().end(),peer->hello.bytes.begin())){
    if(direct_room&&!peer->connected){
     for(auto& path:peer->alternate_paths)if(path==source||!path.valid()){
      path=source;udp.send(source,peer->welcome.view());return;
     }
    }
    ++info.rejected;return;
   }
   unsigned seat=1;
   while(seat<(direct_room?4u:2u)&&peers[seat])++seat;
   Hello offered;
   if(seat>=(direct_room?4u:2u)||
      !read_hello(p.view(),id,secret,offered)||offered.role!=Role::Player||offered.game!=game){++info.rejected;return;}
   auto remote=std::make_unique<Peer>(*this,seat,source);remote->packet(h,p,false,source);
   if(remote->channel)peers[seat]=std::move(remote);
   return;
  }
  ++info.rejected;
 }
};
CabinetLink::CabinetLink():state(std::make_unique<State>()){}CabinetLink::~CabinetLink()=default;
void CabinetLink::load_profile(const std::filesystem::path& directory){
 std::lock_guard lock(state->mutex);
 auto& s=*state;
 if(!s.profile_path.empty())return;
 s.profile_path=directory/"online_profile.ini";
 std::ifstream file(s.profile_path);
 std::string key,name;
 if(std::getline(file,key)&&std::getline(file,name)&&unhex(key,s.profile_key)&&s.profile_key!=Key{}&&
    name.size()<=16&&valid_room_name(name)&&name.find_first_not_of(' ')!=std::string::npos){
  s.player_name=std::move(name);sodium_memzero(key.data(),key.size());return;
 }
 sodium_memzero(key.data(),key.size());
 s.profile_key=random_key();
 const auto label=random_id();s.player_name="PLAYER-"+hex(std::span(label).first(3));
 try{s.save_profile();}catch(const std::exception&){s.player_name.clear();}
}
std::string CabinetLink::player_name()const{std::lock_guard lock(state->mutex);return state->player_name;}
void CabinetLink::set_player_name(std::string name){
 std::lock_guard lock(state->mutex);
 if(name.empty()||name.size()>16||name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 _-")!=std::string::npos)
  throw std::invalid_argument("Use up to 16 letters, digits, spaces, underscores or hyphens");
 const auto first=name.find_first_not_of(' ');
 if(first==std::string::npos)throw std::invalid_argument("Enter a player name");
 const auto last=name.find_last_not_of(' ');
 auto& s=*state;auto previous=s.player_name;s.player_name=name.substr(first,last-first+1);
 try{s.save_profile();}catch(...){s.player_name=std::move(previous);throw;}
}
void CabinetLink::refresh_leaderboard(std::string origin){
 std::lock_guard lock(state->mutex);
 if(!valid_service_origin(origin))throw std::invalid_argument("Set the HTTPS lobby server under Advanced first");
 state->leaderboard.refresh_leaderboard(std::move(origin));
}
std::vector<Standing> CabinetLink::standings()const{std::lock_guard lock(state->mutex);return state->leaderboard.standings();}
std::vector<RaceRecord> CabinetLink::recent_results()const{std::lock_guard lock(state->mutex);return state->leaderboard.recent_results();}
std::string CabinetLink::leaderboard_status()const{
 std::lock_guard lock(state->mutex);
 const auto& s=*state;
 if(s.leaderboard.busy())return "LOADING STANDINGS";
 auto error=s.leaderboard.error();if(!error.empty())return error;
 auto result=s.relay.result_status();return result.empty()?"RANKED BY LINKED-RACE POINTS":result;
}
bool CabinetLink::submit_result(RaceResult result){
 std::lock_guard lock(state->mutex);
 auto& s=*state;
 if(!s.result_submitted&&s.info.playing&&s.info.relayed&&s.info.connected&&s.relay.submit_result(result))s.result_submitted=true;
 return s.result_submitted;
}
#if defined(CRUISN_CABINET_PROBE) && !defined(CRUISN_WITH_HOSTKIT)
void CabinetLink::diagnostic_mesh(unsigned node,uint16_t base_port){
 std::lock_guard lock(state->mutex);
 if(node>3||base_port<1024||base_port>65532)throw std::invalid_argument("Invalid loopback cabinet seat or port");
 auto& s=*state;s.reset();s.info.hosting=node==0;s.info.node=node;s.info.playing=true;
 // Fixed credentials are confined to this ROM-owned loopback diagnostic.
 s.id.fill(0x27);s.secret.fill(0x27);
 s.udp.open(base_port+node,false,false,0x7f000001);
 for(unsigned remote=0;remote<4;++remote)if(remote!=node)
  s.peers[remote]=std::make_unique<State::Peer>(s,remote,Endpoint{0x7f000001,uint16_t(base_port+remote)});
}
#endif
void CabinetLink::disconnect(){std::lock_guard lock(state->mutex);state->reset();}
void CabinetLink::host_direct(uint16_t port){std::lock_guard lock(state->mutex);state->reset();if(port&&port<1024)throw std::invalid_argument("Use a port from 1024 to 65535");
 state->udp.open(port);state->id=random_id();state->secret=random_key();state->info.hosting=true;state->info.node=0;
 state->info.port=state->udp.port();state->info.endpoint=local_endpoints(state->info.port).front().text();state->info.invitation=make_invitation(state->id,state->secret);state->info.status="HOSTING - SHARE ADDRESS AND INVITATION";}
void CabinetLink::host_friends(){
 std::lock_guard lock(state->mutex);
 host_direct(0);
 auto& s=*state;s.direct_room=true;s.info.lobby_capacity=4;
 s.info.status="CHECKING INTERNET CONNECTION";
 s.route.start(s.udp.port());
}
void CabinetLink::host_lobby(std::string name){
 std::lock_guard lock(state->mutex);
 if(!name.empty()&&!valid_room_name(name))throw std::invalid_argument("Invalid lobby name");
 host_friends();
 auto& s=*state;
 s.lobby_identity=std::make_unique<lobby_browser::Identity>();
 if(name.find_first_not_of(' ')==std::string::npos||name=="CRUISN LOBBY")
  name=s.player_name.empty()?"PLAYER "+hex(std::span(s.id).first(2)):s.player_name;
 s.info.lobby_name=name;
 s.browser.host(*s.lobby_identity,s.id,s.secret,std::move(name),s.udp.port());
 s.stun.start();
}
void CabinetLink::browse_direct(bool active){std::lock_guard lock(state->mutex);state->browser.browsing(active);}
void CabinetLink::refresh_direct(){std::lock_guard lock(state->mutex);state->browser.refresh();}
std::string CabinetLink::direct_search_status()const{std::lock_guard lock(state->mutex);return state->browser.search_status();}
std::vector<CabinetLobby> CabinetLink::direct_lobbies()const{
 std::lock_guard lock(state->mutex);
 std::vector<CabinetLobby> result;
 for(const auto& room:state->browser.rooms())
  result.push_back({lobby_browser::room_id(room),room.name,room.local?"LOCAL":"DIRECT",false,true,room.players});
 return result;
}
void CabinetLink::join_direct_lobby(std::string_view id){
 std::lock_guard lock(state->mutex);
 const auto room=state->browser.find(id);
 if(!room)throw std::runtime_error("THAT LOBBY IS NO LONGER AVAILABLE");
 join_direct(room->address.text(),make_invitation(room->room,room->admission));
 auto& s=*state;
 s.direct_room=true;s.info.lobby_capacity=4;s.join_addresses.push_back(room->address);
 s.expected_host=room->owner;s.info.lobby_name=room->name;
 if(!room->local){
  s.internet_join=true;s.info.status="CONNECTING OVER THE INTERNET";
  s.browser.connect(*room);s.stun.start();
 }
}
void CabinetLink::join_direct(std::string endpoint,std::string invitation){std::lock_guard lock(state->mutex);state->reset();Endpoint host_peer;
 if(!parse_endpoint(endpoint,host_peer)||!parse_invitation(invitation,state->id,state->secret))throw std::invalid_argument("Invalid address or invitation");
 state->udp.open();state->info.node=1;state->peers[0]=std::make_unique<State::Peer>(*state,0,host_peer);state->info.port=state->udp.port();state->info.status="CONNECTING";}
void CabinetLink::host_relay(std::string endpoint,std::string room_name){std::lock_guard lock(state->mutex);state->reset();if(!valid_service_origin(endpoint))throw std::invalid_argument("Set the HTTPS lobby server in Advanced once");state->service_origin=endpoint;if(!valid_room_name(room_name))throw std::invalid_argument("Invalid room name");
 state->id=random_id();state->secret=random_key();Room room;room.id=state->id;room.game=state->game;room.name=std::move(room_name);room.capacity=4;
 state->relay.host(endpoint,room,state->secret,random_key(),state->profile(endpoint));state->info.hosting=true;state->info.relayed=true;state->info.lobby_capacity=4;state->info.room=hex(state->id);
 state->info.invitation=make_invitation(state->id,state->secret);state->info.status="CREATING RELAY ROOM";}
void CabinetLink::join_relay(std::string endpoint,std::string room_id){std::lock_guard lock(state->mutex);state->reset();if(!valid_service_origin(endpoint))throw std::invalid_argument("Invalid HTTPS lobby server");state->service_origin=endpoint;if(!parse_invitation(room_id,state->id,state->secret))throw std::invalid_argument("Use the full private relay invitation");
 state->relay.join(endpoint,state->id,state->game,Role::Player,state->profile(endpoint));state->info.node=1;state->info.relayed=true;state->info.lobby_capacity=4;state->info.room=hex(state->id);state->info.status="JOINING RELAY ROOM";}
void CabinetLink::refresh_lobbies(std::string origin){
 std::lock_guard lock(state->mutex);
 auto& s=*state;if(!valid_service_origin(origin))throw std::invalid_argument("Set the HTTPS Lobby Server under Advanced first");
 if(s.directory.busy())return;s.directory_origin=origin;s.directory.refresh(std::move(origin),s.game);
}
bool CabinetLink::refreshing_lobbies()const{std::lock_guard lock(state->mutex);return state->directory.busy();}
std::string CabinetLink::lobby_error()const{std::lock_guard lock(state->mutex);return state->directory.error();}
std::vector<CabinetLobby> CabinetLink::lobbies()const{
 std::lock_guard lock(state->mutex);
 const auto& s=*state;std::vector<CabinetLobby> rows;for(const auto& r:s.directory.rooms())if(r.game==s.game)
  rows.push_back({hex(r.id),r.name,s.directory_origin,r.playing,!r.playing&&r.players<r.capacity,r.players});return rows;
}
void CabinetLink::join_lobby(std::string origin,std::string room_id){
 std::lock_guard lock(state->mutex);
 auto& s=*state;if(origin!=s.directory_origin||s.directory.busy())throw std::invalid_argument("Refresh lobbies after changing the server");
 const auto room=select_native_lobby(s.directory.rooms(),origin,s.directory_origin,room_id,s.game);
 const auto id=room.id;s.reset();s.id=id;s.service_origin=origin;s.automatic=true;s.public_admission=true;
 s.relay.join(origin,s.id,s.game,Role::Player,s.profile(origin));s.info.node=1;s.info.relayed=true;s.info.lobby_capacity=4;s.info.room=hex(id);s.info.status="JOINING LOBBY";
}
namespace {
bool public_candidate(std::string_view text,Endpoint& out){
 Endpoint p;if(!parse_endpoint(text,p)||p.lan())return false;
 const auto a=p.address>>24,b=(p.address>>16)&255;
 if(!a||a>=224||(a==100&&b>=64&&b<=127)||(a==192&&b==0)||(a==198&&(b==18||b==19)))return false;
 out=p;return true;
}
}
void CabinetLink::host_internet(std::string endpoint,std::string name){std::lock_guard lock(state->mutex);host_relay(std::move(endpoint),std::move(name));state->automatic=true;}
std::string CabinetLink::share_invite()const{
 std::lock_guard lock(state->mutex);
 const auto& s=*state;
 if(!s.info.hosting||s.info.invitation.empty())return {};
 if(!s.direct_room)return std::string(s.info.relayed?"CEX1|":"CEXD|")+
    (s.info.relayed?s.service_origin:s.info.endpoint)+"|"+s.info.invitation;
 const auto map=s.route.snapshot();if(map.probing)return {};
 std::string candidates;
 const auto add=[&](Endpoint endpoint){if(endpoint.valid()&&candidates.find(endpoint.text())==std::string::npos){
  if(!candidates.empty())candidates+=',';
  candidates+=endpoint.text();
 }};
 add(map.internet);add(map.local);
 Endpoint primary;if(parse_endpoint(s.info.endpoint,primary))add(primary);
 if(candidates.empty())return {};
 return "CEXL|"+candidates+"|"+s.info.invitation;
}
void CabinetLink::join_invite(std::string invitation){
 std::lock_guard lock(state->mutex);
 if(invitation.size()>384)throw std::invalid_argument("Invalid lobby invite");const auto split=invitation.find('|',5);
 if(split==std::string::npos||!(invitation.starts_with("CEX1|")||invitation.starts_with("CEXD|")||invitation.starts_with("CEXL|")))
  throw std::invalid_argument("Copy the invite from the host and paste it here");
 auto endpoint=invitation.substr(5,split-5),key=invitation.substr(split+1);
 if(invitation.starts_with("CEX1|")){join_relay(std::move(endpoint),std::move(key));state->automatic=true;}
 else if(invitation.starts_with("CEXL|")){
  std::vector<Endpoint> addresses;std::string_view remaining=endpoint;
  for(;;){
   const auto comma=remaining.find(',');Endpoint address;
   if(addresses.size()==3||!parse_endpoint(remaining.substr(0,comma),address)||
      std::find(addresses.begin(),addresses.end(),address)!=addresses.end())throw std::invalid_argument("Invalid lobby invite");
   addresses.push_back(address);
   if(comma==remaining.npos)break;
   remaining.remove_prefix(comma+1);
  }
  join_direct(addresses.front().text(),std::move(key));
  state->direct_room=true;state->info.lobby_capacity=4;state->join_addresses=std::move(addresses);
 }else join_direct(std::move(endpoint),std::move(key));
 sodium_memzero(invitation.data(),invitation.size());
}
void CabinetLink::join_code(std::string origin,std::string code){
 std::lock_guard lock(state->mutex);
 if(!valid_service_origin(origin))throw std::invalid_argument("Set the HTTPS lobby server under Advanced first");
 for(char& c:code)if(c>='a'&&c<='z')c-=32;
 auto& s=*state;s.reset();s.service_origin=origin;s.automatic=true;s.public_admission=true;
 s.relay.join_code(origin,std::move(code),s.game,s.profile(origin));s.info.relayed=true;s.info.lobby_capacity=4;s.info.status="JOINING LOBBY";
}
void CabinetLink::mark_boot_ready(){
 std::lock_guard lock(state->mutex);
 auto& s=*state;s.local_boot_ready=true;s.status();
}
void CabinetLink::set_ready(bool value){
 std::lock_guard lock(state->mutex);
 auto& s=*state;if(!s.info.connected||s.info.playing||s.info.starting)throw std::runtime_error("Wait for the cabinets to connect before selecting Ready");
 s.info.local_ready=value;for(auto& p:s.peers)if(p)p->last_ready=0;s.status();
}
void CabinetLink::enable_race_pump(){
 std::lock_guard lock(state->mutex);
 if(race_pump.joinable())return;
 race_pump=std::jthread([this](std::stop_token stop){
  auto& s=*state;
  std::unique_lock lock(s.mutex);
  while(!stop.stop_requested()){
   if(!s.wake_pump.wait(lock,stop,[&]{return s.info.playing;}))return;
   const auto now=std::chrono::steady_clock::now();
   const auto elapsed=uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
   if(elapsed>=s.now+3)pump_locked(elapsed);
   s.wake_pump.wait_for(lock,stop,std::chrono::milliseconds(3),[]{return false;});
  }
 });
}
void CabinetLink::poll(uint64_t now){
 std::lock_guard lock(state->mutex);
 pump_locked(now);
}
bool CabinetLink::service_lobby(uint64_t now){
 std::lock_guard lock(state->mutex);
 if(state->info.playing)return false;
 pump_locked(now);
 return take_start();
}
void CabinetLink::pump_locked(uint64_t now){
 auto& s=*state;now=std::max(now,s.now);s.now=now;
 try{
  if(!s.info.playing){
   const auto map=s.direct_room&&s.info.hosting?s.route.snapshot():lobby_route::Snapshot{};
   s.stun.tick(s.udp,now);
   const auto candidate=s.stun.address(now);
   const auto internet=map.internet.valid()?map.internet:candidate;
   const bool listed=s.lobby_identity&&s.info.hosting&&!s.info.starting;
   if(listed||s.internet_join)s.traversal_result=map.internet.valid()?"ROUTER MAPPING AVAILABLE":
       candidate.valid()?"STUN ENDPOINT AVAILABLE":map.probing?"CHECKING ROUTER":"NO PUBLIC UDP ENDPOINT YET";
   s.browser.tick(now,internet,s.info.players,listed);
   for(const auto& [destination,probe]:s.browser.rendezvous(candidate))s.udp.send(destination,probe.view());
  }
  if(!s.info.hosting&&(s.info.relayed||s.udp.is_open())&&!s.info.connected){
   if(!s.connect_started)s.connect_started=now;
   else if(now-s.connect_started>(s.internet_join?30000:20000)){
    s.fail(s.internet_join?"DIRECT INTERNET CONNECTION TIMED OUT":s.direct_room?
      "CAN'T REACH HOST - TRY HAVING A FRIEND HOST":"LINK CONNECTION TIMED OUT");
    return;
   }
  }else s.connect_started=0;
  if(s.info.relayed){
   auto error=s.relay.error();if(!error.empty()){s.fail(error);return;}
   if(!s.relay.ready())return;
   if(!s.relay_admitted){
    auto a=s.relay.admission();
    if(a.room.capacity!=4){s.fail("UPDATE THE LOBBY SERVER FOR FOUR CABINETS");return;}
    if(!s.info.hosting){
     SessionId admitted_id{};Key admitted_key{};
     const bool valid=parse_invitation(a.invitation,admitted_id,admitted_key)&&admitted_id==a.room.id&&
       (s.public_admission||(admitted_id==s.id&&sodium_memcmp(admitted_key.data(),s.secret.data(),s.secret.size())==0));
     if(valid){s.secret=admitted_key;s.id=admitted_id;}
     sodium_memzero(admitted_key.data(),admitted_key.size());
     if(!valid){s.fail("Invalid relay invitation");return;}
    }
    s.local_peer=a.peer;s.info.node=a.seat;s.info.room=hex(s.id);s.info.invite_code=a.room.code;s.relay_admitted=true;
    if(s.automatic&&public_candidate(a.udp_broker,s.broker)){try{s.udp.open();}catch(const std::exception&){s.broker={};s.udp.close();}}
    sodium_memzero(a.token.data(),a.token.size());sodium_memzero(a.invitation.data(),a.invitation.size());
   }
   s.membership();if(!s.info.relayed)return;
   if(s.udp.is_open()){
    if(!s.last_register||now-s.last_register>=1000){s.register_route();s.last_register=now;}
    for(auto& p:s.peers)if(p){
     auto address=s.relay.direct_candidate(u16(p->peer.address));Endpoint candidate;
     if(address&&public_candidate(address->endpoint,candidate)&&candidate!=p->candidate){p->candidate=candidate;p->direct=false;}
    }
    for(unsigned n=0;n<96;++n){Endpoint from;Packet p;if(!s.udp.receive(from,p))break;s.packet(from,p,true);}
   }
  }
  for(unsigned n=0;n<192;++n){
   Endpoint from;Packet p;
   if(s.info.relayed){u16 peer;if(!s.relay.receive(peer,p))break;from=Endpoint::relayed(peer);}
   else{
    if(!s.udp.receive(from,p))break;
    if(s.stun.receive(from,p,now))continue;
    if(const auto candidate=s.browser.accept_rendezvous(from,p)){
     if(s.join_addresses.size()<3&&std::find(s.join_addresses.begin(),s.join_addresses.end(),*candidate)==s.join_addresses.end())
      s.join_addresses.push_back(*candidate);
     continue;
    }
   }
   s.packet(from,p,false);
  }
  for(auto& p:s.peers)if(p)if(const auto reason=p->poll()){
   if(!s.info.relayed&&s.info.hosting&&!s.info.starting&&!s.info.playing){
    p.reset();s.info.local_ready=false;s.info.status="HOSTING - WAITING FOR PLAYER";
   }else{s.fail(reason,p->failure_snapshot());return;}
  }
  s.status();s.pump_start();
  if(s.internet_join&&s.info.connected){
   s.directory_result=s.browser.directory_status();
   s.browser.stop_connecting();s.stun.stop();s.internet_join=false;
  }
  if(s.direct_room&&s.info.hosting&&!s.info.playing&&!s.info.starting){
   const auto map=s.route.snapshot();
   const auto internet=map.internet.valid()?map.internet:s.stun.address(now);
   if(!s.info.connected)s.info.status=s.lobby_identity?(map.probing&&!internet.valid()?"CHECKING INTERNET CONNECTION":s.browser.host_status()):map.probing?"CHECKING INTERNET CONNECTION":
      map.internet.valid()?"LOBBY OPEN - COPY INVITE":"LOBBY OPEN - LOCAL NETWORK";
  }
 }catch(const std::exception&){s.fail("NETWORK SESSION FAILED");}
}
void CabinetLink::request_start(){
 std::lock_guard lock(state->mutex);
 auto& s=*state;
 if(!s.info.hosting||!s.info.connected||!s.info.local_ready||!s.info.peer_ready||s.info.starting||s.start_consumed)
  throw std::runtime_error("All connected players must be Ready");
 s.starting_roster=s.info.roster;s.start_requested_at=s.now;s.info.starting=true;
 if(s.info.relayed)s.relay.playing(true,s.starting_roster);
}
bool CabinetLink::take_start(){
 std::lock_guard lock(state->mutex);
 auto& s=*state;if(!s.start_deadline||s.now<s.start_deadline||s.start_consumed)return false;
 s.browser.close();s.stun.stop();
 s.start_consumed=true;s.info.playing=true;s.info.starting=false;s.wake_pump.notify_all();return true;
}
bool CabinetLink::send(const CabinetPacket& packet){
 std::lock_guard lock(state->mutex);
 return state->enqueue_local(packet);
}
std::vector<CabinetPacket> CabinetLink::receive(std::size_t count){
 std::lock_guard lock(state->mutex);
 return state->drain(count);
}
CabinetLinkInfo CabinetLink::info(bool include_invitation)const{
 std::lock_guard lock(state->mutex);
 return state->snapshot(include_invitation);
}
CabinetExchange CabinetLink::exchange(std::vector<CabinetPacket> outgoing,std::size_t receive_limit,bool pump,uint64_t now){
 std::lock_guard lock(state->mutex);
 CabinetExchange result;
 // Retain the original allocation and stable FIFO order for packets backpressured by the peer.
 std::erase_if(outgoing,[&](const auto& packet){return state->enqueue_local(packet);});
 if(pump)pump_locked(now);
 result.info=state->snapshot(false);
 result.packets=state->drain(receive_limit);
 result.unsent=std::move(outgoing);
 return result;
}
void CabinetLink::report(const std::filesystem::path& p)const{
 std::lock_guard lock(state->mutex);
 const auto i=state->snapshot(false);std::ofstream f(p);f<<"{\"status\":"<<rhk::json_quote(i.status)<<",\"node\":"<<i.node<<",\"roster\":"<<i.roster
  <<",\"connected\":"<<(i.connected?"true":"false")<<",\"relayed\":"<<(i.relayed?"true":"false")<<",\"direct_path\":"<<(i.direct_path?"true":"false")
  <<",\"directory\":"<<rhk::json_quote(state->directory_result.empty()?state->browser.directory_status():state->directory_result)
  <<",\"traversal\":"<<rhk::json_quote(state->traversal_result)
  <<",\"sent\":"<<i.sent<<",\"received\":"<<i.received<<",\"rejected\":"<<i.rejected<<",\"retransmitted\":"<<i.retransmitted
  <<",\"fast_repairs\":"<<i.fast_repairs<<",\"peak_smoothed_peer_rtt_ms\":"<<i.peer_rtt_ms
  <<",\"peak_send_queue\":"<<i.max_send_queue<<",\"send_backpressure\":"<<i.send_backpressure
  <<",\"protection_datagrams\":"<<i.protection_datagrams<<",\"parity_recovered\":"<<i.parity_recovered;
 if(const auto& failure=state->failure){
  f<<",\"failure\":{\"seat\":"<<failure->seat<<",\"last_authenticated_packet_age_ms\":"<<failure->silence_ms
   <<",\"peer_rtt_ms\":"<<failure->rtt_ms<<",\"oldest_unacknowledged_id\":"<<failure->oldest_id
   <<",\"oldest_unacknowledged_age_ms\":"<<failure->oldest_age_ms<<",\"transmission_attempts\":"<<failure->attempts
   <<",\"receive_queue\":"<<failure->incoming<<",\"send_queue\":"<<failure->unsent
   <<",\"reassembly_queue\":"<<failure->reassembly
   <<",\"peer_confirmed_buffered\":"<<(failure->remote_buffered?"true":"false")<<'}';
 }
 f<<"}\n";
}
