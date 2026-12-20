#!/usr/bin/env python3
"""Replay the production ADL-S PHY startup enumeration with bound port mocks."""
from pathlib import Path
import re,subprocess,tempfile
r=Path(__file__).resolve().parents[1]
s=(r/'WhateverXe/kern_xe.cpp').read_text()
f=re.search(r'void XE::adlsEnableCombo\(.*?\n\}',s,re.S).group()
code=r'''
#include "kern_alderlake_s.hpp"
#include <cassert>
#include <vector>
#include <cstdio>
#define FunctionCast(f,p) reinterpret_cast<decltype(&f)>(p)
struct XE {
 bool adlsPortInitReady=true;uintptr_t tglPortByDDI=0,orgTGLEnableCombo=0;
 alignas(8) uint8_t tglPlatformCopy[0x1c0]{};
 AlderLakeS::Wiring adlsWiring;
 static void adlsEnableCombo(void*);
 static void wrapTGLEnableCombo(void*);
} xe,*callbackXE=&xe;
alignas(8) uint8_t ports[9][0x700]{};
std::vector<unsigned> seen;
bool missing4=false;
template<class T>T &at(void *p,unsigned o){return *reinterpret_cast<T*>(static_cast<uint8_t*>(p)+o);}
void *lookup(uint32_t d){return d>=9 || (d==4 && missing4)?nullptr:ports[d];}
void native(void *p){auto c=at<uint32_t*>(p,0x548);seen.push_back(c[0]);}
FUNCTION
void setup(){
 xe={};xe.adlsWiring.valid=true;xe.adlsWiring.hdmi=1U<<5;
 xe.adlsWiring.dp=8|16;xe.adlsWiring.pin[3]=9;xe.adlsWiring.pin[4]=10;xe.adlsWiring.pin[5]=11;
 xe.tglPortByDDI=reinterpret_cast<uintptr_t>(lookup);xe.orgTGLEnableCombo=reinterpret_cast<uintptr_t>(native);
 for(unsigned d=0;d<9;++d){
  auto c=reinterpret_cast<uint32_t*>(xe.tglPlatformCopy+0x20+24*d);
  const uint32_t v[]={d,xe.adlsWiring.pin[d],d==5?2U:1U,0,d==5?0x800U:0x400U,d==5?0x202U:0x201U};
  memcpy(c,v,sizeof(v));at<void*>(ports[d],0x548)=c;
  AlderLakeS::Port route;if(AlderLakeS::Port::resolve(d,route))at<uint32_t>(ports[d],0x5b8)=route.phyBase()+0x10c;
 }
 seen.clear();missing4=false;
}
int main(){
 setup();for(unsigned slot=0;slot<3;++slot)XE::adlsEnableCombo(ports[slot]);
 assert((seen==std::vector<unsigned>{0,3,4,5}));
 setup();missing4=true;XE::adlsEnableCombo(ports[2]);assert((seen==std::vector<unsigned>{5}));
 setup();xe.adlsWiring.hdmi=0;XE::adlsEnableCombo(ports[2]);assert((seen==std::vector<unsigned>{4}));
 setup();xe.adlsWiring.dp=0;xe.adlsWiring.hdmi=1U<<5;XE::adlsEnableCombo(ports[2]);assert((seen==std::vector<unsigned>{5}));
 setup();xe.adlsPortInitReady=false;XE::adlsEnableCombo(ports[2]);assert(seen.empty());
 setup();at<uint32_t>(ports[5],0x5b8)=0x16010c;XE::adlsEnableCombo(ports[2]);assert((seen==std::vector<unsigned>{4}));
 setup();uint32_t clone[6];memcpy(clone,at<void*>(ports[5],0x548),sizeof(clone));
 at<void*>(ports[5],0x548)=clone;XE::adlsEnableCombo(ports[2]);assert((seen==std::vector<unsigned>{4}));
 setup();XE::adlsEnableCombo(nullptr);assert(seen.empty());
 puts("PASS production PHY startup: native A/B/C plus bound HDMI D, absent C, wrong bank/cloned/disabled rejection");
}
'''.replace('FUNCTION',f)
with tempfile.TemporaryDirectory() as d:
 p=Path(d);(p/'test.cpp').write_text(code)
 subprocess.run(['clang++','-std=c++17','-O1','-fsanitize=address,undefined','-I'+str(r/'WhateverXe'),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
