#!/usr/bin/env python3
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(sys.argv[1]).resolve().parent))
from plan_aot_profile import make_plan, snapshots


def rejects(f):
    try: f()
    except ValueError: return
    raise AssertionError('invalid profile/layout accepted')


with TemporaryDirectory() as tmp:
    root=Path(tmp);source=root/'source';target=root/'target';source.mkdir();target.mkdir();profile=root/'profile.log'
    base=0x08804000
    def unit(dir,i,lo,span,pcs):
        p=dir/f'generated_unit_{i:04d}.cpp';name=f'recomp_unit_{i:04d}'
        p.write_text(f'runtime.register_generated_unit({i}u, 0x{lo:08X}u, {span}u, &fn, &entry);\n'+''.join(f'runtime.register_function(0x{pc:08X}u, &{name}, "{name}");\n' for pc in pcs));return p
    for i in range(3): unit(source,i,base+16*i,16,[base+16*i,base+16*i+8])
    for i in range(6): unit(target,i,base+8*i,8,[base+8*i])
    def snapshot(rows,dispatch):
        return ''.join(f'aot_profile pc=0x{base+16*i:08X} name=recomp_unit_{i:04d} samples={s} host_ns={n} blocks={s} failures=0\n' for i,s,n in rows)+f'aot_profile_total dispatches={dispatch} links=0 rate=32 samples={sum(s for _,s,_ in rows)} host_ns={sum(n for _,_,n in rows)}\n'
    first=snapshot([(0,1,10),(1,1,10)],100);second=snapshot([(0,4,310),(1,4,210),(2,2,100)],400)
    profile.write_text(first+first+second);assert len(snapshots(profile))==2
    plan=lambda: make_plan(profile,source,target,limit=1,keep=[(base,base+16,'1')])
    r=plan();assert r['already_covered']==['recomp_unit_0000'];assert r['selected'][0]['source_unit']=='recomp_unit_0001';assert r['overrides']=={f'generated_unit_{i:04d}':'1' for i in range(4)}
    filtered=make_plan(profile,source,target,limit=3,min_samples=3,keep=[(base,base+16,'1')]);assert filtered['min_samples']==3;assert [r['source_unit'] for r in filtered['selected']]==['recomp_unit_0001'];assert filtered['undersampled'][0]['source_unit']=='recomp_unit_0002'
    rejects(lambda:make_plan(profile,source,target,min_samples=0))
    profile.write_text(first+second.replace('host_ns=620','host_ns=621'));rejects(plan)
    profile.write_text(second+first);rejects(plan)
    profile.write_text(first+second.replace(f'pc=0x{base+16:08X}',f'pc=0x{base+20:08X}'));rejects(plan)
    profile.write_text(first+second.replace('failures=0','failures=1'));rejects(plan)
    profile.write_text(first+second);unit(target,3,base+24,8,[]);rejects(plan)
print('Profile snapshot, exact cross-layout projection, retained optimization, malformed/stale/faulted profiles PASS')
