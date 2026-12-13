#!/usr/bin/env python3
"""Asset-free strict whole-unit range planning for selective native optimization."""
import sys
sys.dont_write_bytecode = True
from pathlib import Path
from tempfile import TemporaryDirectory
from argparse import ArgumentTypeError
sys.path.insert(0,str(Path(sys.argv[1]).resolve().parent))
from build_native_title import address_optimization, address_unit_optimizations

def reject(fn, error=ValueError):
    try: fn()
    except error: return
    raise AssertionError('invalid range accepted')

assert address_optimization('0x08804000:0x08824000:1')==(0x08804000,0x08824000,'1')
for invalid in ['0:4:3','4:0:1','0:3:1','0:0:0','0:0x100000000:1','1:4:1','0:4:1;foo']:
    reject(lambda: address_optimization(invalid),ArgumentTypeError)
with TemporaryDirectory() as d:
    root=Path(d);base=0x08804000;span=0x8000
    def make(index, address=None):
        p=root/f'generated_unit_{index:04d}.cpp';addr=base+index*span if address is None else address
        p.write_text(f'runtime.register_generated_unit({index}u, 0x{addr:08X}u, {span}u, &fn, &entry);\n');return p
    units=[make(i) for i in [0,1,3]]
    select=lambda ranges,explicit={}:address_unit_optimizations(units,ranges,explicit)
    assert select([(base,base+2*span,'1')])=={'generated_unit_0000':'1','generated_unit_0001':'1'}
    assert select([(base,base+4*span,'2')])=={'generated_unit_0000':'2','generated_unit_0001':'2','generated_unit_0003':'2'}
    assert select([(base,base+span,'1')],{'generated_unit_0003':'2'})=={'generated_unit_0000':'1','generated_unit_0003':'2'}
    for r in [(base+4,base+span,'1'),(base,base+span+4,'1'),(base+2*span,base+3*span,'1'),(base,base+3*span,'1')]:reject(lambda:select([r]))
    reject(lambda:select([(base,base+2*span,'1'),(base+span,base+4*span,'1')]))
    reject(lambda:select([(base,base+span,'1')],{'generated_unit_0000':'1'}))
    units[1].write_text('invalid registration');reject(lambda:select([(base,base+span,'1')]))
    units[1]=make(1,base+4);reject(lambda:select([(base,base+span,'1')]))
print('Exact guest-address optimization ranges, holes, malformed/partial ranges and conflicts PASS')
