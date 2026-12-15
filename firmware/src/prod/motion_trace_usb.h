#pragma once
#include "motion_trace.h"
#include "types.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

// Bounded input and nonblocking, chunked output. Never starts/stops the motor.
class MotionTraceUsb {
 public:
  template<class SerialPort>
  void poll(SerialPort& port, MotionTrace& trace, bool moving, const char* build,
            const char* last_obstruction = "", const char* hint = "", int hall_adc = -1, uint32_t hall_samples = 0) {
    for (unsigned budget=0; budget<32 && port.available(); ++budget) {
      const char c = char(port.read());
      if (c=='\r') continue;
      if (c=='\n') {
        input_[input_n_]=0;
        if (!overflow_) command(trace, moving, build, hint, hall_adc, hall_samples);
        input_n_=0; overflow_=false;
      } else if (input_n_ < sizeof(input_)-1) input_[input_n_++]=c;
      else overflow_=true;
    }
    if (moving) return; // No trace output during motor motion.
    if (auto_dump_ && trace.state()==MotionTrace::State::Frozen && stage_==0 && tx_n_==0) {
      auto_dump_=false; stage_=1; index_=0;
    }
    if (!tx_n_ && stage_) {
      if (trace.state()!=MotionTrace::State::Frozen) {
        stage_=0; queue("# TRACE ABORT capture changed\n");
      } else if (stage_==1) {
        snprintf(tx_,sizeof(tx_),"# TRACE BEGIN build=%s samples=%u reason=%s last_obstruction=%s\n",
                 build,unsigned(trace.size()),trace.reason(),last_obstruction);
        tx_n_=strlen(tx_); stage_=2;
      } else if (stage_==2) {
        queue("time_ms,encoder_counts,counts_per_second,current_amps,pwm,phase,fault,direction,flags\n"); stage_=3;
      } else if (index_<trace.size()) {
        const auto& r=trace.sample(index_++);
        snprintf(tx_,sizeof(tx_),"%lu,%ld,%.3f,%.4f,%u,%s,%s,%s,%u\n",
          static_cast<unsigned long>(r.ms),static_cast<long>(r.counts),r.counts_per_second,
          r.amps,r.pwm,phaseName(static_cast<DoorPhase>(r.phase)),faultName(static_cast<FaultId>(r.fault)),
          static_cast<Travel>(r.direction)==Travel::Open?"OPEN":"CLOSE",r.flags);
        tx_n_=strlen(tx_);
      } else { queue("# TRACE END\n"); stage_=0; }
    }
    if (tx_n_) {
      const int capacity=port.availableForWrite();
      if (capacity<=0) return;
      const size_t n=std::min<size_t>(32,std::min<size_t>(capacity,tx_n_-tx_at_));
      tx_at_+=port.write(reinterpret_cast<const uint8_t*>(tx_+tx_at_),n);
      if (tx_at_==tx_n_) tx_at_=tx_n_=0;
    }
  }
 private:
  void queue(const char* s) { snprintf(tx_,sizeof(tx_),"%s",s); tx_n_=strlen(tx_); tx_at_=0; }
  void command(MotionTrace& trace,bool moving,const char* build,const char* hint,int hall_adc,uint32_t hall_samples) {
    if (tx_n_ || stage_) return; // Retry commands after pending output.
    if (!strcmp(input_,"trace arm")) {
      if (moving || trace.state()==MotionTrace::State::Recording) queue("# TRACE ERROR motor or recording busy\n");
      else { trace.arm(); auto_dump_=true; queue("# TRACE ARMED next move; automatic USB dump after stop\n"); }
    } else if (!strcmp(input_,"trace status")) {
      snprintf(tx_,sizeof(tx_),"# TRACE STATUS %s samples=%u build=%s hint=%s hall_adc=%d hall_samples=%lu\n",trace.label(),unsigned(trace.size()),build,hint,hall_adc,(unsigned long)hall_samples);
      tx_n_=strlen(tx_);
    } else if (!strcmp(input_,"trace dump")) {
      if (moving || trace.state()!=MotionTrace::State::Frozen) queue("# TRACE ERROR wait for stopped frozen capture\n");
      else { auto_dump_=false; stage_=1; index_=0; }
    } else if (!strcmp(input_,"trace freeze")) {
      trace.freeze("USB freeze"); queue("# TRACE FROZEN recording only; motor unchanged\n");
    }
  }
  char input_[40]={},tx_[256]={};
  size_t input_n_=0,tx_n_=0,tx_at_=0,index_=0;
  unsigned stage_=0;
  bool overflow_=false,auto_dump_=false;
};
