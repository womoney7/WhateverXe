#!/usr/bin/env python3
"""Replay the exact Tahoe donor's DDI voltage classifier with mock ports.

No kernel code is loaded and no MMIO is provided. Native text runs in this
userspace process against nine port objects and the donor's mutable port count.
"""
from pathlib import Path
import hashlib
import struct
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[1]
donor = Path(sys.argv[1])
data = donor.read_bytes()
assert hashlib.sha256(data).hexdigest() == '115a4616e862228a8c82df6e52ba41ac02b9750f116352ff3575aadcc950888e'
symbols = {}
for line in subprocess.check_output(['nm', str(donor)], text=True).splitlines():
    fields = line.split()
    if len(fields) == 3:
        symbols[fields[2]] = int(fields[0], 16)
function = symbols['__ZN31AppleIntelFramebufferController30calculateDDIClocksVoltageLevelEv']
count = symbols['__ZN14AppleIntelPort10fPortCountE']
lookup = symbols['__ZN14AppleIntelPort14getPortByIndexEj']
assert (function, count, lookup) == (0x6C4AC, 0x138AB8, 0x1B19C)
# Guard the complete native body, including its frequency offset, unsigned
# threshold branch, port-count loop, and all original profiling increments.
expected = bytes.fromhex(
    '554889e541565348ff05168d070048ff05278d07004c8d35f0c50c0041833e007432'
    '31db48ff05018d070089dfe8beecfaff48ff050b8d07004881b84001000081b86723'
    '731248ff05ef8c0700ffc3413b1e72d031c0eb0c48ff05d58c0700b8010000005b415e5dc3'
)
assert data[function:function + len(expected)] == expected
assert 0x6C4C8 + struct.unpack_from('<i', data, 0x6C4C4)[0] == count
assert 0x6C4DE + struct.unpack_from('<i', data, 0x6C4DA)[0] == lookup
code = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>
#include <sys/mman.h>
alignas(8) uint8_t ports[9][0x200] {};
std::vector<unsigned> visits;
void *getPort(unsigned index) {
 assert(index<9);visits.push_back(index);return ports[index];
}
void jump(uint8_t *p,uintptr_t target) {
 p[0]=0x48;p[1]=0xB8;memcpy(p+2,&target,8);p[10]=0xFF;p[11]=0xE0;
}
int main(int argc,char **argv) {
 assert(argc==2);
 std::ifstream f(argv[1],std::ios::binary);
 std::vector<char> data((std::istreambuf_iterator<char>(f)),{});
 assert(data.size()<0x400000);
 auto image=static_cast<uint8_t *>(mmap(nullptr,0x400000,PROT_READ|PROT_WRITE|PROT_EXEC,
  MAP_PRIVATE|MAP_ANON,-1,0));assert(image!=MAP_FAILED);
 memcpy(image,data.data(),data.size());
 // Replace only the called lookup with a userspace mock. The classifier's
 // RIP-relative globals and profiling counters stay in this private image.
 jump(image+0x1B19C,reinterpret_cast<uintptr_t>(getPort));
 auto &count=*reinterpret_cast<uint32_t *>(image+0x138AB8);
 auto voltage=reinterpret_cast<uint32_t (*)(void *)>(image+0x6C4AC);
 const uint64_t threshold=0x2367B881;
 unsigned cases=0;
 auto reset=[&](unsigned number=9) {memset(ports,0,sizeof(ports));visits.clear();count=number;};
 auto frequency=[&](unsigned index,uint64_t value) {assert(index<9);memcpy(ports[index]+0x140,&value,8);};
 auto check=[&](uint32_t expected,unsigned visited) {
  assert(voltage(nullptr)==expected && visits.size()==visited);
  for(unsigned i=0;i<visited;++i)assert(visits[i]==i);
  ++cases;
 };
 reset();check(0,9);
 // The whole nine-port table is visible, including physical DDI5 and ports
 // after it. The comparison is unsigned and includes the threshold itself.
 for(unsigned index=0;index<9;++index)for(uint64_t value:{threshold-1,threshold,threshold+1,UINT64_MAX}) {
  reset();frequency(index,value);
  check(value>=threshold?1:0,value>=threshold?index+1:9);
 }
 for(uint64_t value:{uint64_t(0),threshold-1,threshold,threshold+1}) {
  reset();frequency(5,value);check(value>=threshold?1:0,value>=threshold?6:9);
 }
 // Prove this is a real fPortCount loop: DDI5 is omitted at count5 and
 // included at count6, without rewriting the native classifier.
 reset(5);frequency(5,threshold);check(0,5);
 reset(6);frequency(5,threshold);check(1,6);
 reset(0);frequency(5,threshold);check(0,0);
 assert(munmap(image,0x400000)==0);
 printf("PASS %u exact native DDI voltage cases: physical DDI5 included, unsigned threshold boundaries, all nine ports, and fPortCount bounds. Port lookup/frequencies mocked; no hardware voltage or PCODE execution.\n",cases);
}
'''
with tempfile.TemporaryDirectory(prefix='adls-voltage-native-') as directory:
    directory = Path(directory)
    (directory / 'test.cpp').write_text(code)
    subprocess.run([
        'clang++', '-arch', 'x86_64', '-std=c++17', '-O1', '-g',
        '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
        str(directory / 'test.cpp'), '-o', str(directory / 'test'),
    ], check=True)
    subprocess.run([str(directory / 'test'), str(donor)], check=True)
