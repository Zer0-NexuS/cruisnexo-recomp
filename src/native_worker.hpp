#pragma once
#include "diagnostic_breadcrumbs.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif
inline uint64_t native_thread_cpu_nanoseconds(){
#ifdef _WIN32
 FILETIME c,e,k,u;if(!GetThreadTimes(GetCurrentThread(),&c,&e,&k,&u))return 0;
 auto ticks=[](FILETIME t){return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};return (ticks(k)+ticks(u))*100;
#else
 timespec t{};if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t))return 0;return uint64_t(t.tv_sec)*1000000000+uint64_t(t.tv_nsec);
#endif
}
struct NativeWorkerStats {uint64_t thread_id=0,completed_jobs=0,active_nanoseconds=0,thread_cpu_nanoseconds=0;};
class NativeWorker {
 const size_t capacity;
 std::mutex mutex;std::condition_variable available,space;
 std::deque<std::function<void()>> jobs;bool closing=false;
 std::atomic<uint64_t> thread_id{0},completed{0},active_ns{0},cpu_ns{0};
 const char* role;
 std::thread thread;
 static size_t checked(size_t n){if(!n)throw std::invalid_argument("Empty worker queue");return n;}
 void run(){
  diagnostic::thread(role);
  thread_id=std::hash<std::thread::id>{}(std::this_thread::get_id());
  for(;;){
   std::function<void()> job;
   diagnostic::phase("worker-idle");
   {std::unique_lock lock(mutex);available.wait(lock,[&]{return closing||!jobs.empty();});if(jobs.empty())return;job=std::move(jobs.front());jobs.pop_front();space.notify_one();}
   diagnostic::phase("worker-job");
   const auto begin=std::chrono::steady_clock::now();const auto cpu_begin=native_thread_cpu_nanoseconds();job();const auto cpu_end=native_thread_cpu_nanoseconds();
   if(cpu_end>=cpu_begin)cpu_ns+=cpu_end-cpu_begin;
   active_ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());++completed;
  }
 }
public:
 explicit NativeWorker(size_t queued=2,const char* name="worker"):capacity(checked(queued)),role(name),thread([this]{run();}){}
 ~NativeWorker(){stop();}
 NativeWorker(const NativeWorker&)=delete;NativeWorker& operator=(const NativeWorker&)=delete;
 template<class Function> auto submit(Function&& f){
  using R=std::invoke_result_t<std::decay_t<Function>>;
  if(std::this_thread::get_id()==thread.get_id())throw std::logic_error("Recursive worker submission");
  auto task=std::make_shared<std::packaged_task<R()>>(std::forward<Function>(f));auto result=task->get_future();
  {std::unique_lock lock(mutex);space.wait(lock,[&]{return closing||jobs.size()<capacity;});if(closing)throw std::runtime_error("Worker stopped");jobs.emplace_back([task]{(*task)();});}
  available.notify_one();return result;
 }
 void stop(){
  {std::lock_guard lock(mutex);closing=true;}available.notify_all();space.notify_all();if(thread.joinable())thread.join();
 }
 NativeWorkerStats stats()const{return {thread_id.load(),completed.load(),active_ns.load(),cpu_ns.load()};}
};
