#pragma once
#include "game.hpp"
namespace rhk::net {
// Bind an existing recomp's native entry points without inheritance. Closures
// must own or safely reference one isolated game instance for their lifetime.
struct GameCallbacks {
 std::function<void(u64)> reset;
 std::function<Bytes()> save;
 std::function<void(std::span<const u8>)> load;
 std::function<Output(Pads)> step;
 std::function<Pad(unsigned,Pad)> predict;
};
class CallbackGame final:public Game {
 GameCallbacks callbacks;
public:
 explicit CallbackGame(GameCallbacks value):callbacks(std::move(value)){if(!callbacks.reset||!callbacks.save||!callbacks.load||!callbacks.step)throw std::invalid_argument("Reset/save/load/step callbacks are required");}
 void reset(u64 seed)override{callbacks.reset(seed);}
 Bytes save()const override{return callbacks.save();}
 void load(std::span<const u8> bytes)override{callbacks.load(bytes);}
 Output step(Pads input)override{return callbacks.step(input);}
 Pad predict(unsigned p,Pad input)const override{return callbacks.predict?callbacks.predict(p,input):input;}
};
}
