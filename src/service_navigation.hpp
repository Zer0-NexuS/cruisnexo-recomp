#pragma once
#include <cstdint>
struct ServiceNavigation {
 bool active=false;uint64_t minimum_hold_until=0;
 void request(uint64_t now){active=true;minimum_hold_until=now+100000000;}
 void observe_game_loop(bool running,bool test_held,uint64_t now){if(active&&running&&!test_held&&now>=minimum_hold_until)active=false;}
};
