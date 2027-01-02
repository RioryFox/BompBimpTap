#ifndef BOMP_DUPLEX_OWNERSHIP_HPP
#define BOMP_DUPLEX_OWNERSHIP_HPP
#include <cstdint>
#include <limits>

namespace bomp {

// Portable ownership *monitor*, no buffer pointers, ISR, HAL, cache or DAC control.
// All calls serialized. A real driver must establish the actual independent
// DMA ownership windows and deliver boundaries at observation, not from a
// delayed worker queue. Times are monotonic, non-wrapping ticks in one run.
enum class DmaSide : unsigned { Rx, Tx };
enum class DuplexFault { None, Stopped, Sequence, Overrun, Deadline, Clock,
                         Transport, Exhausted };
struct DuplexLease {
    std::uint64_t run, epoch;
    unsigned half;
    std::uint64_t until; // exclusive earliest independently certified reuse
};

class DuplexOwnership {
    using U = std::uint64_t;
    struct Witness { bool ready=false; U until=0; U nextDeadline=0; };
    Witness rx_, tx_;
    U run_=0, epoch_=0, last_=0, interval_=0, completed_=0;
    bool running_=false, held_=false;
    DuplexFault fault_=DuplexFault::Stopped;
    static constexpr U max() { return std::numeric_limits<U>::max(); }
    static bool fits(U now,U duration,U until) {
        return duration>0 && now<until && duration<until-now;
    }
    static U min(U a,U b) { return a<b?a:b; }
    bool fail(DuplexFault reason) {
        if (running_) fault_=reason; // latch first cause
        running_=false;
        held_=false;
        rx_.ready=tx_.ready=false;
        return false;
    }
    U deadline() const {
        return min(min(rx_.until,tx_.until),min(rx_.nextDeadline,tx_.nextDeadline));
    }
    bool exact(const DuplexLease& t) const {
        return running_ && held_ && rx_.ready && tx_.ready &&
            t.run==run_ && t.epoch==epoch_ && t.half==unsigned(epoch_%2) &&
            t.until==deadline();
    }
public:
    DuplexOwnership()=default;
    DuplexOwnership(const DuplexOwnership&)=delete;
    DuplexOwnership& operator=(const DuplexOwnership&)=delete;

    // New generation only after external proof that both DMAs are quiescent,
    // old events cannot impersonate the new generation, TX is initialized,
    // and output is safely muted. Start has no physical PLAY authority.
    // maxInterval is a watchdog bound, NOT a buffer lease duration.
    bool begin(U run,U firstEpoch,U now,U maxInterval,bool quiescent) {
        if (running_ || !quiescent || run<=run_ || maxInterval==0 ||
            maxInterval>max()-now) return false;
        run_=run; epoch_=firstEpoch; last_=now; interval_=maxInterval;
        completed_=0; held_=false; running_=true; fault_=DuplexFault::None;
        rx_=Witness{}; tx_=Witness{};
        rx_.nextDeadline=tx_.nextDeadline=now+interval_;
        return true;
    }
    // Must run even when no callbacks arrive. Invalid/expired evidence is
    // revoked before the caller can authorize a new access.
    bool tick(U now) {
        if (!running_) return false;
        if (now<last_) return fail(DuplexFault::Clock);
        last_=now;
        if (now>=rx_.nextDeadline || now>=tx_.nextDeadline ||
            (rx_.ready && now>=rx_.until) || (tx_.ready && now>=tx_.until))
            return fail(DuplexFault::Deadline);
        return true;
    }
    // Call at independent RX or TX boundary observation, with actual run,
    // epoch and half; validUntil is externally established and exclusive.
    // A composite callback cannot supply both witnesses.
    bool observe(U run,DmaSide side,U epoch,unsigned half,U now,U validUntil) {
        if (!running_ || run!=run_) return false;
        if (!tick(now)) return false;
        if ((side!=DmaSide::Rx && side!=DmaSide::Tx) ||
            half!=unsigned(epoch%2)) return fail(DuplexFault::Sequence);
        if (epoch!=epoch_) {
            if (epoch>epoch_ && (rx_.ready || tx_.ready))
                return fail(DuplexFault::Overrun);
            return fail(DuplexFault::Sequence);
        }
        Witness& w=side==DmaSide::Rx?rx_:tx_;
        if (w.ready) return fail(DuplexFault::Sequence);
        if (validUntil<=now) return fail(DuplexFault::Deadline);
        if (interval_>max()-now) return fail(DuplexFault::Exhausted);
        w.ready=true; w.until=validUntil; w.nextDeadline=now+interval_;
        return true;
    }
    // One claim for an exact matched epoch. Requested budget must fit the
    // conservative overlapping ownership window. Includes actual CPU work
    // and cache maintenance in a target integration; not measured here.
    bool claim(U now,U budget,DuplexLease& out) {
        if (!tick(now) || held_ || !rx_.ready || !tx_.ready) return false;
        const U until=deadline();
        if (!fits(now,budget,until)) return false;
        out=DuplexLease{run_,epoch_,unsigned(epoch_%2),until};
        held_=true;
        return true;
    }
    // Revalidate immediately before any access, with bounded duration.
    // This is not a hardware lock: independent ownership and completion
    // before DMA reuse must be guaranteed by the driver.
    bool authorize(const DuplexLease& t,U now,U budget) {
        if (!exact(t) || !tick(now)) return false;
        return fits(now,budget,t.until);
    }
    // CPU has finished all access/cache work, with no pending writes.
    // A stale token never advances the current run or clock.
    bool complete(const DuplexLease& t,U now,bool success) {
        if (!exact(t) || !tick(now)) return false;
        if (!success) return fail(DuplexFault::Transport);
        if (epoch_==max() || completed_==max()) return fail(DuplexFault::Exhausted);
        rx_.ready=tx_.ready=false; held_=false;
        ++epoch_; ++completed_;
        return true;
    }
    void transportError(U run) { if (running_ && run==run_) fail(DuplexFault::Transport); }
    void stop() { if (running_) fail(DuplexFault::Stopped); }
    bool muteRequested() const { return !running_; } // request only; never proof of mute
    DuplexFault fault() const { return fault_; }
    U completed() const { return completed_; }
};
} // namespace bomp
#endif
