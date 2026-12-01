#!/usr/bin/env python3
"""UAsset Preview parser tests.   python3 test/run_tests.py <uasset_dump> <list-of-asset-paths>
Checks: agreement with the independent reference parser, colour order of decoded thumbnails,
the signature-scan fallback, cooked-package handling, and display text."""
import json, os, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(__file__))
import reference_parser as ref
from PIL import Image

tool, listfile = sys.argv[1], sys.argv[2]
files = [l.strip() for l in open(listfile) if l.strip()]
tmp = tempfile.mkdtemp(prefix='uatest_')
fails = []

def dump(paths, png=None):
    args = [tool] + (['--png', png] if png else []) + list(paths)
    r = subprocess.run(args, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return [json.loads(l) for l in r.stdout.splitlines()]

def test(fn):
    try: fn(); print('  PASS ', fn.__name__)
    except AssertionError as e: print('  FAIL ', fn.__name__, e); fails.append(fn.__name__)
    return fn

def find(name): return next(f for f in files if f.endswith('/' + name))

@test
def matches_reference_parser():
    out = os.path.join(tmp, 'all.jsonl')
    open(out, 'w').write('\n'.join(json.dumps(d) for d in dump(files)))
    r = subprocess.run([sys.executable, os.path.join(os.path.dirname(__file__), 'compare_reference.py'), out, listfile], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout[-2000:]

@test
def normal_maps_decode_lavender():
    # A tangent-space normal map averages roughly (128,128,255): proves the BGR->RGB handling for
    # both UE4 PNG and UE5 JPEG thumbnails.
    d = os.path.join(tmp, 'nm'); os.makedirs(d)
    res = dump([find('T_Tech_Hex_Tile_N.uasset'), find('T_Manny_01_BN.uasset')], d)
    assert [x['thumbs'][0]['jpeg'] for x in res] == [False, True]
    for stem in ('T_Tech_Hex_Tile_N', 'T_Manny_01_BN'):
        im = Image.open(os.path.join(d, stem + '.png')).convert('RGB')
        px = im.get_flattened_data() if hasattr(im, 'get_flattened_data') else im.getdata()
        r, g, b = [sum(c) / len(c) for c in zip(*px)]
        assert b > r + 40 and b > g + 40, (stem, r, g, b)

@test
def scan_fallback_finds_same_thumbnail():
    for name in ('1M_Cube.uasset', 'T_Manny_01_BN.uasset', 'BP_FirstPersonCharacter.uasset'):
        src = find(name); b = bytearray(open(src, 'rb').read())
        info = ref.parse(bytes(b))
        b[info['thumb_off_pos']:info['thumb_off_pos'] + 4] = struct.pack('<i', 0x7FFFFFF0)  # break the table pointer
        bad = os.path.join(tmp, 'broken_' + name); open(bad, 'wb').write(b)
        good_dir, bad_dir = os.path.join(tmp, 'g'), os.path.join(tmp, 'b')
        os.makedirs(good_dir, exist_ok=True); os.makedirs(bad_dir, exist_ok=True)
        g = dump([src], good_dir)[0]; x = dump([bad], bad_dir)[0]
        assert x['scan'] and 'decoded' in x, x
        a = Image.open(os.path.join(good_dir, name[:-7] + '.png')); c = Image.open(os.path.join(bad_dir, 'broken_' + name[:-7] + '.png'))
        if name.startswith('BP_'):
            # the scan picks the first record (the Blueprint's); both records hold the same render
            assert a.size == c.size
        else:
            assert a.tobytes() == c.tobytes(), name

@test
def cooked_packages_are_recognised():
    cooked = [f for f in files if '/TestUE5_' in f or '/TestManyAssets/' in f]
    res = dump(cooked)
    assert all(r['package'] and r['cooked'] and not r['thumbs'] for r in res), [r['file'] for r in res if not r['cooked']]

@test
def not_a_package():
    p = os.path.join(tmp, 'junk.uasset'); open(p, 'wb').write(b'hello world' * 100)
    r = dump([p])[0]
    assert not r['package'] and not r['thumbs']

@test
def display_text():
    res = {r['file']: r for r in dump([find('T_Manny_01_BN.uasset'), find('1M_Cube.uasset'), find('MI_RageBar.uasset'),
                                       find('BP_FirstPersonCharacter.uasset'), find('M_DevZone.uasset')])}
    t = dict(res['T_Manny_01_BN.uasset']['display'])
    assert t.get('Dimensions') == '1024 × 1024' and t.get('Format') == 'BC5', t
    assert res['T_Manny_01_BN.uasset']['engine'] == 'Unreal Engine 5.6.0'
    m = dict(res['1M_Cube.uasset']['display'])
    assert m.get('Triangles') and m.get('Approx. size (cm)'), m
    assert res['1M_Cube.uasset']['friendly'] == 'Static Mesh' and res['1M_Cube.uasset']['badge'] == 'SM'
    assert dict(res['MI_RageBar.uasset']['display']).get('Parent') == 'M_HealthBar'
    bp = res['BP_FirstPersonCharacter.uasset']
    assert bp['friendly'] == 'Blueprint Class' and dict(bp['display']).get('Parent class') == 'Character', bp['display']
    assert dict(res['M_DevZone.uasset']['display']).get('Blend mode') == 'Translucent'

print(f"\n{len(fails)} failure(s)" if fails else "\nAll tests passed.")
sys.exit(1 if fails else 0)
