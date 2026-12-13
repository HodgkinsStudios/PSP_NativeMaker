#!/usr/bin/env python3
"""Plan explicit AOT optimization overrides from scheduled dispatch samples.

Samples are inclusive time attributed to the entering native function, NOT
exclusive time in one physical segment. A plan is a compile/replay experiment,
not evidence of speed or accuracy. Never implicitly change builder defaults.
"""
import argparse
import hashlib
import json
import re
from pathlib import Path

from build_native_title import address_optimization, address_unit_optimizations

FIELDS = ('samples', 'host_ns', 'blocks', 'failures')
ROW = re.compile(r'aot_profile pc=(0x[0-9A-Fa-f]+) name=(\S+) samples=(\d+) host_ns=(\d+) blocks=(\d+) failures=(\d+)')
TOTAL = re.compile(r'aot_profile_total dispatches=(\d+) links=(\d+) rate=(\d+) samples=(\d+) host_ns=(\d+)')
UNIT = re.compile(r'runtime\.register_generated_unit\((\d+)u, (0x[0-9A-Fa-f]+)u, (\d+)u,')
ENTRY = re.compile(r'runtime\.register_function\((0x[0-9A-Fa-f]+)u, &recomp_unit_(\d+), "recomp_unit_(\d+)"\);')


def snapshots(path):
    result, rows = [], {}
    for line in path.read_text().splitlines():
        if line.startswith('aot_profile '):
            m = ROW.fullmatch(line)
            if not m:
                raise ValueError('malformed profile row')
            key = (m[2], int(m[1], 16))
            if key in rows:
                raise ValueError('duplicate profile row')
            rows[key] = dict(zip(FIELDS, map(int, m.groups()[2:])))
        elif line.startswith('aot_profile_total '):
            m = TOTAL.fullmatch(line)
            if not m:
                raise ValueError('malformed profile total')
            totals = dict(zip(('dispatches','links','rate','samples','host_ns'), map(int,m.groups())))
            rate=totals['rate']
            if not rate or rate > 1024 or rate & (rate-1) or totals['samples'] > totals['dispatches']:
                raise ValueError('invalid profile totals')
            if any(sum(r[k] for r in rows.values()) != totals[k] for k in ('samples','host_ns')):
                raise ValueError('incomplete profile snapshot')
            if result:
                previous, prior_rows = result[-1]
                if rate != previous['rate'] or prior_rows.keys() - rows.keys() or any(totals[k] < previous[k] for k in ('dispatches','links','samples','host_ns')):
                    raise ValueError('nonmonotonic profile snapshots')
                if any(rows[key][k] < val[k] for key,val in prior_rows.items() for k in FIELDS):
                    raise ValueError('nonmonotonic profile buckets')
            item = totals, rows
            if not result or item != result[-1]:
                result.append(item)
            rows = {}
    if rows or len(result) < 2:
        raise ValueError('need at least two complete distinct snapshots')
    return result


def layout(directory):
    paths = sorted(directory.glob('generated_unit_*.cpp'))
    result = {}
    for p in paths:
        text = p.read_text()
        found = UNIT.findall(text)
        if len(found) != 1:
            raise ValueError(f'invalid registration: {p.name}')
        index, base, span = int(found[0][0]),int(found[0][1],16),int(found[0][2])
        if p.stem != f'generated_unit_{index:04d}' or not span or (base|span)&3 or base+span > 2**32:
            raise ValueError(f'invalid span: {p.name}')
        entries = set()
        registrations = ENTRY.findall(text)
        if len(registrations) != text.count("runtime.register_function("):
            raise ValueError(f"malformed registered entry: {p.name}")
        for pc, i, j in registrations:
            pc = int(pc,16)
            if int(i)!=index or int(j)!=index or not base <= pc < base+span or pc&3 or pc in entries:
                raise ValueError(f'invalid registered entry: {p.name}')
            entries.add(pc)
        name = f'recomp_unit_{index:04d}'
        result[name] = (base,base+span,entries,p)
    spans = sorted((v[0],v[1]) for v in result.values())
    if not spans or any(a[1]>b[0] for a,b in zip(spans,spans[1:])):
        raise ValueError('empty or overlapping layout')
    return result


def make_plan(profile, source, target, start=-2, end=-1, limit=3, level='1', keep=(), min_samples=1):
    if limit <= 0 or min_samples <= 0 or level not in ('1','2'):
        raise ValueError('positive limit, positive minimum samples and O1/O2 required')
    records = snapshots(profile)
    indices = [n if n>=0 else len(records)+n for n in (start,end)]
    if not 0<=indices[0]<indices[1]<len(records):
        raise ValueError('invalid interval')
    (ta,a),(tb,b) = (records[i] for i in indices)
    src,dst = layout(source),layout(target)
    source_entries = set().union(*(v[2] for v in src.values()))
    target_entries_all = set().union(*(v[2] for v in dst.values()))
    if source_entries != target_entries_all:
        raise ValueError("source/target registered entry sets differ")
    paths = [v[3] for v in dst.values()]
    existing = address_unit_optimizations(paths,keep,{})
    ranked = {}
    for key, after in b.items():
        name,pc=key
        before=a.get(key,{})
        delta={k:after[k]-before.get(k,0) for k in FIELDS}
        if not delta['samples']:
            if any(delta.values()):
                raise ValueError('profile bucket changed without a sample')
            continue
        if delta['failures'] or name in ('overflow','unnamed'):
            raise ValueError('faulted or unattributed interval')
        if name not in src:
            if not re.fullmatch(r'[^: ]+::0x[0-9A-Fa-f]{8}',name):
                raise ValueError('profile references an unknown generated unit')
            # Import wrappers do not correspond to physical generated units.
            continue
        if pc not in src[name][2]:
            raise ValueError('profile PC not a registered entry in source layout')
        row=ranked.setdefault(name,dict.fromkeys(FIELDS,0))
        for k in FIELDS: row[k]+=delta[k]
    chosen=[]; skipped=[]; undersampled=[]; overrides=dict(existing)
    for name,row in sorted(ranked.items(),key=lambda kv:(-kv[1]['host_ns'],kv[0])):
        if row['samples'] < min_samples:
            undersampled.append({'source_unit':name,'samples':row['samples'],'host_ns':row['host_ns']});continue
        lo,hi,entries,_=src[name]
        selection=address_unit_optimizations(paths,[(lo,hi,level)],{})
        # Verify entry-set parity, not just address-span overlap.
        target_entries=set().union(*(v[2] for v in dst.values() if v[3].stem in selection))
        if entries != target_entries:
            raise ValueError('source/target registered entries differ')
        fresh={k:v for k,v in selection.items() if k not in overrides}
        if not fresh:
            skipped.append(name); continue
        if len(chosen)>=limit: break
        overrides.update(fresh)
        chosen.append({'source_unit':name,'start':f'0x{lo:08X}','end':f'0x{hi:08X}',**row,'additional_units':sorted(fresh)})
    if not chosen:
        raise ValueError('no additional sampled units selected')
    return {'interpretation':'Inclusive sampled dispatch time; selected units are experimental, not exclusive segment timing or verified speed.',
            'profile_sha256':hashlib.sha256(profile.read_bytes()).hexdigest(),
            'source_layout_hashes':{v[3].name:hashlib.sha256(v[3].read_bytes()).hexdigest() for v in src.values()},
            'target_layout_hashes':{v[3].name:hashlib.sha256(v[3].read_bytes()).hexdigest() for v in dst.values()},
            'registered_entries':len(source_entries),
            'snapshot_indices':indices,'sampling_rate':tb['rate'],
            'interval_samples':tb['samples']-ta['samples'],'interval_host_ns':tb['host_ns']-ta['host_ns'],
            'selected':chosen,'already_covered':skipped,'existing_units':existing,'overrides':overrides,
            **({'min_samples':min_samples,'undersampled':undersampled} if min_samples!=1 else {}),
            'builder_args':[s for n,v in sorted(overrides.items()) for s in ('--aot-unit-opt',f'{n}:{v}')]}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('profile',type=Path);p.add_argument('--source-layout',required=True,type=Path);p.add_argument('--target-layout',required=True,type=Path)
    p.add_argument('--start',type=int,default=-2);p.add_argument('--end',type=int,default=-1)
    p.add_argument('--limit',type=int,default=3);p.add_argument('--min-samples',type=int,default=1,help='Minimum interval samples per entering unit (default 1; explicit higher threshold reduces sparse-sample selection)');p.add_argument('--level',choices=('1','2'),default='1');p.add_argument('--keep-range',type=address_optimization,action='append',default=[])
    p.add_argument('--output',required=True,type=Path);args=p.parse_args()
    try: result=make_plan(args.profile,args.source_layout,args.target_layout,args.start,args.end,args.limit,args.level,args.keep_range,args.min_samples)
    except ValueError as e: p.error(str(e))
    args.output.write_text(json.dumps(result,indent=2)+'\n')


if __name__=='__main__': main()
