#include "dcs_clock_worker.hpp"
#include "dcs2.hpp"
#include "ioasic.hpp"
#include "dcs_address_wait.hpp"
#include <array>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif
namespace {
void pause_cpu(){
#if defined(__x86_64__) || defined(_M_X64)
 _mm_pause();
#else
 std::this_thread::yield();
#endif
}
struct Effect {unsigned kind;uint64_t cycles;int32_t value;unsigned rate;};
thread_local DcsAddressWaitSnapshot last_address_wait_snapshot;
}
const char* dcs_address_wait_backend(){
#ifdef _WIN32
 return "Windows WaitOnAddress/WakeByAddress";
#else
 return "C++ atomic wait (Linux diagnostic)";
#endif
}
DcsAddressWaitSnapshot dcs_address_wait_snapshot(){return last_address_wait_snapshot;}
struct DcsClockWorker::State {
 static constexpr uint64_t capacity=8192;
 Dcs2& board;const std::thread::id client=std::this_thread::get_id();
 std::function<void(bool)> input_empty,output_full;std::function<void(int16_t)> previous_pcm;PcmConsumer pcm;
 alignas(64) std::atomic<uint64_t> target{0},requested{0},wake_epoch{0};
 alignas(64) std::atomic<uint64_t> completed{0},acknowledged{0},packed_status{0},instructions{0},samples{0},progress_epoch{0};
 std::atomic<bool> sleeping{false},client_waiting{false},stopping{false},faulted{false};
 std::atomic<bool> wake_pending{false};
 alignas(64) std::atomic<bool> backpressure_waiting{false};
 std::atomic<uint64_t> backpressure{0};
 alignas(64) std::atomic<uint64_t> head{0};alignas(64) std::atomic<uint64_t> tail{0};
 std::array<Effect,capacity> events;
 Operation operation;uint64_t return_value=0,last_target=0,next_drain=8000,publications=0,transactions=0;
 uint64_t synchronizations=0,client_wait_count=0,client_wait_ns=0,max_client_wait_ns=0;
 const bool address_timing=[](){const auto v=std::getenv("CRUISN_DCS_WAKE_TIMING");return !v||std::string(v)=="1";}();
 alignas(64) DcsAddressSignal client_signal{address_timing};
 alignas(64) DcsAddressSignal worker_signal{address_timing};
 struct ClientWaitTimer {
  State& state;std::chrono::steady_clock::time_point begin=std::chrono::steady_clock::now();
  ~ClientWaitTimer(){const auto elapsed=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());state.client_wait_ns+=elapsed;state.max_client_wait_ns=std::max(state.max_client_wait_ns,elapsed);}
 };
 bool closed=false,delivering=false,client_failed=false;
 std::mutex failure_mutex;std::exception_ptr failure;
 NativeWorker worker{2,"audio-dsp"};std::future<void> running;
 State(Dcs2& d,PcmConsumer sink):board(d),input_empty(d.input_empty),output_full(d.output_full),previous_pcm(d.pcm_sink),pcm(std::move(sink)),last_target(d.now),next_drain(d.now+8000){
  if(!pcm&&previous_pcm)throw std::invalid_argument("Threaded PCM requires a rate-aware sink");
  target=d.now;completed=d.now;publish_status();
  try{
   board.input_empty=[this](bool v){push({0,board.now,v,0});};board.output_full=[this](bool v){push({1,board.now,v,0});};
   board.pcm_sink=[this](int16_t v){push({2,board.now,v,board.sample_rate});};running=worker.submit([this]{run();});
  }catch(...){restore();throw;}
 }
 ~State(){stop();restore();}
 void restore(){board.input_empty=std::move(input_empty);board.output_full=std::move(output_full);board.pcm_sink=std::move(previous_pcm);}
 void check_client()const{if(std::this_thread::get_id()!=client)throw std::logic_error("DCS client thread changed");if(closed)throw std::logic_error("DCS worker stopped");}
 void wake_worker(){wake_epoch.fetch_add(1);client_signal.notify(wake_epoch);}
 void wake_client(){if(client_waiting.load()){progress_epoch.fetch_add(1);worker_signal.notify(progress_epoch);}}
 void publish_status(){packed_status.store(uint64_t(board.host_control())|(uint64_t(board.output)<<16)|(uint64_t(board.host_extra())<<32),std::memory_order_relaxed);instructions.store(board.dsp.instructions,std::memory_order_relaxed);samples.store(board.sample_frames,std::memory_order_relaxed);}
 void push(Effect effect){
  const auto position=head.load(std::memory_order_relaxed);
  while(position-tail.load(std::memory_order_acquire)>=capacity){
   ++backpressure;if(stopping.load())return;wake_client();
   // Publish the intention before observing tail. A consumer that claims this
   // flag either changes that observed value or frees space before the check.
   backpressure_waiting.store(true);const auto available=tail.load();
   if(position-available>=capacity&&!stopping.load())worker_signal.wait(tail,available);
   backpressure_waiting.store(false);
  }
  if(stopping.load())return;events[position%capacity]=effect;head.store(position+1,std::memory_order_release);
 }
 void drain(){
  if(delivering)throw std::logic_error("Reentrant DCS effects");delivering=true;
  try{auto p=tail.load(std::memory_order_relaxed);while(p<head.load(std::memory_order_acquire)){
   const auto event=events[p%capacity];tail.store(++p,std::memory_order_release);
   if(backpressure_waiting.load()&&backpressure_waiting.exchange(false))client_signal.notify(tail);
   if(event.kind==0){if(input_empty)input_empty(event.value!=0);}else if(event.kind==1){if(output_full)output_full(event.value!=0);}else if(pcm)pcm(int16_t(event.value),event.rate);
  }}catch(...){delivering=false;client_failed=true;throw;}delivering=false;
 }
 void check_failure(){if(faulted.load()){std::lock_guard lock(failure_mutex);std::rethrow_exception(failure);}}
 template<class Predicate> void wait(Predicate ready){
  check_failure();if(ready())return;
  ++client_wait_count;ClientWaitTimer timing{*this};
  for(unsigned spin=0;spin<64;++spin){check_failure();if(ready())return;pause_cpu();}
  for(;;){drain();check_failure();if(ready())return;
   client_waiting.store(true);const auto epoch=progress_epoch.load();
   if(!ready()&&!faulted.load()&&head.load(std::memory_order_acquire)==tail.load(std::memory_order_acquire))client_signal.wait(progress_epoch,epoch);
   client_waiting.store(false);
  }
 }
 void run(){
  diagnostic::phase("dsp-clock-loop");
  try{while(!stopping.load()){
   const auto request=requested.load(std::memory_order_acquire);
   if(request!=acknowledged.load(std::memory_order_relaxed)){auto fn=operation;return_value=fn?fn(board):0;publish_status();acknowledged.store(request);wake_client();continue;}
   const auto desired=target.load();
   if(board.now<desired){board.advance_to(std::min(desired,board.now+64));publish_status();completed.store(board.now);wake_client();continue;}
   bool changed=false;for(unsigned spin=0;spin<64;++spin){if(target.load()>board.now||requested.load()!=request||stopping.load()){changed=true;break;}pause_cpu();}if(changed)continue;
   // Sequentially consistent publication/idle handshakes prevent both sides
   // observing the old value and missing a wake-up during the sleep transition.
   // A pending notification is also a reason not to park. This covers the
   // interval between the producer claiming a wake and issuing the OS call.
   wake_pending.store(false);sleeping.store(true);const auto epoch=wake_epoch.load();
   if(target.load()==board.now&&requested.load()==request&&!stopping.load()&&!wake_pending.load())worker_signal.wait(wake_epoch,epoch);
   sleeping.store(false);
  }}catch(...){std::lock_guard lock(failure_mutex);failure=std::current_exception();faulted.store(true);wake_client();}
 }
 void advance_to(uint64_t value){
  check_client();check_failure();if(value<last_target)throw std::invalid_argument("DCS clock moved backwards");if(value==last_target)return;
  last_target=value;++publications;target.store(value);
  // Keep the worker's sleeping flag owned by the worker. The separate pending
  // token coalesces notifications and participates in its pre-park check.
  if(sleeping.load()&&!wake_pending.exchange(true))wake_worker();
  if(value>=next_drain){drain();next_drain=value+8000;}
 }
 DcsClockSnapshot synchronize(){
  check_client();if(delivering)throw std::logic_error("DCS effects cannot reenter device synchronization");
  ++synchronizations;
  wait([&]{return completed.load()>=last_target;});drain();check_failure();const auto status=packed_status.load(std::memory_order_relaxed);
  return {completed.load(),instructions.load(),samples.load(),uint16_t(status),uint16_t(status>>16),uint16_t(status>>32)};
 }
 uint64_t execute(Operation fn){
  synchronize();operation=std::move(fn);const auto request=requested.load()+1;++transactions;requested.store(request,std::memory_order_release);wake_worker();
  wait([&]{return acknowledged.load()>=request;});drain();check_failure();return return_value;
 }
 DcsBootPollResult poll_boot_status(uint64_t first_main_cycle,unsigned polls){
  DcsBootPollResult result;
  last_target=execute([&](Dcs2& d){
   for(unsigned i=0;i<polls;++i){
    d.advance_to((first_main_cycle+uint64_t(i)*8)*8/15);
    result.status=Ioasic::combine_sound_status(d.host_control(),d.host_extra());
    ++result.samples;
    if(result.status&0x40){result.ready=true;break;}
   }
   target.store(d.now);
   completed.store(d.now);
   return d.now;
  });
  return result;
 }
 void stop()noexcept{
  if(closed)return;if(!client_failed&&!faulted.load())try{synchronize();}catch(...){}
  stopping.store(true);wake_worker();tail.store(head.load());client_signal.notify(tail,true);progress_epoch.fetch_add(1);client_signal.notify(progress_epoch,true);
  if(running.valid())running.wait();worker.stop();closed=true;
  last_address_wait_snapshot={client_signal.meter,worker_signal.meter,address_timing};
 }
 DcsClockStats stats()const{return {worker.stats(),publications,transactions,instructions.load(),samples.load(),backpressure.load(),synchronizations,client_wait_count,client_wait_ns,max_client_wait_ns};}
};
DcsClockWorker::DcsClockWorker(Dcs2& d,PcmConsumer p):state(std::make_unique<State>(d,std::move(p))){}
DcsClockWorker::~DcsClockWorker()=default;
void DcsClockWorker::advance_to(uint64_t t){state->advance_to(t);}
DcsClockSnapshot DcsClockWorker::synchronize(){return state->synchronize();}
DcsBootPollResult DcsClockWorker::poll_boot_status(uint64_t first,unsigned count){return state->poll_boot_status(first,count);}
uint64_t DcsClockWorker::execute(Operation f){return state->execute(std::move(f));}
void DcsClockWorker::stop(){state->stop();}
DcsClockStats DcsClockWorker::stats()const{return state->stats();}
