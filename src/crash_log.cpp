#include "crash_log.hpp"
#include "diagnostic_breadcrumbs.hpp"
#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <mutex>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <io.h>
#else
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace crash_log {
namespace {
struct State {
 std::filesystem::path path;
 std::mutex mutex;std::condition_variable wake;bool stopping=false;
 std::thread monitor;
 uint64_t start=diagnostic::milliseconds();
 std::atomic<bool> finished{false},handling_crash{false};
#ifdef _WIN32
 HANDLE output=INVALID_HANDLE_VALUE;HMODULE dbghelp=nullptr;
 decltype(&MiniDumpWriteDump) dump=nullptr;
 wchar_t crash_path[32768]{},hang_path[32768]{};
#else
 int output=-1;
#endif
 ~State(){
  {std::lock_guard lock(mutex);stopping=true;}wake.notify_one();if(monitor.joinable())monitor.join();
#ifdef _WIN32
  if(output!=INVALID_HANDLE_VALUE)CloseHandle(output);
#else
  if(output>=0)close(output);
#endif
 }
};
State* state=nullptr;
void raw(const char* data,size_t size) noexcept {
 if(!state)return;
#ifdef _WIN32
 if(state->output!=INVALID_HANDLE_VALUE){DWORD count;WriteFile(state->output,data,DWORD(size),&count,nullptr);}
#else
 if(state->output>=0){const auto unused=write(state->output,data,size);(void)unused;}
#endif
}
void flush() noexcept {
 if(!state)return;
#ifdef _WIN32
 if(state->output!=INVALID_HANDLE_VALUE)FlushFileBuffers(state->output);
#else
 if(state->output>=0)fsync(state->output);
#endif
}
#ifdef _WIN32
void dump(EXCEPTION_POINTERS* pointers,bool hang) noexcept {
 if(!state||!state->dump)return;
 const auto file=CreateFileW(hang?state->hang_path:state->crash_path,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(file==INVALID_HANDLE_VALUE){event("dump_error","Cannot create minidump file");return;}
 MINIDUMP_EXCEPTION_INFORMATION exception{GetCurrentThreadId(),pointers,FALSE};
 const auto type=MINIDUMP_TYPE(MiniDumpNormal|MiniDumpWithThreadInfo|MiniDumpWithUnloadedModules);
 const bool ok=state->dump(GetCurrentProcess(),GetCurrentProcessId(),file,type,pointers?&exception:nullptr,nullptr,nullptr);
 const auto error=ok?0:GetLastError();FlushFileBuffers(file);CloseHandle(file);
 char message[160];std::snprintf(message,sizeof(message),"type=%s success=%d error=%lu",hang?"hang":"crash",int(ok),static_cast<unsigned long>(error));event("minidump",message);
}
LONG WINAPI unhandled(EXCEPTION_POINTERS* p) {
 if(state&&!state->handling_crash.exchange(true)){
  const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
  const auto fault=reinterpret_cast<uintptr_t>(p->ExceptionRecord->ExceptionAddress);
  char message[320];std::snprintf(message,sizeof(message),"code=0x%08lx address=0x%llx module_base=0x%llx module_offset=0x%llx native_thread=%lu",static_cast<unsigned long>(p->ExceptionRecord->ExceptionCode),static_cast<unsigned long long>(fault),static_cast<unsigned long long>(base),static_cast<unsigned long long>(fault-base),static_cast<unsigned long>(GetCurrentThreadId()));
  event("windows_exception",message);snapshot("unhandled Windows exception");dump(p,false);flush();
 }
 return EXCEPTION_EXECUTE_HANDLER;
}
#else
void signal_handler(int signal) {
 if(state&&!state->handling_crash.exchange(true)){char text[64];std::snprintf(text,sizeof(text),"signal=%d",signal);event("fatal_signal",text);snapshot("fatal signal");flush();}
 raise(signal);
}
#endif
void terminate_handler() noexcept {
 const char* message="uncaught non-standard exception or explicit terminate";
 try{if(auto e=std::current_exception())std::rethrow_exception(e);}catch(const std::exception& e){event("terminate",e.what());message="uncaught C++ exception";}catch(...){}
 event("terminate",message);snapshot("terminate");
#ifdef _WIN32
 dump(nullptr,false);
#endif
 flush();std::abort();
}
}
void event(const char* kind,const char* message) noexcept {
 if(!state)return;
 char text[4096];const int n=std::snprintf(text,sizeof(text),"uptime_ms=%llu event=%s %s\n",static_cast<unsigned long long>(diagnostic::milliseconds()-state->start),kind,message?message:"");
 if(n>0)raw(text,std::min(size_t(n),sizeof(text)-1));
}
void snapshot(const char* reason) noexcept {
 if(!state)return;
 char text[1024];const auto now=diagnostic::milliseconds();
 std::snprintf(text,sizeof(text),"reason=%s pc=0x%08x cycles=%llu instructions=%llu progress_age_ms=%llu active=%d",reason,diagnostic::game_pc.load(),static_cast<unsigned long long>(diagnostic::game_cycles.load()),static_cast<unsigned long long>(diagnostic::game_instructions.load()),static_cast<unsigned long long>(now-diagnostic::game_updated.load()),int(diagnostic::game_active.load()));event("snapshot",text);
 for(unsigned i=0;i<std::min(unsigned(diagnostic::threads.size()),diagnostic::thread_count.load());++i){
  const auto& thread=diagnostic::threads[i];const auto role=thread.role.load();if(!role)continue;
  std::snprintf(text,sizeof(text),"role=%s id=%llu phase=%s value=%llu age_ms=%llu",role,static_cast<unsigned long long>(thread.id.load()),thread.phase.load(),static_cast<unsigned long long>(thread.value.load()),static_cast<unsigned long long>(now-thread.updated.load()));event("thread",text);
 }
}
void install(const char* build_id,const std::filesystem::path& directory) {
 static State storage;
 if(state)return;
 auto root=directory;
 if(root.empty()){
#ifdef _WIN32
  if(const auto value=_wgetenv(L"LOCALAPPDATA"))root=std::filesystem::path(value)/L"FanProjects/CruisnExoticaRecomp/logs";
#else
  if(const auto value=std::getenv("XDG_STATE_HOME"))root=std::filesystem::path(value)/"CruisnExoticaRecomp/logs";
  else if(const auto value=std::getenv("HOME"))root=std::filesystem::path(value)/".local/state/CruisnExoticaRecomp/logs";
#endif
  if(root.empty())root=std::filesystem::temp_directory_path()/"CruisnExoticaRecomp/logs";
 }
 const auto now=std::time(nullptr);std::tm time{};
#ifdef _WIN32
 localtime_s(&time,&now);const auto pid=GetCurrentProcessId();
#else
 localtime_r(&now,&time);const auto pid=getpid();
#endif
 char name[80];std::strftime(name,sizeof(name),"%Y%m%d-%H%M%S",&time);
 storage.path=root/(std::string(name)+"-"+std::to_string(pid));
 std::error_code error;std::filesystem::create_directories(storage.path,error);
 if(error){storage.path=std::filesystem::temp_directory_path()/"CruisnExoticaRecomp-logs"/(std::string(name)+"-"+std::to_string(pid));std::filesystem::create_directories(storage.path);}
#ifdef _WIN32
 storage.output=CreateFileW((storage.path/L"diagnostics.log").c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(storage.output==INVALID_HANDLE_VALUE)throw std::runtime_error("Cannot create crash diagnostics log");
 std::wcsncpy(storage.crash_path,(storage.path/L"crash.dmp").c_str(),32767);std::wcsncpy(storage.hang_path,(storage.path/L"hang.dmp").c_str(),32767);
 storage.dbghelp=LoadLibraryW(L"dbghelp.dll");if(storage.dbghelp)storage.dump=reinterpret_cast<decltype(storage.dump)>(GetProcAddress(storage.dbghelp,"MiniDumpWriteDump"));
 FILE* redirected=nullptr;_wfreopen_s(&redirected,(storage.path/L"run.log").c_str(),L"w",stderr);if(redirected)_dup2(_fileno(stderr),_fileno(stdout));
#else
 storage.output=open((storage.path/"diagnostics.log").c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_APPEND,0600);
 if(storage.output<0)throw std::runtime_error("Cannot create crash diagnostics log");
 if(std::freopen((storage.path/"run.log").c_str(),"w",stderr)){const auto unused=dup2(fileno(stderr),fileno(stdout));(void)unused;}
#endif
 setvbuf(stdout,nullptr,_IONBF,0);setvbuf(stderr,nullptr,_IONBF,0);
 state=&storage;diagnostic::thread("main-presentation");diagnostic::game_updated=diagnostic::milliseconds();
 event("build",build_id);
#ifdef _WIN32
 const auto base=GetModuleHandleW(nullptr);const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const char*>(base)+dos->e_lfanew);
 char image[180];std::snprintf(image,sizeof(image),"loaded_base=0x%llx preferred_base=0x%llx pointer_bits=%u minidump_available=%d",static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(base)),static_cast<unsigned long long>(nt->OptionalHeader.ImageBase),unsigned(sizeof(void*)*8),int(storage.dump!=nullptr));event("windows_image",image);
 SetUnhandledExceptionFilter(unhandled);
#else
 for(int sig:{SIGSEGV,SIGABRT,SIGILL,SIGFPE,SIGBUS}){struct sigaction action{};action.sa_handler=signal_handler;sigemptyset(&action.sa_mask);action.sa_flags=SA_RESETHAND;sigaction(sig,&action,nullptr);}
#endif
 std::set_terminate(terminate_handler);
 // This sleeping diagnostic monitor is additional to the four game roles. It
 // cannot advance simulation or render. Never count it as a game CPU worker.
 storage.monitor=std::thread([]{
  diagnostic::thread("diagnostic-monitor");uint64_t last_dump=0;
  std::unique_lock lock(storage.mutex);
  while(!storage.wake.wait_for(lock,std::chrono::seconds(2),[]{return storage.stopping;})){
   lock.unlock();snapshot("periodic");const auto now=diagnostic::milliseconds();
   if(diagnostic::game_active.load()&&now-diagnostic::game_updated.load()>=15000&&(!last_dump||now-last_dump>=60000)){
    last_dump=now;event("hang_suspected","Game heartbeat unchanged for at least 15 seconds; process remains running");snapshot("hang");
#ifdef _WIN32
    dump(nullptr,true);
#endif
    flush();
   }
   lock.lock();
  }
 });
 flush();
}
void finish(int code) noexcept {
 if(!state||state->finished.exchange(true))return;
 diagnostic::game_active=false;char text[64];std::snprintf(text,sizeof(text),"exit_code=%d",code);event("exit",text);snapshot("exit");flush();
 {std::lock_guard lock(state->mutex);state->stopping=true;}state->wake.notify_one();if(state->monitor.joinable())state->monitor.join();
}
const std::filesystem::path& directory(){return state->path;}
}
