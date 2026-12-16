#pragma once
#include "native_worker.hpp"
// Bounded RPC queue for SDL and Vulkan's owning application thread. Callers
// retain arguments until completion; exceptions return through the same future.
class MainThreadExecutor {
 const std::thread::id owner=std::this_thread::get_id();
 const size_t capacity;
 std::mutex mutex;std::condition_variable available,space;
 std::deque<std::function<void()>> jobs;bool closed=false;
 NativeWorkerStats counters{std::hash<std::thread::id>{}(owner),0,0,0};
 std::atomic<uint64_t> roundtrip_ns{0},dispatch_ns{0},maximum_dispatch_ns{0};
 struct InvocationTimer {
  std::atomic<uint64_t>& total;std::chrono::steady_clock::time_point begin=std::chrono::steady_clock::now();
  ~InvocationTimer(){total+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());}
 };
public:
 struct TimingStats {uint64_t roundtrip_nanoseconds,dispatch_nanoseconds,maximum_dispatch_nanoseconds;};
 explicit MainThreadExecutor(size_t queued=2):capacity(queued){if(!capacity)throw std::invalid_argument("Empty main-thread queue");}
 MainThreadExecutor(const MainThreadExecutor&)=delete;MainThreadExecutor& operator=(const MainThreadExecutor&)=delete;
 bool is_owner()const{return std::this_thread::get_id()==owner;}
 template<class Function> auto invoke(Function&& f)->std::invoke_result_t<std::decay_t<Function>>{
  using R=std::invoke_result_t<std::decay_t<Function>>;
  if(is_owner())return std::forward<Function>(f)();
  InvocationTimer elapsed{roundtrip_ns};
  auto task=std::make_shared<std::packaged_task<R()>>(std::forward<Function>(f));auto result=task->get_future();
  {std::unique_lock lock(mutex);space.wait(lock,[&]{return closed||jobs.size()<capacity;});if(closed)throw std::runtime_error("Main-thread executor stopped");jobs.emplace_back([this,task,queued=std::chrono::steady_clock::now()]{
    const auto delay=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-queued).count());dispatch_ns+=delay;
    auto maximum=maximum_dispatch_ns.load();while(maximum<delay&&!maximum_dispatch_ns.compare_exchange_weak(maximum,delay)){}
    (*task)();
   });}
  available.notify_one();return result.get();
 }
 bool pump(std::chrono::milliseconds timeout=std::chrono::milliseconds(10)){
  if(!is_owner())throw std::logic_error("Main-thread pump used from worker");
  std::function<void()> job;
  {std::unique_lock lock(mutex);available.wait_for(lock,timeout,[&]{return closed||!jobs.empty();});if(jobs.empty())return false;job=std::move(jobs.front());jobs.pop_front();space.notify_one();}
  diagnostic::Phase phase("main-thread-job");
  const auto begin=std::chrono::steady_clock::now();const auto cpu_begin=native_thread_cpu_nanoseconds();job();const auto cpu_end=native_thread_cpu_nanoseconds();
  if(cpu_end>=cpu_begin)counters.thread_cpu_nanoseconds+=cpu_end-cpu_begin;
  counters.active_nanoseconds+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());++counters.completed_jobs;return true;
 }
 template<class Result> Result finish(std::future<Result>& result){
  while(result.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready)pump();return result.get();
 }
 NativeWorkerStats stats()const{if(!is_owner())throw std::logic_error("Main-thread stats require owner");return counters;}
 TimingStats timing_stats()const{return {roundtrip_ns.load(),dispatch_ns.load(),maximum_dispatch_ns.load()};}
 void close(){if(!is_owner())throw std::logic_error("Main-thread close requires owner");{std::lock_guard lock(mutex);if(!jobs.empty())throw std::logic_error("Main-thread jobs remain");closed=true;}available.notify_all();space.notify_all();}
};
