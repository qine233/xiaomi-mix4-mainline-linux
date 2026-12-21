#!/usr/bin/env python3
import struct, sys

DEV = sys.argv[1] if len(sys.argv) > 1 else '/dev/sda28'
GEOM_MAGIC = 0x616c4467
HDR_MAGIC = 0x414c5030

f = open(DEV, 'rb')

def rd(off, n):
    f.seek(off)
    return f.read(n)

print('size', f.seek(0, 2))
for off in (4096, 8192, 12288):
    b = rd(off, 64)
    if len(b) >= 52:
        magic, struct_size = struct.unpack_from('<II', b, 0)
        if magic == GEOM_MAGIC:
            max_size, slots, blk = struct.unpack_from('<III', b, 40)
            print('GEOM at', off, 'struct_size', struct_size, 'max_size', max_size, 'slots', slots, 'blk', blk)

g = rd(4096, 64)
magic, struct_size = struct.unpack_from('<II', g, 0)
print('geom@4096 magic=%08x struct=%d' % (magic, struct_size))
if magic != GEOM_MAGIC:
    sys.exit(1)
max_size, slots, blk = struct.unpack_from('<III', g, 40)
print('max_size', max_size, 'slots', slots, 'blk', blk)

# Try likely metadata offsets. Typically 4096 + 4096*2 = 12288, slots spaced by max_size.
cands = []
for base in (12288, 8192, 4096 + 4096 + max_size):
    cands.append(base)
for slot in range(slots):
    cands.append(12288 + slot * max_size)
seen = set()
hdr_off = None
for off in cands:
    if off in seen:
        continue
    seen.add(off)
    b = rd(off, 16)
    if len(b) >= 4:
        m = struct.unpack_from('<I', b, 0)[0]
        print('probe', off, 'magic=%08x' % m)
        if m == HDR_MAGIC:
            hdr_off = off
            break
if hdr_off is None:
    print('header magic not found')
    sys.exit(1)

h = rd(hdr_off, 512)
magic, maj, minv, hsize = struct.unpack_from('<IHHI', h, 0)
tables_size = struct.unpack_from('<I', h, 44)[0]
print('HDR at', hdr_off, 'ver', maj, minv, 'hsize', hsize, 'tables_size', tables_size)
# table descriptors start at offset 80: 4 descriptors of 12 bytes
descs = []
for i in range(4):
    o, ne, es = struct.unpack_from('<III', h, 80 + i * 12)
    descs.append((o, ne, es))
names = ['partitions', 'extents', 'groups', 'block_devices']
for n, (o, ne, es) in zip(names, descs):
    print(n, 'off', o, 'num', ne, 'entry_size', es)

tbl = rd(hdr_off + hsize, tables_size)
po, pne, pes = descs[0]
eo, ene, ees = descs[1]
extents = []
raw_e = tbl[eo:eo + ene * ees]
print('extents raw hex', raw_e.hex())
for i in range(ene):
    e = tbl[eo + i * ees: eo + (i + 1) * ees]
    print('extent %d hex=%s' % (i, e.hex()))
for i in range(pne):
    p = tbl[po + i * pes: po + (i + 1) * pes]
    nm = p[:36].split(b'\0', 1)[0].decode('utf-8', 'replace')
    attr, fe, ne, gi = struct.unpack_from('<IIII', p, 36)
    print('PART %-16s attr=%08x first_ext=%d num_ext=%d group=%d' % (nm, attr, fe, ne, gi))
