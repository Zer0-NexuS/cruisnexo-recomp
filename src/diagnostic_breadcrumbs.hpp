#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <thread>

// Only bounded atomic snapshots enter the execution path. Disk I/O and hang
// inspection belong to the diagnostic monitor, never the instruction loop.
namespace diagnostic {
inline uint64_t milliseconds() noexcept {
 return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
struct ThreadState {
 std::atomic<const char*> role{nullptr},phase{"starting"};
 std::atomic<uint64_t> id{0},updated{0},value{0};
};
inline std::array<ThreadState,16> threads;
inline std::atomic<unsigned> thread_count{0};
inline thread_local ThreadState* current=nullptr;
inline std::atomic<uint64_t> game_updated{0},game_cycles{0},game_instructions{0};
inline std::atomic<uint32_t> game_pc{0};
inline std::atomic<bool> game_active{false};
inline void thread(const char* role) noexcept {
 if(!current){const auto slot=thread_count.fetch_add(1);if(slot>=threads.size())return;current=&threads[slot];current->id=std::hash<std::thread::id>{}(std::this_thread::get_id());}
 current->role=role;current->updated=milliseconds();
}
inline void phase(const char* name,uint64_t value=0) noexcept {
 if(current){current->phase=name;current->value=value;current->updated=milliseconds();}
}
inline void game(uint32_t pc,uint64_t cycles,uint64_t instructions) noexcept {
 game_pc=pc;game_cycles=cycles;game_instructions=instructions;game_updated=milliseconds();
}
struct Phase {
 const char* previous;
 explicit Phase(const char* name,uint64_t value=0):previous(current?current->phase.load():"idle"){phase(name,value);}
 ~Phase(){phase(previous);}
};
}
