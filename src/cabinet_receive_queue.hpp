#pragma once

#include "cabinet_link.hpp"
#include "firewire.hpp"

#include <deque>
#include <utility>

class CabinetReceiveQueue {
 static constexpr std::size_t capacity=16;
 std::deque<CabinetPacket> pending;
public:
 std::size_t space()const{return capacity-pending.size();}
 void clear(){pending.clear();}
 void deliver(Firewire& firewire,std::vector<CabinetPacket> received){
  for(auto& packet:received)pending.push_back(std::move(packet));
  while(!pending.empty()){
   const auto& packet=pending.front();
   if(firewire.ingest_packet(packet.isochronous,packet.words,packet.source)==Firewire::Receive::Busy)return;
   pending.pop_front();
  }
 }
};
