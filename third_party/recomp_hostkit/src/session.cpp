#include "recomp_hostkit/session.hpp"
#include <sodium.h>
#include <algorithm>
#include <chrono>
#include <optional>
#include <cstring>
#ifdef RHK_NET_TRACE
#include <iostream>
#define NET_TRACE(x) do{std::cerr<<x<<'\n';}while(false)
#else
#define NET_TRACE(x) do{}while(false)
#endif
namespace rhk::net {
namespace {
constexpr u16 discovery_port=29871;constexpr u64 history_capacity=1u<<18;
constexpr u64 timeout_ms=10000,handshake_timeout_ms=15000;
struct TokenBucket{double tokens=16;u64 last=0;bool take(u64 now){if(now>=last)tokens=std::min(16.0,tokens+double(now-last)*0.008);last=now;if(tokens<1)return false;tokens-=1;return true;}};
struct Peer {
 Endpoint address{};Role role=Role::Player;bool ready=false,begin_ack=false,control_seen=false;u64 control_sequence=0;
 Packet hello{},welcome{};std::unique_ptr<Channel> channel;
 u64 last_seen=0,last_handshake=0,feed_ack=0,last_feed=0;
 std::optional<std::pair<u64,Digest>> pending_hash;
};
struct ReplayLog {
 std::vector<Pads> data=std::vector<Pads>(history_capacity);u64 end=0;
 u64 begin()const{return end>history_capacity?end-history_capacity:0;}
 void append(u64 frame,Pads input){if(frame!=end)throw std::runtime_error("Replay input order failed");data[frame%history_capacity]=input;++end;}
 bool get(u64 frame,Pads& out)const{if(frame<begin()||frame>=end)return false;out=data[frame%history_capacity];return true;}
};
bool role_byte(u8 r){return r==u8(Role::Player)||r==u8(Role::Spectator);}
}
struct Session::Impl {
 std::size_t snapshot_limit;Info info;Factory factory;std::string lobby_name="PLAYER LOBBY";Key game{},player_secret{},spectator_secret{};SessionId id{},client_nonce{},probe{};
 Udp socket,discovery;std::unique_ptr<Relay> relay;Endpoint server{},selection{};std::array<std::unique_ptr<Peer>,1+max_spectators> peers{};
 std::unique_ptr<Peer> remote;std::unique_ptr<Ephemeral> ephemeral;Packet hello{};Role role=Role::Player;
 std::unique_ptr<Machine> machine;std::unique_ptr<Rollback> rollback;std::unique_ptr<ReplayLog> log;
 struct WatchFrame{u64 tag=no_frame;Pads input;};std::array<WatchFrame,256> watch{};u64 watch_received=0,host_confirmed=0;
 u64 now=0,opened=0,last_send=0,last_connect_send=0,last_status=0,last_discover=0,match=0,last_hash=0,last_commit_progress=0,last_committed=0;
 bool clock_initialized=false;TokenBucket hellos,probes;std::vector<std::int16_t> audio;std::vector<Effect> effects;
 bool send_raw(Endpoint to,std::span<const u8> data){return relay?(to.relay&&relay->send(u16(to.address),data)):socket.send(to,data);}
 bool receive_raw(Endpoint& source,Packet& packet){if(relay){u16 peer=0;if(!relay->receive(peer,packet))return false;source=Endpoint::relayed(peer);return true;}return socket.receive(source,packet);}
 explicit Impl(std::size_t limit):snapshot_limit(limit){if(!limit||limit>64*1024*1024)throw std::invalid_argument("Invalid session snapshot limit");if(sodium_init()<0)throw std::runtime_error("Secure network initialization failed");}
 ~Impl(){sodium_memzero(player_secret.data(),player_secret.size());sodium_memzero(spectator_secret.data(),spectator_secret.size());}
 unsigned spectators()const{unsigned count=0;for(unsigned i=1;i<peers.size();++i)if(peers[i]&&peers[i]->ready)++count;return count;}
 void send(Peer& peer,const Message& m){if(!peer.channel)return;auto plain=encode(m);auto packet=peer.channel->seal(plain.view());send_raw(peer.address,packet.view());}
 void broadcast(const Message& m){for(auto& p:peers)if(p&&p->ready)send(*p,m);}
 void clear_machine(){rollback.reset();machine.reset();log.reset();audio.clear();effects.clear();match=0;watch_received=host_confirmed=0;watch.fill({});for(auto& x:watch)x.tag=no_frame;info.frame=info.confirmed=info.behind=info.rollbacks=0;}
 void leave(bool notify=true){if(notify){Message m;m.kind=MessageKind::Leave;m.match=match;if(info.host)broadcast(m);else if(remote&&remote->channel)send(*remote,m);}clear_machine();peers={};remote.reset();ephemeral.reset();socket.close();discovery.close();relay.reset();sodium_memzero(player_secret.data(),player_secret.size());sodium_memzero(spectator_secret.data(),spectator_secret.size());hello={};info=Info{};selection={};}
 void fail(std::string text){leave();info.phase=Phase::Failed;info.status=std::move(text);}
 void update_info(){if(info.host){info.spectators=spectators();info.player_connected=peers[0]&&peers[0]->ready;}if(machine){info.frame=machine->frame;info.confirmed=rollback?rollback->committed():watch_received;info.behind=host_confirmed>info.frame?host_confirmed-info.frame:0;info.rollbacks=rollback?rollback->rollbacks():0;}}
 void commit(){if(!rollback)return;rollback->commit([&](u64 f,Pads input,std::span<const std::int16_t> samples,std::span<const Effect> fx,const Digest*){if(info.host&&log)log->append(f,input);if(audio.size()+samples.size()>48000)audio.clear();audio.insert(audio.end(),samples.begin(),samples.end());if(effects.size()+fx.size()>1024)effects.clear();effects.insert(effects.end(),fx.begin(),fx.end());});if(rollback->committed()!=last_committed){last_committed=rollback->committed();last_commit_progress=now;}}
 void make_machine(u64 seed){clear_machine();machine=std::make_unique<Machine>(factory(),seed,snapshot_limit);if(role==Role::Player)rollback=std::make_unique<Rollback>(*machine,info.host?0:1,info.config.input_delay,info.config.prediction);if(info.host)log=std::make_unique<ReplayLog>();last_commit_progress=now;last_committed=0;last_hash=0;}
 void end_match(){if(info.host){if(relay)relay->playing(false);Message m;m.kind=MessageKind::End;m.match=match;broadcast(m);}clear_machine();info.phase=info.host?Phase::Hosting:Phase::Lobby;info.status="LOBBY READY";for(auto& p:peers)if(p){p->begin_ack=false;p->feed_ack=0;p->pending_hash.reset();}}
 void begin_for(Peer& p){Message m;m.kind=MessageKind::Begin;m.match=match;send(p,m);p.last_handshake=now;}
 void drop(unsigned index){bool player=index==0;peers[index].reset();if(player&&machine)end_match();update_info();}
 void on_hello(Endpoint source,std::span<const u8> packet){
  NET_TRACE("hello received: host="<<info.host<<" bytes="<<packet.size());if(!info.host||packet.size()!=handshake_size||!role_byte(packet[header_size])||!hellos.take(now))return;Role claimed=Role(packet[header_size]);const Key& secret=claimed==Role::Player?player_secret:spectator_secret;Hello h;bool authenticated=read_hello(packet,id,secret,h);NET_TRACE("hello authentication="<<authenticated<<" game="<<(h.game==game));if(!authenticated)return;if(h.game!=game){Ephemeral incompatible;auto response=make_welcome(id,secret,incompatible,claimed,game,info.config,random_id(),packet);send_raw(source,response.view());return;}
  for(auto& p:peers)if(p&&p->address==source){if(p->hello.view().size()==packet.size()&&std::equal(packet.begin(),packet.end(),p->hello.bytes.begin())){send_raw(source,p->welcome.view());p->last_handshake=now;}return;}
  unsigned slot=0;if(claimed==Role::Player){if(peers[0])return;}else{if(log&&log->begin())return;for(slot=1;slot<peers.size()&&peers[slot];++slot){}if(slot==peers.size())return;}
  auto p=std::make_unique<Peer>();p->address=source;p->role=claimed;p->hello.size=packet.size();std::copy(packet.begin(),packet.end(),p->hello.bytes.begin());Ephemeral key;p->welcome=make_welcome(id,secret,key,claimed,game,info.config,random_id(),packet);ChannelKeys keys;if(!derive_keys(true,key,h.pub,secret,packet,p->welcome.view(),keys))return;p->channel=std::make_unique<Channel>(keys);p->last_seen=p->last_handshake=now;send_raw(source,p->welcome.view());peers[slot]=std::move(p);
 }
 void on_welcome(Endpoint source,std::span<const u8> packet){if(info.host||info.phase!=Phase::Connecting||source!=server||!ephemeral)return;Welcome w;const Key& secret=role==Role::Player?player_secret:spectator_secret;if(!read_welcome(packet,id,secret,hello.view(),w)||w.role!=role)return;if(w.game!=game){fail("HOST GAME BUILD / RULES DO NOT MATCH");return;}ChannelKeys keys;if(!derive_keys(false,*ephemeral,w.pub,secret,hello.view(),packet,keys))return;remote=std::make_unique<Peer>();remote->address=source;remote->role=role;remote->channel=std::make_unique<Channel>(keys);remote->ready=true;remote->last_seen=now;ephemeral.reset();sodium_memzero(player_secret.data(),player_secret.size());sodium_memzero(spectator_secret.data(),spectator_secret.size());info.config=w.config;info.phase=Phase::Lobby;info.status=role==Role::Player?"CONNECTED - WAITING FOR HOST":"SPECTATOR CONNECTED";Message ready;ready.kind=MessageKind::Ready;send(*remote,ready);last_send=now;}
 bool check_hash(Peer& p,const Message& m){if(!machine)return true;if(m.frame>machine->frame+history_capacity)return false;if(m.frame>=machine->frame){if(role==Role::Player&&m.frame>machine->frame+32)return false;p.pending_hash=std::pair{m.frame,m.checksum};return true;}Digest own{};if(rollback){if(rollback->frame_digest(m.frame,own)&&own!=m.checksum)return false;}else if((m.frame+1)%30==0&&m.frame+1==machine->frame){if(machine->digest()!=m.checksum)return false;}return true;}
 bool receive_player(const Message& m){if(!rollback)return false;if(m.kind==MessageKind::Inputs){if(m.frame>rollback->frame()+64||m.ack>rollback->local_ready())return false;for(unsigned i=0;i<m.count;++i)if(!rollback->receive_input(m.base+i,m.input[i]))return false;if(!rollback->acknowledge(m.ack))return false;rollback->reconcile();commit();return true;}return true;}
 void on_host_message(unsigned index,Peer& p,const Message& m){
  if(!client_may_send(p.role,m.kind)){drop(index);return;}
  if(m.kind==MessageKind::Leave){drop(index);return;}
  if(m.kind==MessageKind::Ready){p.ready=true;if(machine)begin_for(p);update_info();return;}
  if(!p.ready)return;
  if(m.kind==MessageKind::Ping)return;
  if(!match||m.match!=match)return;
  if(m.kind==MessageKind::BeginAck){p.begin_ack=true;Message go;go.kind=MessageKind::Go;go.match=match;send(p,go);if(index==0&&info.phase==Phase::Starting){info.phase=Phase::Playing;info.status="ONLINE MATCH";}return;}
  if(!p.begin_ack)return;
  if(m.kind==MessageKind::Inputs){if(!receive_player(m)){drop(index);return;}}
  else if(m.kind==MessageKind::FeedAck){if(!log||m.ack>log->end||m.ack<log->begin()){drop(index);return;}p.feed_ack=std::max(p.feed_ack,m.ack);}
  else if(m.kind==MessageKind::Checksum&&!check_hash(p,m)){fail("MATCH DESYNC - CONNECTION CLOSED");}
 }
 void on_client_message(Peer& p,const Message& m,u64 sequence){
  if(m.kind==MessageKind::Begin||m.kind==MessageKind::End){if(p.control_seen&&sequence<=p.control_sequence)return;p.control_seen=true;p.control_sequence=sequence;}
  if(!server_may_send(role,m.kind)){fail("INVALID HOST MESSAGE");return;}
  if(m.kind==MessageKind::Leave){fail("HOST CLOSED THE LOBBY");return;}
  if(m.kind==MessageKind::Status){if(m.match!=match)return;info.spectators=m.spectators;info.player_connected=m.player_connected;host_confirmed=std::max(host_confirmed,m.frame);return;}
  if(m.kind==MessageKind::Ping)return;
  if(m.kind==MessageKind::Begin){if(!m.match)return;if(m.match!=match){if(machine)end_match();make_machine(m.match);match=m.match;info.phase=Phase::Starting;info.status="SYNCHRONIZING MATCH";p.pending_hash.reset();}p.begin_ack=true;Message ack;ack.kind=MessageKind::BeginAck;ack.match=match;send(p,ack);return;}
  if(!match||m.match!=match)return;
  if(m.kind==MessageKind::End){end_match();return;}
  if(m.kind==MessageKind::Go){if(info.phase==Phase::Starting){info.phase=role==Role::Player?Phase::Playing:Phase::Watching;info.status=role==Role::Player?"ONLINE MATCH":"WATCHING MATCH";}return;}
  if(m.kind==MessageKind::Inputs){if(info.phase==Phase::Starting){info.phase=Phase::Playing;info.status="ONLINE MATCH";}if(!receive_player(m))fail("INVALID REMOTE INPUT STREAM");}
  else if(m.kind==MessageKind::Feed){if(!machine)return;if(m.base>machine->frame+watch.size()||m.frame<m.base+m.count||m.frame>machine->frame+history_capacity){fail("INVALID SPECTATOR REPLAY");return;}host_confirmed=std::max(host_confirmed,m.frame);for(unsigned i=0;i<m.count;++i){u64 f=m.base+i;if(f<machine->frame)continue;if(f>=machine->frame+watch.size())continue;auto& x=watch[f%watch.size()];if(x.tag==f&&x.input!=m.feed[i]){fail("CONFLICTING REPLAY INPUT");return;}x={f,m.feed[i]};}while(watch[watch_received%watch.size()].tag==watch_received)++watch_received;Message ack;ack.kind=MessageKind::FeedAck;ack.match=match;ack.ack=machine->frame;send(p,ack);if(info.phase==Phase::Starting){info.phase=Phase::Watching;info.status="WATCHING MATCH";}}
  else if(m.kind==MessageKind::Checksum&&!check_hash(p,m))fail("SPECTATOR DESYNC - CONNECTION CLOSED");
 }
 void traffic(Endpoint source,std::span<const u8> packet){
  if(info.host){for(unsigned i=0;i<peers.size();++i){auto* p=peers[i].get();if(!p||p->address!=source)continue;Packet plain;if(!p->channel||!p->channel->open(packet,plain))return;Message m;if(!decode(plain.view(),m)){drop(i);return;}p->last_seen=now;on_host_message(i,*p,m);return;}}
  else if(remote&&source==server){Packet plain;if(!remote->channel->open(packet,plain))return;Message m;if(!decode(plain.view(),m)){fail("INVALID HOST PACKET");return;}remote->last_seen=now;Header header;if(!read_header(packet,header))return;on_client_message(*remote,m,header.sequence);}
 }
 void advert(Endpoint source,const Packet& packet,const Header& h){if(!source.lan()||packet.size!=256||h.id!=probe||h.sequence||now-last_discover>3000)return;Reader r(packet.view().subspan(header_size));u16 port=r.u16v();u8 active=r.u8v(),viewers=r.u8v();SessionId lobby{};Key signature{};std::array<u8,32> name{};r.bytes(lobby);r.bytes(name);r.bytes(signature);Key player{},spectator{};r.bytes(player);r.bytes(spectator);if(port<1024||active>1||viewers>max_spectators||signature!=game||!r.zeros())return;std::string title;bool ended=false;for(u8 c:name){if(!c){ended=true;continue;}if(ended||c<32||c>126)return;title.push_back(char(c));}Endpoint address{source.address,port};for(auto& l:info.lobbies)if(l.address==address){l={address,lobby,title,bool(active),viewers,make_invitation(lobby,player),make_invitation(lobby,spectator)};return;}if(info.lobbies.size()<16)info.lobbies.push_back({address,lobby,title,bool(active),viewers,make_invitation(lobby,player),make_invitation(lobby,spectator)});}
 void discovery_poll(){if(!info.host||!discovery.is_open())return;Endpoint source;Packet packet;for(unsigned budget=0;budget<32&&discovery.receive(source,packet);++budget){Header h;if(packet.size!=128||!source.lan()||!read_header(packet.view(),h)||h.kind!=PacketKind::Discover||h.sequence||!probes.take(now))continue;Reader r(packet.view().subspan(header_size));Key signature{};r.bytes(signature);if(signature!=game||!r.zeros())continue;Packet reply;write_header(reply,PacketKind::Advertisement,h.id);Writer w(reply,header_size);w.u16v(socket.port());w.u8v(machine!=nullptr);w.u8v(u8(spectators()));w.bytes(id);std::array<u8,32> name{};const std::string_view title=lobby_name;std::copy(title.begin(),title.end(),name.begin());w.bytes(name);w.bytes(game);w.bytes(player_secret);w.bytes(spectator_secret);reply.size=256;discovery.send(source,reply.view());}}
 void send_inputs(Peer& p){if(!rollback||!p.ready||!p.begin_ack)return;Message m;m.kind=MessageKind::Inputs;m.match=match;u64 end=rollback->local_ready();m.base=end>input_batch?end-input_batch:0;m.count=u8(end-m.base);m.ack=rollback->remote_received();m.frame=rollback->frame();if(!m.count)return;for(unsigned i=0;i<m.count;++i)if(!rollback->local_input(m.base+i,m.input[i]))return;send(p,m);}
 void send_feed(Peer& p){if(!log||!p.ready||!p.begin_ack)return;if(p.feed_ack<log->begin())return;u64 available=log->end-p.feed_ack;if(!available)return;u64 base=p.feed_ack;for(unsigned batch=0;batch<8&&base<log->end;++batch){Message m;m.kind=MessageKind::Feed;m.match=match;m.base=base;m.frame=log->end;m.count=u8(std::min<u64>(input_batch,log->end-base));for(unsigned i=0;i<m.count;++i)if(!log->get(base+i,m.feed[i]))return;send(p,m);base+=m.count;}}
 void send_hash(Peer& p){if(!rollback||rollback->committed()<30||!p.ready||!p.begin_ack)return;u64 f=(rollback->committed()/30)*30-1;Message m;m.kind=MessageKind::Checksum;m.match=match;m.frame=f;if(rollback->frame_digest(f,m.checksum))send(p,m);}
 void pending_hash(Peer& p){if(p.pending_hash&&machine&&p.pending_hash->first<machine->frame){Message m;m.kind=MessageKind::Checksum;m.frame=p.pending_hash->first;m.checksum=p.pending_hash->second;p.pending_hash.reset();if(!check_hash(p,m))fail("MATCH DESYNC - CONNECTION CLOSED");}}
 void poll(u64 time){
  if(!clock_initialized){now=opened=last_send=last_connect_send=last_status=last_discover=time;clock_initialized=true;}now=std::max(now,time);Endpoint source;Packet packet;
  if(relay){auto error=relay->error();if(!error.empty()){fail(error);return;}if(relay->ready()&&info.phase==Phase::Connecting&&!ephemeral&&!remote){auto admission=relay->admission();Key secret{};SessionId received{};if(!parse_invitation(admission.invitation,received,secret)||received!=id){fail("INVALID RELAY ADMISSION");return;}if(role==Role::Player)player_secret=secret;else spectator_secret=secret;sodium_memzero(secret.data(),secret.size());sodium_memzero(admission.token.data(),admission.token.size());sodium_memzero(admission.invitation.data(),admission.invitation.size());ephemeral=std::make_unique<Ephemeral>();hello=make_hello(id,role==Role::Player?player_secret:spectator_secret,*ephemeral,role,game,random_id());send_raw(server,hello.view());last_connect_send=now;}
   if(!relay->ready()&&now-opened>handshake_timeout_ms){fail("LOBBY SERVICE CONNECTION TIMED OUT");return;}
  }
  for(unsigned budget=0;budget<256&&(socket.is_open()||(relay&&relay->ready()))&&receive_raw(source,packet);++budget){if(!source.valid())continue;Header h;if(!read_header(packet.view(),h))continue;switch(h.kind){case PacketKind::Hello:on_hello(source,packet.view());break;case PacketKind::Welcome:on_welcome(source,packet.view());break;case PacketKind::Traffic:traffic(source,packet.view());break;case PacketKind::Advertisement:advert(source,packet,h);break;default:break;}}
  discovery_poll();
  if(info.phase==Phase::Connecting){if(now-opened>handshake_timeout_ms){fail("CONNECTION FAILED - CHECK INVITE, BUILD AND UDP PORT");return;}if(ephemeral&&now-last_connect_send>=250){send_raw(server,hello.view());last_connect_send=now;}}
  if(info.host){for(unsigned i=0;i<peers.size();++i){auto* p=peers[i].get();if(!p)continue;if(now-p->last_seen>timeout_ms){drop(i);continue;}if(machine&&p->ready&&!p->begin_ack&&now-p->last_handshake>=100)begin_for(*p);pending_hash(*p);if(!info.host)return;}}
  else if(remote){if(now-remote->last_seen>timeout_ms){fail("CONNECTION TIMED OUT");return;}pending_hash(*remote);}
  if(now-last_send>=33){last_send=now;if(info.host){for(auto& p:peers)if(p&&p->ready){if(p->role==Role::Player)send_inputs(*p);else send_feed(*p);}}else if(remote&&remote->ready){if(rollback&&info.phase==Phase::Playing)send_inputs(*remote);else{Message p;p.kind=role==Role::Spectator&&machine?MessageKind::FeedAck:MessageKind::Ready;p.match=match;p.ack=machine?machine->frame:0;send(*remote,p);}}}
  if(now-last_status>=250){last_status=now;if(info.host){Message m;m.kind=MessageKind::Status;m.match=match;m.spectators=u8(spectators());m.player_connected=info.player_connected;m.frame=log?log->end:0;broadcast(m);for(auto& p:peers)if(p&&p->ready)send_hash(*p);}else if(remote){Message p;p.kind=MessageKind::Ping;p.match=match;send(*remote,p);if(rollback)send_hash(*remote);}}
  if(rollback&&info.phase==Phase::Playing&&now-last_commit_progress>timeout_ms){fail("INPUT STREAM STALLED");return;}update_info();
 }
};
Session::Session(std::size_t limit):impl(std::make_unique<Impl>(limit)){}Session::~Session(){impl->leave();}
void Session::host(Factory factory,const Key& game,Config config,u16 port,std::string name){
 if(!factory||!config.valid()||!valid_room_name(name))throw std::invalid_argument("Invalid lobby options");impl->leave();impl->factory=std::move(factory);impl->lobby_name=std::move(name);impl->game=game;impl->socket.open(port);try{impl->discovery.open(discovery_port,false,true);}catch(...){impl->socket.close();throw;}impl->id=random_id();impl->player_secret=random_key();impl->spectator_secret=random_key();impl->role=Role::Player;impl->info.host=true;impl->info.role=Role::Player;impl->info.config=config;impl->info.port=impl->socket.port();impl->info.phase=Phase::Hosting;impl->info.status="LAN / DIRECT LOBBY OPEN";for(auto e:local_endpoints(impl->socket.port()))impl->info.addresses.push_back(e.text());
}
void Session::host_relay(Factory factory,const Key& game,std::string endpoint,std::string name,Config config){
 if(!factory||!config.valid()||!valid_room_name(name))throw std::invalid_argument("Invalid relay lobby options");impl->leave();impl->factory=std::move(factory);impl->game=game;impl->id=random_id();impl->player_secret=random_key();impl->spectator_secret=random_key();impl->role=Role::Player;impl->info.host=true;impl->info.role=Role::Player;impl->info.config=config;impl->info.phase=Phase::Hosting;impl->info.status="OPENING INTERNET LOBBY";impl->opened=impl->now;impl->relay=std::make_unique<Relay>();Room room;room.id=impl->id;room.game=game;room.name=std::move(name);room.config=config;impl->relay->host(std::move(endpoint),room,impl->player_secret,impl->spectator_secret);
}
void Session::join(Factory factory,const Key& game,Endpoint address,std::string_view invitation,Role role){
 if(!factory||!address.valid()||address.relay||address.port<1024||!role_byte(u8(role)))throw std::invalid_argument("Enter a numeric IPv4 address and UDP port");SessionId id;Key secret{};if(!parse_invitation(invitation,id,secret))throw std::invalid_argument("Paste a complete RHK invitation code");impl->leave();impl->factory=std::move(factory);impl->game=game;impl->id=id;impl->role=role;if(role==Role::Player)impl->player_secret=secret;else impl->spectator_secret=secret;sodium_memzero(secret.data(),secret.size());impl->socket.open();impl->server=address;impl->ephemeral=std::make_unique<Ephemeral>();impl->client_nonce=random_id();const Key& key=role==Role::Player?impl->player_secret:impl->spectator_secret;impl->hello=make_hello(id,key,*impl->ephemeral,role,game,impl->client_nonce);impl->info.phase=Phase::Connecting;impl->info.role=role;impl->info.status="CONNECTING";impl->opened=impl->now;impl->last_connect_send=impl->now;impl->socket.send(impl->server,impl->hello.view());impl->last_send=0;
}
void Session::join_relay(Factory factory,const Key& game,std::string endpoint,SessionId room,Role role){
 if(!factory||!role_byte(u8(role)))throw std::invalid_argument("Invalid relay role");impl->leave();impl->factory=std::move(factory);impl->game=game;impl->id=room;impl->role=role;impl->server=Endpoint::relayed(0);impl->info.role=role;impl->info.phase=Phase::Connecting;impl->info.status="JOINING INTERNET LOBBY";impl->opened=impl->now;impl->relay=std::make_unique<Relay>();impl->relay->join(std::move(endpoint),room,game,role);
}
void Session::discover(const Key& game){if(impl->info.busy())throw std::runtime_error("Leave the current lobby before searching");impl->game=game;if(!impl->socket.is_open())impl->socket.open(0,true);impl->probe=random_id();impl->last_discover=impl->now;impl->info.lobbies.clear();Packet p;write_header(p,PacketKind::Discover,impl->probe);Writer w(p,header_size);w.bytes(game);p.size=128;impl->send_raw({0xffffffffu,discovery_port},p.view());impl->info.status="SEARCHING LAN LOBBIES";}
void Session::select_lobby(unsigned index){if(index<impl->info.lobbies.size())impl->selection=impl->info.lobbies[index].address;}
void Session::start_match(){if(!impl->info.host||impl->machine||!impl->peers[0]||!impl->peers[0]->ready)throw std::runtime_error("A connected player is required");u64 seed=0;do{randombytes_buf(&seed,sizeof(seed));}while(!seed);impl->make_machine(seed);impl->match=seed;if(impl->relay)impl->relay->playing(true);impl->info.phase=Phase::Starting;impl->info.status="SYNCHRONIZING MATCH";for(auto& p:impl->peers)if(p&&p->ready){p->begin_ack=false;p->feed_ack=0;impl->begin_for(*p);}}
void Session::end_match(){if(!impl->info.host)throw std::runtime_error("Only the host can end this match");impl->end_match();}
void Session::leave(){impl->leave();}
void Session::poll(u64 now){try{impl->poll(now);}catch(const std::exception&){impl->fail("NETWORK SESSION STOPPED");}}
bool Session::tick(Pad input){if(impl->info.phase!=Phase::Playing||!impl->rollback)return false;bool advanced=impl->rollback->advance(input);impl->commit();impl->update_info();return advanced;}
unsigned Session::catch_up(unsigned budget){if(impl->info.phase!=Phase::Watching||!impl->machine)return 0;unsigned ran=0;while(ran<std::min(budget,12u)&&impl->machine->frame<impl->watch_received){u64 f=impl->machine->frame;const auto& x=impl->watch[f%impl->watch.size()];if(x.tag!=f){impl->fail("SPECTATOR REPLAY BUFFER EXPIRED");break;}impl->machine->step(x.input.p1,x.input.p2);if(impl->host_confirmed<=impl->machine->frame+6){auto& samples=impl->machine->output.audio;if(impl->audio.size()+samples.size()>48000)impl->audio.clear();impl->audio.insert(impl->audio.end(),samples.begin(),samples.end());if(impl->effects.size()+impl->machine->output.effects.size()<=1024)impl->effects.insert(impl->effects.end(),impl->machine->output.effects.begin(),impl->machine->output.effects.end());}impl->machine->output={};++ran;if(impl->remote)impl->pending_hash(*impl->remote);if(!impl->machine)break;}if(ran&&impl->remote&&impl->machine){Message ack;ack.kind=MessageKind::FeedAck;ack.match=impl->match;ack.ack=impl->machine->frame;impl->send(*impl->remote,ack);}impl->update_info();return ran;}
const Info& Session::info()const{return impl->info;}Machine* Session::machine(){return impl->machine.get();}std::vector<std::int16_t> Session::take_audio(){std::vector<std::int16_t> out;out.swap(impl->audio);return out;}
std::vector<Effect> Session::take_effects(){std::vector<Effect> out;out.swap(impl->effects);return out;}
std::string Session::invitation(Role role)const{if(!impl->info.host)return {};return make_invitation(impl->id,role==Role::Player?impl->player_secret:impl->spectator_secret);}
Endpoint Session::selected_lobby()const{return impl->selection;}
}
