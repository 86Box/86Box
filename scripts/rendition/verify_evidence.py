#!/usr/bin/env python3
"""Reject missing evidence annotations, duplicate IDs, malformed ratings.
RDV-EVID-000: mechanical source labeling, not silicon validation.
"""
import csv,re,sys
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2] / "src/video/rendition/v2x00"
with (ROOT/'evidence/claims.csv').open(newline='') as f: rows=list(csv.DictReader(f))
ids={r['id'] for r in rows}
errors=[]
if len(ids)!=len(rows):errors.append('duplicate evidence ID')
for r in rows:
  try:
    assert re.fullmatch(r'RDV-EVID-\d{3}',r['id'])
    assert int(r['confidence_E']) in range(6)
    assert int(r['fidelity_F']) in range(5)
    assert int(r['chip_bits_1_V2100_2_V2200']) in (1,2,3)
    assert r['statement'] and r['source']
  except (ValueError,AssertionError): errors.append('bad claim row '+str(r))
count=0
for path in sorted((ROOT/'src').rglob('*'))+sorted((ROOT/'include').rglob('*')):
  if path.suffix not in ('.c','.h'): continue
  count+=1; text=path.read_text(errors='replace')
  claims=set(re.findall(r'RDV-EVID-\d{3}',text))
  if not claims: errors.append('no evidence tag: '+str(path.relative_to(ROOT)))
  for c in claims-ids: errors.append('unregistered '+c+': '+str(path.relative_to(ROOT)))
  if not text.startswith('/* SPDX-License-Identifier: GPL-2.0-or-later'):
    errors.append('missing SPDX header: '+str(path.relative_to(ROOT)))
# Check that every non-infrastructure claim is named in at least one source or docs.
all_sources='\n'.join(p.read_text(errors='replace') for p in (ROOT/'src').rglob('*') if p.suffix in ('.c','.h'))
for c in sorted(ids):
  if c not in all_sources:errors.append('claim not referenced in source: '+c)
if errors:
  print('\n'.join('ERROR '+x for x in errors));sys.exit(1)
print(f'PASS: {len(ids)} claims, {count} C/H files, SPDX and source tags present')
