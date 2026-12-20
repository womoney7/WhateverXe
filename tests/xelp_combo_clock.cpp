#include "kern_xelp_combo_clock.hpp"
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <vector>
#include <utility>
using namespace XELPComboClock;
static ClockSnapshot adlsSnapshot() {
 ClockSnapshot s;s.mux[0]=0x01000C00;s.mux[1]=0x30;return s;
}
static void route(ClockSnapshot &s,unsigned phy,unsigned pll,bool active) {
 Port p(phy);auto &mux=s.mux[phy<3?0:1];
 mux=(mux&~(p.clockOff|(3U<<p.clockShift)))|(pll<<p.clockShift)|(active?0:p.clockOff);
}
static void extendedAllocation() {
 for(unsigned target=0;target<4;++target)for(unsigned peer=0;peer<5;++peer)
 for(unsigned occupied=0;occupied<4;++occupied) {
  if(target==peer)continue;
  auto s=adlsSnapshot();route(s,peer,occupied,true);s.enable[occupied]=0xCC000000;
  ClockAllocation a;Port p(target);
  auto choice=a.choose(p,s,true);assert(choice.valid && choice.pll<4 && choice.pll!=occupied);
  a.binding[target]=choice.pll+1;s.enable[choice.pll]=0x0C000000;
  auto off=a.choose(p,s,false);assert(off.valid && off.pll==choice.pll && !off.keepPLL);
  // Another PHY's pending enable is an owner even before mux/LOCK publishes.
  for(unsigned other=0;other<4;++other)if(other!=target) {
   auto competing=a.choose(Port(other),s,true);
   assert(!competing.valid || competing.pll!=choice.pll);
  }
  // A live peer on the same clock changes teardown to output-only gating.
  route(s,peer,choice.pll,true);assert(a.choose(p,s,false).keepPLL);
 }
 auto s=adlsSnapshot();ClockAllocation a;
 auto choice=a.choose(Port(3),s,true);assert(choice.valid && choice.pll==3);
 a.binding[3]=4;s.enable[3]=0x0C000000;
 for(unsigned i=0;i<3;++i)s.enable[i]=0xCC000000;
 assert(!a.choose(Port(0),s,true).valid); // do not overwrite D's partial enable
 assert(!a.share(Port(3),s).valid);
 auto off=a.choose(Port(3),s,false);assert(off.valid && off.pll==3 && !off.keepPLL);
 s=adlsSnapshot();route(s,3,2,true);s.enable[2]=0xCC000000;a={};
 assert(a.share(Port(3),s).valid && a.share(Port(3),s).pll==2);
 assert(a.retain(3,2,0x1234,s) && !a.reset());
 assert(!a.choose(Port(3),s,true).valid && !a.share(Port(3),s).valid);
 assert(!a.release(3,0x5678) && a.release(3,0x1234));
 assert(!a.retain(4,2,0x1234,s) && !a.release(4,0x1234));
 assert(!a.choose(Port(4),s,true).valid && !a.choose(Port(4),s,false).valid);
 for(auto layout:{Layout::TGL,Layout::Display13}) {
  s.layout=layout;assert(!a.choose(Port(3),s,true).valid && !a.share(Port(3),s).valid);
 }
}
static void extendedTranslation() {
 for(bool on:{false,true})for(unsigned pll=0;pll<4;++pll) {
  ClockTranslation t{3,pll,on};assert(t.nativePhy()==2);
  const uint32_t readPC=on?0x6D210:0x6DCA8,writePC=on?0x6D77E:0x6DD00;
  assert(t.extendedMux(readPC) && t.extendedMux(writePC));
  assert(t.reg(0x164280,readPC)==0x1642BC && t.reg(0x164280,writePC)==0x1642BC);
  assert(!t.extendedMux(readPC+1) && t.reg(0x164280,readPC+1)==0x164280);
  assert(!t.extendedMux(writePC-1) && t.reg(0x164280,writePC-1)==0x164280);
  const uint32_t wrongRead=on?0x6DCA8:0x6D210,wrongWrite=on?0x6DD00:0x6D77E;
  assert(!t.extendedMux(wrongRead) && !t.extendedMux(wrongWrite));
  PLL from,to;assert(PLL::resolve(2,from) && PLL::resolve(pll,to));
  const auto pc=on?0x6D900U:0x6DD20U;
  assert(t.reg(from.enable,pc)==to.enable && t.reg(from.cfg0,pc)==to.cfg0 && t.reg(from.cfg1,pc)==to.cfg1);
  assert(t.reg(from.enable,0x6BF6E)==from.enable); // voltage remains physical
  for(unsigned d=0;d<4;++d)for(unsigned e=0;e<4;++e)for(bool gated:{false,true}) {
   const uint32_t physical=0xA400A400U|d|(e<<2)|0x20U|(gated?0x10U:0U);
   const auto projected=t.readValue(physical,readPC);
   assert(((projected>>4)&3)==d && bool(projected&0x01000000)==gated);
   assert(t.readValue(physical,readPC+1)==physical && t.readValue(physical,wrongRead)==physical);
   assert(t.physicalMux(projected,physical,writePC)==physical);
   assert(t.physicalMux(projected,physical,writePC+1)==projected);
   assert(t.physicalMux(projected,physical,wrongWrite)==projected);
   const auto native=on?t.mux(projected&~0x01000000U,writePC):projected|0x01000000U;
   const auto merged=t.physicalMux(native,physical,writePC);
   assert((merged&~0x13U)==(physical&~0x13U));
   assert((merged&3)==(on?pll:d) && bool(merged&0x10U)==!on);
   if(on) {
    assert(((native>>4)&3)==pll);
    assert(t.mux(projected,writePC+1)==projected);
    std::vector<std::pair<uint32_t,uint32_t>> writes;
    t.prepareMux([&](uint32_t reg){assert(reg==0x1642BC);return physical;},
     [&](uint32_t reg,uint32_t value){assert(reg==0x1642BC);writes.push_back({reg,value});},native);
    if(d==pll)assert(writes.empty());
    else {
     assert(writes.size()==(gated?1U:2U));
     if(!gated)assert(writes.front().second==(physical|0x10U));
     assert(writes.back().second==(merged|0x10U));
     for(auto w:writes)assert((w.second&~0x13U)==(physical&~0x13U));
    }
   }
  }
 }
 // Existing PHY A/B/C still use their native mux bank and field encodings.
 for(unsigned phy=0;phy<3;++phy)for(unsigned pll=0;pll<4;++pll) {
  ClockTranslation t{phy,pll,true};assert(t.nativePhy()==phy && !t.extendedMux(0x6D210));
  assert(t.reg(0x164280,0x6D210)==0x164280 && t.readValue(0x12345678,0x6D210)==0x12345678);
  assert(t.physicalMux(0x12345678,0,0x6D77E)==0x12345678);
  assert(t.mux(0,0x6D77E)==(pll<<(2*phy)));
 }
}
int main(){
 extendedAllocation();extendedTranslation();
 assert(donorPC(0x100000000,0x10006D77E)==0x6D77E);
 assert(donorPC(0x100000000,0x20006D77E)==UINT32_MAX);
 assert(donorPC(0x100000000,0xFFFF0000)==UINT32_MAX);
 unsigned cases=0;
 for(unsigned pll=0;pll<2;++pll)for(bool gated:{false,true}) {
  ClockSnapshot s;s.layout=Layout::Display13;s.mux[0]=0x800|pll|(gated?0x400U:0U);s.enable[pll]=0xCC000000;
  ClockAllocation a;assert(a.retain(0,pll,0x1234,s));
  assert(a.retain(0,pll,0x1234,s) && !a.retain(0,pll,0x5678,s));
  assert(!a.choose(Port(0),s,true).valid && !a.choose(Port(0),s,false).valid && !a.share(Port(0),s).valid);
  auto peer=a.choose(Port(1),s,true);assert(peer.valid && peer.pll==1-pll);
  assert(!a.reset() && a.binding[0]==pll+1 && !a.release(0,0x5678));
  assert(a.release(0,0x1234) && !a.release(0,0x1234) && a.reset());
  s.enable[pll]=0x88000000;assert(!a.retain(0,pll,0x1234,s));
 }
 for(auto layout:{Layout::TGL,Layout::Display13})for(unsigned target=0;target<2;++target)
 for(unsigned peer=0;peer<2u;++peer)for(unsigned occupied=0;occupied<2;++occupied) {
  if(target==peer)continue;
  ClockSnapshot s;s.layout=layout;s.mux[0]=0x01000C00;
  Port p(target),q(peer);s.mux[0]=(s.mux[0]&~(q.clockOff|(3U<<q.clockShift)))|(occupied<<q.clockShift);
  s.enable[occupied]=0xCC000000;ClockAllocation a;
  auto choice=a.choose(p,s,true);assert(choice.valid && choice.pll==1-occupied);
  a.binding[target]=choice.pll+1;s.enable[choice.pll]=0x0C000000;
  auto off=a.choose(p,s,false);assert(off.valid && !off.keepPLL && off.pll==choice.pll);
  s.mux[0]=(s.mux[0]&~(p.clockOff|(3U<<p.clockShift)))|(occupied<<p.clockShift);
  assert(a.choose(p,s,false).keepPLL);
  // Exhaustion does not borrow TBT or TC PLLs even though they look free.
  assert(!a.choose(p,s,true).valid);
  // Native sharing is admitted only for an active, fully acknowledged source.
  if(peer<2){assert(a.share(q,s).valid);s.enable[occupied]=0x88000000;assert(!a.share(q,s).valid);}
  ++cases;
 }
 for(auto layout:{Layout::TGL,Layout::Display13})for(unsigned reserved:{2u,3u}) {
  ClockSnapshot s;s.layout=layout;s.mux[0]=0x01000800|reserved;
  ClockAllocation a;Port p(0);assert(!a.choose(p,s,true).valid && !a.choose(p,s,false).valid);
 }
 puts("PASS ADL-S PHY D allocation, native C operand translation, mux peer preservation; TGL/Display13 live-peer exclusion, partial-owner teardown, exhaustion, source qualification and reserved-PLL rejection");
 assert(cases==8);
}
