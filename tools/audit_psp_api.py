#!/usr/bin/env python3
"""Enumerate literal PPSSPP HLE tables + PSPRecomp registry + runtime candidate pairs.
No automatic semantic promotion; reviewed evidence is separate from presence.
"""
import argparse,csv,hashlib,json,re,subprocess,zipfile,collections,pathlib
P=pathlib.Path
ap=argparse.ArgumentParser();ap.add_argument('--ppsspp',type=P,required=True);ap.add_argument('--psprecomp',type=P,required=True);ap.add_argument('--source',type=P,required=True);ap.add_argument('--probe',type=P,required=True);ap.add_argument('--out',type=P,required=True);ap.add_argument('--review',type=P);ap.add_argument('--checkpoint',default='NM080');args=ap.parse_args();args.out.mkdir(parents=True,exist_ok=True)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def clean(t):return re.sub(r'/\*.*?\*/|//[^\n]*',lambda m:'\n'*m.group().count('\n'),t,flags=re.S)
def nid(v):return f'{int(v,16):08X}'
rows={}; tables={}; maps=[]; aliases=[]; unresolved=[]
def add(lib,n,name,ref,variant='unspecified',alias=''):
 k=(lib,n,variant); r=rows.setdefault(k,{'names':set(),'refs':set(),'alias':set()});r['names'].add(name);r['refs'].add(ref);r['alias'].add(alias) if alias else None
with zipfile.ZipFile(args.ppsspp) as z:
 pp_commit=z.comment.decode(errors='replace').strip()
 for path in z.namelist():
  if not re.search(r'/Core/HLE/[^/]+\.cpp$',path):continue
  text=clean(z.read(path).decode(errors='replace'))
  for m in re.finditer(r'\bHLEFunction\s+(\w+)\s*\[\s*\]\s*=\s*\{(.*?)\n\s*\};',text,re.S):
   arr=m[1]; body=m[2]; entries=[]
   for x in re.finditer(r'\{\s*(0[xX][0-9a-fA-F]+)\s*,\s*([^\n]*?),\s*"([^"\n]+)"',body):
    entries.append((nid(x[1]),x[3],f'{path}:{text.count(chr(10),0,m.start(2)+x.start())+1}'))
   tables.setdefault(arr,[]).append((path,entries));
   if not entries:unresolved.append((path,arr,'no literal entries parsed'))
  for m in re.finditer(r'RegisterHLEModule\s*\(\s*"([^"]+)"\s*,\s*(?:ARRAY_SIZE|std::size)\s*\(\s*(\w+)\s*\)\s*,\s*\2\s*\)|\{\s*"([^"]+)"\s*,\s*(?:ARRAY_SIZE|std::size)\s*\(\s*(\w+)\s*\)\s*,\s*\4\s*\}',text):
   maps.append((m[1] or m[3],m[2] or m[4],path))
  if path.endswith('/HLETables.cpp'):
   for m in re.finditer(r'\{\s*"([^"]+)"\s*,\s*\{\s*(0[xX][0-9a-fA-F]+)\s*,\s*(0[xX][0-9a-fA-F]+|0)\s*,\s*(0[xX][0-9a-fA-F]+|0)\s*,\s*(0[xX][0-9a-fA-F]+|0)\s*,\s*(0[xX][0-9a-fA-F]+|0)\s*\}',text):
    for fw,v in zip(['6.30-6.39','6.00-6.20','5.01-5.55','3.95-4.05'],m.groups()[2:]):
     if int(v,16):aliases.append((m[1],nid(v),nid(m[2]),fw,path))
 mapped=set()
 for lib,arr,path in maps:
  candidates=tables.get(arr,[]); exact=[v for v in candidates if v[0]==path]; candidates=exact or candidates
  if len(candidates)!=1:unresolved.append((path,arr,'missing or ambiguous mapping'));continue
  mapped.add((candidates[0][0],arr))
  for n,name,ref in candidates[0][1]:add(lib,n,name,ref)
 for arr,items in tables.items():
  for path,entries in items:
   if (path,arr) not in mapped:
    unresolved.append((path,arr,f'unmapped array, {len(entries)} literal rows'))
    for n,name,ref in entries:add('@unmapped:'+arr,n,name,ref)
 for lib,n,canonical,fw,path in aliases:
  base=rows.get((lib,canonical,'unspecified'),{});add(lib,n,' / '.join(sorted(base.get('names',{'unknown'}))),path,fw,canonical)
reg_re=re.compile(r'add\s*\(\s*"([^"]+)"\s*,\s*(0[xX][0-9a-fA-F]+)[uU]?\s*,\s*"([^"]+)"')
with zipfile.ZipFile(args.psprecomp) as z:
 pr_commit=z.comment.decode(errors='replace').strip()
 for path in z.namelist():
  if path.endswith('/src/nid_registry.cpp'):
   for m in reg_re.finditer(z.read(path).decode(errors='replace')):add(m[1],nid(m[2]),m[3],path)
  if path.endswith('/configs/nids.csv'):
   for line in z.read(path).decode(errors='replace').splitlines():
    f=line.split(',');
    if len(f)>=3 and re.fullmatch(r'0[xX][a-fA-F0-9]+',f[1].strip()):add(f[0].strip(),nid(f[1].strip()),f[2].strip(),path)
source=args.source; src_refs=collections.defaultdict(set); libs=set(); literals=set(); runtime_registry=(source/'src/nid_registry.cpp').read_text()
for m in reg_re.finditer(runtime_registry):add(m[1],nid(m[2]),m[3],'NM source registry');libs.add(m[1])
for p in (source/'src').rglob('*.cpp'):
 if p.name=='nid_registry.cpp':continue
 t=clean(p.read_text());
 for m in re.finditer(r'\b0[xX]([0-9a-fA-F]{8})[uU]?\b',t):
  n=m[1].upper();literals.add(n);src_refs[n].add(f'{p.relative_to(source)}:{t.count(chr(10),0,m.start())+1}')
 libs.update(re.findall(r'register_hle\s*\(\s*"([^"]+)"',t));libs.update(re.findall(r'\badd\s*\(\s*"([^"]+)"\s*,\s*0[xX]',t))
pairs={(lib,n) for lib,n,fw in rows if not lib.startswith('@')};pairs.update((lib,n) for lib in libs for n in literals)
probe=subprocess.run([str(args.probe.resolve())],input=''.join(f'{lib}\t{n}\n' for lib,n in sorted(pairs)),text=True,capture_output=True,check=True)
bound={tuple(x.split('\t')) for x in probe.stdout.splitlines()};
for lib,n in bound:
 if not any(k[:2]==(lib,n) for k in rows):add(lib,n,'unknown','Runtime probe unmatched registration')
review=json.loads(args.review.read_text()) if args.review else {};fields='library nid_hex function firmware_model scope scope_reason status implementation_path supported_semantics missing_semantics test_ids reference_source validation_kind evidence priority last_checkpoint binding_present alias_of'.split(); stats=collections.Counter(); groups=collections.defaultdict(collections.Counter)
with (args.out/'PSP_API_COVERAGE.tsv').open('w',newline='') as f:
 w=csv.DictWriter(f,fields,delimiter='\t');w.writeheader()
 for (lib,n,fw),v in sorted(rows.items()):
  b=(lib,n) in bound; q=review.get(f'{lib}:{n}',{});scope='user-mode candidate' if 'ForUser' in lib or lib=='Kernel_Library' or lib.endswith('_user') else 'scope unreviewed'; status=q.get('status','UNKNOWN'); evidence='Exact runtime probe registration present; semantic review pending' if b else 'No binding in diagnostic 32MiB Linux installation; scope/alternate paths unreviewed';
  if lib.startswith('@'):evidence='Unmapped reference table; library unresolved'
  if status=='MISSING' and b:raise ValueError(f'Missing entry now bound: {lib}:{n}')
  if status in ('PARTIAL','IMPLEMENTED','TESTED','VERIFIED') and not b:raise ValueError(f'Reviewed functional entry not bound: {lib}:{n}')
  if fw!='unspecified':status='UNKNOWN';q={}
  row=dict(library=lib,nid_hex='0x'+n,function=' / '.join(sorted(v['names'])),firmware_model=fw,scope=q.get('scope',scope),scope_reason=q.get('scope_reason','Privilege/model and alias scope require review; no exclusions authorized'),status=status,implementation_path=q.get('path','; '.join(sorted(src_refs[n])) if b else ''),supported_semantics=q.get('supported',''),missing_semantics=q.get('missing',''),test_ids=q.get('tests',''),reference_source='; '.join(sorted(v['refs'])),validation_kind=q.get('validation','registration probe only'),evidence=q.get('evidence',evidence),priority=q.get('priority','unranked'),last_checkpoint=args.checkpoint,binding_present='yes' if b else 'no',alias_of='; '.join(sorted(v['alias'])))
  w.writerow(row);stats[status]+=1;groups[lib][status]+=1
with (args.out/'PSP_API_UNRESOLVED.tsv').open('w') as f:
 w=csv.writer(f,delimiter='\t');w.writerow(['reference','table','reason']);w.writerows(unresolved)
with (args.out/'PSP_API_LIBRARY_TOTALS.tsv').open('w') as f:
 w=csv.writer(f,delimiter='\t');cols=['MISSING','PARTIAL','IMPLEMENTED','TESTED','VERIFIED','UNKNOWN'];w.writerow(['library','rows',*cols]);w.writerows([lib,sum(c.values()),*[c[x] for x in cols]] for lib,c in sorted(groups.items()))
summary={'ppsspp_sha256':sha(args.ppsspp),'ppsspp_commit':pp_commit,'psprecomp_sha256':sha(args.psprecomp),'psprecomp_commit':pr_commit,'reference_rows':len(rows),'unique_pairs':len({k[:2] for k in rows}),'variant_rows':sum(k[2]!='unspecified' for k in rows),'unmapped_rows':sum(k[0].startswith('@') for k in rows),'probe_pairs':len(pairs),'bound_pairs':len(bound),'status':dict(stats),'unresolved_table_records':len(unresolved),'limitations':'Literal table parser only; macro/dynamic registrations, commented-out definitions, firmware/model coverage and alias equivalence not exhaustive. No scope exclusions or overall percentage. Bound count is not functionality. Candidate literals and registry names not treated as proof.'};(args.out/'PSP_API_SUMMARY.json').write_text(json.dumps(summary,indent=2)+'\n');print(json.dumps(summary,indent=2))
