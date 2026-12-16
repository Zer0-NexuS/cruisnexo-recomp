#pragma once

#include "recomp_hostkit/udp.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace lobby_browser {
using namespace rhk::net;

struct Room {
 Key owner{};
 SessionId room{};
 Key admission{};
 Endpoint address{};
 std::string name;
 unsigned players=0;
 u64 sequence=0,expires=0;
 bool local=false;
};

class Identity {
 Key public_key{};
 std::array<u8,64> signing_key{};
public:
 Identity();
 ~Identity();
 Identity(const Identity&)=delete;
 Identity& operator=(const Identity&)=delete;
 const Key& key()const{return public_key;}
 Packet sign(Packet packet)const;
 static bool verify(const Packet& packet,const Key& key);
};

// A payload publishes one listing. An empty argument reads the list.
using Exchange=std::function<std::string(std::optional<std::string_view>)>;

class Browser {
 struct State;
 std::unique_ptr<State> state;
public:
 explicit Browser(Key build,Exchange transport={});
 ~Browser();
 void host(const Identity& owner,const SessionId& room,const Key& admission,std::string name,u16 port);
 void close();
 void connect(Room room);
 void stop_connecting();
 std::vector<std::pair<Endpoint,Packet>> rendezvous(Endpoint candidate);
 std::optional<Endpoint> accept_rendezvous(Endpoint source,const Packet& packet)const;
 void browsing(bool active);
 void refresh();
 void tick(u64 now_ms,Endpoint public_address,unsigned players,bool joinable);
 std::vector<Room> rooms()const;
 std::optional<Room> find(std::string_view id)const;
 std::string search_status()const;
 std::string host_status()const;
 std::string directory_status()const;
};

std::string room_id(const Room& room);
}
