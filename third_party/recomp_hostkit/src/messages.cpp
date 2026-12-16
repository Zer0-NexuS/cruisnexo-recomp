#include "recomp_hostkit/messages.hpp"
namespace rhk::net {
Packet encode(const Message& m){Packet p;Writer w(p);w.u8v(u8(m.kind));w.u64v(m.match);
 switch(m.kind){
 case MessageKind::Inputs:if(!m.count||m.count>input_batch)throw std::runtime_error("Invalid input batch");w.u64v(m.base);w.u64v(m.ack);w.u64v(m.frame);w.u8v(m.count);for(unsigned i=0;i<m.count;++i){if(m.input[i]&~pad_mask)throw std::runtime_error("Invalid input mask");w.u64v(m.input[i]);}break;
 case MessageKind::Feed:if(!m.count||m.count>input_batch)throw std::runtime_error("Invalid replay batch");w.u64v(m.base);w.u64v(m.frame);w.u8v(m.count);for(unsigned i=0;i<m.count;++i){if((m.feed[i].p1|m.feed[i].p2)&~pad_mask)throw std::runtime_error("Invalid replay input");w.u64v(m.feed[i].p1);w.u64v(m.feed[i].p2);}break;
 case MessageKind::FeedAck:w.u64v(m.ack);break;
 case MessageKind::Checksum:w.u64v(m.frame);w.bytes(m.checksum);break;
 case MessageKind::Status:if(m.spectators>max_spectators)throw std::runtime_error("Invalid spectator count");w.u8v(m.spectators);w.u8v(m.player_connected?1:0);w.u64v(m.frame);break;
 case MessageKind::Ready:case MessageKind::Begin:case MessageKind::BeginAck:case MessageKind::Go:case MessageKind::Leave:case MessageKind::Ping:case MessageKind::End:break;
 default:throw std::runtime_error("Invalid network message");}
 if(!w.valid())throw std::runtime_error("Network message overflow");return p;
}
bool decode(std::span<const u8> p,Message& m){
 if(p.empty()||p.size()>max_packet-header_size-16)return false;m=Message{};Reader r(p);m.kind=MessageKind(r.u8v());m.match=r.u64v();
 switch(m.kind){
 case MessageKind::Inputs:m.base=r.u64v();m.ack=r.u64v();m.frame=r.u64v();m.count=r.u8v();if(!m.count||m.count>input_batch||m.base>UINT64_MAX-m.count)return false;for(unsigned i=0;i<m.count;++i){m.input[i]=r.u64v();if(m.input[i]&~pad_mask)return false;}break;
 case MessageKind::Feed:m.base=r.u64v();m.frame=r.u64v();m.count=r.u8v();if(!m.count||m.count>input_batch||m.base>UINT64_MAX-m.count)return false;for(unsigned i=0;i<m.count;++i){m.feed[i]={r.u64v(),r.u64v()};if((m.feed[i].p1|m.feed[i].p2)&~pad_mask)return false;}break;
 case MessageKind::FeedAck:m.ack=r.u64v();break;
 case MessageKind::Checksum:m.frame=r.u64v();r.bytes(m.checksum);break;
 case MessageKind::Status:{m.spectators=r.u8v();auto player=r.u8v();m.frame=r.u64v();if(m.spectators>max_spectators||player>1)return false;m.player_connected=player!=0;break;}
 case MessageKind::Ready:case MessageKind::Begin:case MessageKind::BeginAck:case MessageKind::Go:case MessageKind::Leave:case MessageKind::Ping:case MessageKind::End:break;
 default:return false;}
 return m.base<max_frame&&m.ack<max_frame&&m.frame<max_frame&&r.done();
}
bool client_may_send(Role role,MessageKind k){if(k==MessageKind::Ready||k==MessageKind::BeginAck||k==MessageKind::Leave||k==MessageKind::Ping)return true;if(role==Role::Player)return k==MessageKind::Inputs||k==MessageKind::Checksum;return k==MessageKind::FeedAck;}
bool server_may_send(Role role,MessageKind k){if(k==MessageKind::Begin||k==MessageKind::Go||k==MessageKind::Status||k==MessageKind::Leave||k==MessageKind::Ping||k==MessageKind::End)return true;return role==Role::Player?(k==MessageKind::Inputs||k==MessageKind::Checksum):(k==MessageKind::Feed||k==MessageKind::Checksum);}
}
