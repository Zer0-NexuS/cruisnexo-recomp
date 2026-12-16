#pragma once

#include "recomp_hostkit/udp.hpp"

#include <array>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace lobby_route {
using rhk::net::Endpoint;

bool public_ipv4(Endpoint endpoint);

struct Snapshot {
 Endpoint internet;
 Endpoint local;
 bool probing=false;
};

// STUN must use the same UDP socket that will carry the cabinet connection.
class Stun {
 std::mutex mutex;
 std::vector<Endpoint> servers;
 std::jthread resolver;
 std::array<std::uint8_t,20> request{};
 Endpoint server,mapped;
 std::uint64_t next=0,expires=0;
 std::size_t server_index=0;
 bool active=false,lookup_started=false,waiting=false;
public:
 explicit Stun(std::vector<Endpoint> endpoints={});
 void start();
 void stop();
 void tick(rhk::net::Udp& socket,std::uint64_t now);
 bool receive(Endpoint source,const rhk::net::Packet& packet,std::uint64_t now);
 Endpoint address(std::uint64_t now)const{return now<expires?mapped:Endpoint{};}
};

// Owns the route for the game socket only. Each mapping has a finite lease;
// stopping the worker also closes the separate router-control socket.
class Probe {
 mutable std::mutex mutex;
 std::condition_variable_any work_ready;
 Snapshot latest;
 std::stop_source cancel;
 std::optional<std::uint16_t> pending_port;
 std::jthread worker;
 void run(std::uint16_t port,std::stop_token stop);
public:
 ~Probe();
 void start(std::uint16_t port);
 void stop();
 Snapshot snapshot()const;
};
}
