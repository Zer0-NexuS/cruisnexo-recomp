#pragma once
#include "native_worker.hpp"
class Dcs2;
struct DcsClockSnapshot {uint64_t cycles=0,dsp_instructions=0,sample_frames=0;uint16_t control=0,output=0,extra=0;};
struct DcsClockStats {NativeWorkerStats worker;uint64_t clock_publications=0,device_transactions=0,dsp_instructions=0,sample_frames=0,backpressure_waits=0,synchronize_calls=0,client_wait_count=0,client_wait_nanoseconds=0,max_client_wait_nanoseconds=0;};
struct DcsBootPollResult {unsigned samples=0;uint16_t status=0;bool ready=false;};
class DcsClockWorker {
public:
 using Operation=std::function<uint64_t(Dcs2&)>;
 using PcmConsumer=std::function<void(int16_t,unsigned)>;
 DcsClockWorker(Dcs2&,PcmConsumer);
 ~DcsClockWorker();
 DcsClockWorker(const DcsClockWorker&)=delete;DcsClockWorker& operator=(const DcsClockWorker&)=delete;
 void advance_to(uint64_t);
 DcsClockSnapshot synchronize();
 DcsBootPollResult poll_boot_status(uint64_t first_main_cycle,unsigned polls);
 uint64_t execute(Operation);
 void stop();
 DcsClockStats stats()const;
private:
 struct State;std::unique_ptr<State> state;
};
