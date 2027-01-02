#include "duplex_ownership.hpp"
#include <cassert>
#include <cstdio>
#include <limits>
using namespace bomp;
using U = std::uint64_t;
using Side = DmaSide;
using F = DuplexFault;
static const U R=41;
static void start(DuplexOwnership& d, U run=R, U e=10) {
    assert(d.begin(run,e,0,20,true));
    assert(!d.muteRequested());
}
static bool rx(DuplexOwnership& d,U e,U n,U until,U r=R) {
    return d.observe(r,Side::Rx,e,unsigned(e%2),n,until);
}
static bool tx(DuplexOwnership& d,U e,U n,U until,U r=R) {
    return d.observe(r,Side::Tx,e,unsigned(e%2),n,until);
}
static void pair(DuplexOwnership& d,U e=10,U first=5,U until=15) {
    assert(rx(d,e,first,until));
    assert(tx(d,e,first+1,until+1));
}
static void matched() {
    DuplexOwnership d; start(d);
    DuplexLease a{};
    assert(rx(d,10,5,15));
    assert(!d.claim(5,1,a)); // RX alone cannot grant TX
    assert(tx(d,10,6,18));
    assert(d.claim(6,5,a)); assert(a.run==R && a.epoch==10 && a.half==0 && a.until==15);
    DuplexLease b{}; assert(!d.claim(6,1,b));
    assert(d.authorize(a,7,5));
    assert(!d.authorize(a,9,6)); // exclusive deadline
    assert(d.complete(a,12,true));
    assert(!d.authorize(a,12,1)); assert(!d.complete(a,12,true));
    assert(tx(d,11,15,25)); // either ordering
    assert(!d.claim(15,1,b));
    assert(rx(d,11,16,24)); assert(d.claim(16,3,b));
    assert(b.epoch==11 && b.half==1 && b.until==24);
    assert(!d.authorize(a,17,1)); assert(d.authorize(b,17,2));
    assert(d.complete(b,20,true)); assert(d.completed()==2 && d.fault()==F::None);
}
static void expiry_and_overrun() {
    { DuplexOwnership d; start(d); assert(rx(d,10,4,14));
      assert(!rx(d,11,12,22)); assert(d.muteRequested() && d.fault()==F::Overrun);
      DuplexLease a{}; assert(!d.claim(12,1,a)); assert(!tx(d,10,13,23)); }
    { DuplexOwnership d; start(d); pair(d); DuplexLease a{}; assert(d.claim(6,2,a));
      assert(!rx(d,11,13,23)); assert(d.fault()==F::Overrun);
      assert(!d.authorize(a,13,1)); assert(!d.complete(a,13,true)); }
    { DuplexOwnership d; start(d); pair(d); DuplexLease a{};
      assert(!d.claim(14,1,a)); assert(!d.muteRequested());
      assert(!d.tick(15)); assert(d.fault()==F::Deadline); assert(d.muteRequested()); }
    { DuplexOwnership d; start(d); pair(d); DuplexLease a{}; assert(d.claim(6,1,a));
      assert(!d.complete(a,15,true)); assert(d.fault()==F::Deadline); }
    { DuplexOwnership d; start(d); assert(!d.tick(20)); assert(d.fault()==F::Deadline); }
    { DuplexOwnership d; start(d); assert(rx(d,10,5,19)); assert(!d.tick(19));
      assert(d.fault()==F::Deadline); }
}
static void sequence_and_reset() {
    { DuplexOwnership d; start(d); assert(!d.observe(R,Side::Rx,10,1,1,9));
      assert(d.fault()==F::Sequence); }
    { DuplexOwnership d; start(d); assert(!rx(d,12,1,9)); assert(d.fault()==F::Sequence); }
    { DuplexOwnership d; start(d); assert(rx(d,10,1,9)); assert(!rx(d,10,2,9));
      assert(d.fault()==F::Sequence); }
    { DuplexOwnership d; start(d); assert(!d.observe(R,static_cast<Side>(9),10,0,1,9));
      assert(d.fault()==F::Sequence); }
    { DuplexOwnership d; start(d); assert(!rx(d,10,5,5)); assert(d.fault()==F::Deadline); }
    { DuplexOwnership d; start(d); assert(d.tick(5)); assert(!d.tick(4));
      assert(d.fault()==F::Clock); }
    { DuplexOwnership d; start(d); pair(d); DuplexLease a{}; assert(d.claim(6,1,a));
      assert(!d.begin(R+1,10,6,20,true)); // cannot reset while active
      d.stop(); assert(d.muteRequested());
      assert(!d.begin(R,10,0,20,true)); assert(!d.begin(R+1,10,0,20,false));
      assert(d.begin(R+1,10,0,20,true));
      assert(!rx(d,10,100,150,R)); // old run doesn't move current clock
      assert(!d.authorize(a,100,1)); assert(!d.muteRequested());
      assert(rx(d,10,1,11,R+1)); assert(tx(d,10,2,11,R+1));
      DuplexLease b{}; assert(d.claim(2,1,b));
      assert(!d.complete(a,100,true)); assert(d.complete(b,3,true)); }
    { DuplexOwnership d; start(d); d.transportError(R);
      assert(d.fault()==F::Transport && d.muteRequested()); }
    { DuplexOwnership d; start(d); pair(d); DuplexLease a{}; assert(d.claim(6,1,a));
      assert(!d.complete(a,7,false)); assert(d.fault()==F::Transport); }
}
static void watchdog_bounds() {
    DuplexOwnership d; start(d);
    assert(rx(d,10,5,100)); assert(tx(d,10,6,100));
    DuplexLease a{};
    assert(!d.claim(6,19,a)); // watchdog RX expires at tick 25, not 100
    assert(d.claim(6,1,a) && a.until==25);
    assert(!d.authorize(a,20,5));
    assert(d.complete(a,24,true));
    assert(!d.tick(25)); assert(d.fault()==F::Deadline);
}
static void bounds() {
    DuplexOwnership d; U mx=std::numeric_limits<U>::max();
    assert(!d.begin(0,0,0,20,true)); assert(!d.begin(1,0,0,0,true));
    assert(!d.begin(1,0,mx-1,2,true));
    assert(d.begin(1,mx,0,20,true)); assert(rx(d,mx,1,9,1)); assert(tx(d,mx,2,9,1));
    DuplexLease a{}; assert(!d.claim(2,mx,a)); assert(d.claim(2,1,a));
    assert(!d.complete(a,3,true)); assert(d.fault()==F::Exhausted);
}
int main(){ matched(); expiry_and_overrun(); sequence_and_reset(); watchdog_bounds(); bounds();
    std::puts("duplex ownership contract PASS"); }
