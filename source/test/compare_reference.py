#!/usr/bin/env python3
"""Cross-check the C++ parser (uasset_dump JSON) against the independent Python reference parser."""
import json, sys, os
sys.path.insert(0, os.path.dirname(__file__))
import reference_parser as ref

dump = {}
for line in open(sys.argv[1], encoding='utf-8'):
    d = json.loads(line); dump.setdefault(d['file'], []).append(d)
files = [l.strip() for l in open(sys.argv[2]) if l.strip()]
checked = mismatches = 0
for path in files:
    b = open(path, 'rb').read(); base = os.path.basename(path)
    d = [x for x in dump.get(base, [])]
    if not d: print('MISSING', base); mismatches += 1; continue
    d = d.pop(0); dump[base].remove(d) if d in dump[base] else None
    try:
        info = ref.parse(b)
    except Exception as e:
        # reference can't parse: C++ must not claim a parsed summary with thumbnails it can't justify
        if d['summary'] and d['thumbs'] and not d['scan']:
            print('DIFF (ref failed: %s) %s' % (e, base)); mismatches += 1
        continue
    checked += 1
    exp_thumbs = []
    if info['thumb_off'] > 0:
        r = ref.R(b, info['thumb_off']); n = r.i32()
        for _ in range(n):
            cls = r.fstr(); r.fstr(); fo = r.i32()
            rr = ref.R(b, fo); w = rr.i32(); h = rr.i32(); sz = rr.i32()
            exp_thumbs.append((cls, w, abs(h), fo + 12, sz if (w and h) else 0))
    got_thumbs = [(t['class'], t['w'], t['h'], t['off'], t['size']) for t in d['thumbs']]
    ar = ref.assetreg(b, info['ar_off'], info) if info['ar_off'] > 0 else []
    exp_assets = [(p, c, len(t)) for p, c, t in ar]
    got_assets = [(a['path'], a['class'], a['tags']) for a in d['assets']]
    ok = (got_thumbs == exp_thumbs and got_assets == exp_assets and d['ue4'] == info['ue4'] and d['ue5'] == info['ue5']
          and d['cooked'] == info['cooked'])
    if not ok:
        mismatches += 1
        print('DIFF', base, '\n  thumbs', got_thumbs, '\n  expect', exp_thumbs, '\n  assets', got_assets[:2], '\n  expect', exp_assets[:2])
print(f'{checked} files cross-checked against the reference parser, {mismatches} mismatch(es)')
sys.exit(1 if mismatches else 0)
