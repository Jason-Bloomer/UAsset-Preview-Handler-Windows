#!/usr/bin/env python3
"""Mutation fuzzing: truncations, byte flips and hostile integers around the parsed structures.
Run the sanitizer build of uasset_dump over the results; any crash/ASan report fails."""
import os, random, struct, subprocess, sys, tempfile
tool, listfile, n = sys.argv[1], sys.argv[2], int(sys.argv[3])
srcs = [l.strip() for l in open(listfile) if l.strip()]
rng = random.Random(42)
out = tempfile.mkdtemp(prefix='uafuzz_')
for i in range(n):
    b = bytearray(open(rng.choice(srcs), 'rb').read())
    kind = rng.randrange(5)
    if kind == 0:                       # truncate
        b = b[:rng.randrange(0, len(b) + 1)]
    elif kind == 1:                     # flip bytes, biased to the header
        for _ in range(rng.randrange(1, 40)):
            p = rng.randrange(0, min(len(b), 4096) if rng.random() < .7 else len(b)); b[p] = rng.randrange(256)
    elif kind == 2:                     # hostile int32s at aligned positions
        for _ in range(rng.randrange(1, 12)):
            p = rng.randrange(0, max(1, min(len(b), 2048) - 4)) & ~3
            b[p:p+4] = struct.pack('<i', rng.choice([0, -1, 1, 0x7fffffff, -0x80000000, len(b), len(b) - 4, -len(b), 65536, -65536]))
    elif kind == 3:                     # duplicate/shift a chunk
        p = rng.randrange(0, len(b)); q = rng.randrange(0, len(b)); b[p:p] = b[q:q+rng.randrange(1, 512)]
    else:                               # random tail garbage after a valid header
        b = b[:rng.randrange(64, max(65, len(b)))] + os.urandom(rng.randrange(0, 4096))
    open(os.path.join(out, f'f{i:05d}.uasset'), 'wb').write(b)
files = sorted(os.listdir(out))
bad = 0
for k in range(0, len(files), 200):
    batch = [os.path.join(out, f) for f in files[k:k+200]]
    r = subprocess.run([tool, '--png', out] + batch, capture_output=True, text=True, errors='replace',
                       env=dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=0', UBSAN_OPTIONS='print_stacktrace=1:halt_on_error=1'))
    if r.returncode != 0 or 'ERROR: AddressSanitizer' in r.stderr or 'runtime error' in r.stderr:
        bad += 1; print('FAILURE in batch', k, r.returncode, r.stderr[:2000])
print(f'{n} mutated files, {bad} failing batch(es)')
sys.exit(1 if bad else 0)
