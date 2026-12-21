#!/usr/bin/env python3
"""Stream the customized Ubuntu rootfs as a tar archive with authentic metadata.

The rootfs was extracted on macOS as a non-root user, so on-disk ownership and
setuid bits are lost.  We restore them from `unsquashfs -lln` metadata
(.cache/ubuntu-lln.txt).  Files added/modified by prepare_ubuntu_rootfs.py get
root:root (or 1000:1000 under /home/odin), preserving host mode bits.

Usage:
  pack_ubuntu_rootfs.py [--gzip-level N] [--stats-out FILE]
Writes tar (optionally gzip-compressed) to stdout; diagnostics go to stderr.
"""
import argparse
import gzip
import os
import re
import stat
import sys
import tarfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
ROOT = Path('/Volumes/ubuntu-cs/rootfs')
LLN = REPO / '.cache/ubuntu-lln.txt'

LINE_RE = re.compile(
    r'^([-bcdlps])([rwxsStT-]{9})\s+(\d+)/(\d+)\s+(.+?)\s+'
    r'(\d{4}-\d{2}-\d{2} \d{2}:\d{2})\s+(.*)$')

TYPE_MAP = {
    '-': tarfile.REGTYPE,
    'd': tarfile.DIRTYPE,
    'l': tarfile.SYMTYPE,
    'c': tarfile.CHRTYPE,
    'b': tarfile.BLKTYPE,
    'p': tarfile.FIFOTYPE,
}


def parse_mode(m):
    u = (4 if m[0] == 'r' else 0) | (2 if m[1] == 'w' else 0) | (1 if m[2] in 'xs' else 0)
    su = 0o4000 if m[2] in 'sS' else 0
    g = (4 if m[3] == 'r' else 0) | (2 if m[4] == 'w' else 0) | (1 if m[5] in 'xs' else 0)
    sg = 0o2000 if m[5] in 'sS' else 0
    o = (4 if m[6] == 'r' else 0) | (2 if m[7] == 'w' else 0) | (1 if m[8] in 'xt' else 0)
    st = 0o1000 if m[8] in 'tT' else 0
    return su | sg | st | (u << 6) | (g << 3) | o


def load_meta():
    meta = {}
    bad = 0
    with open(LLN, 'r', encoding='utf-8', errors='surrogateescape') as f:
        for line in f:
            line = line.rstrip('\n')
            m = LINE_RE.match(line)
            if not m:
                bad += 1
                continue
            typ, mod_s, uid_s, gid_s, sz, _dt, rest = m.groups()
            if rest == 'squashfs-root':
                rel = '.'
            elif rest.startswith('squashfs-root/'):
                rel = rest[len('squashfs-root/'):]
            else:
                bad += 1
                continue
            linkname = None
            if typ == 'l':
                if ' -> ' in rel:
                    rel, linkname = rel.split(' -> ', 1)
                else:
                    bad += 1
                if ' -> ' in sz:  # size column of symlink is just digits; keep safe
                    pass
            devmajor = devminor = 0
            if typ in 'cb':
                try:
                    a, b = sz.split(',')
                    devmajor, devminor = int(a), int(b)
                except ValueError:
                    bad += 1
            meta[rel] = {
                'type': TYPE_MAP.get(typ, tarfile.REGTYPE),
                'mode': parse_mode(mod_s),
                'uid': int(uid_s), 'gid': int(gid_s),
                'devmajor': devmajor, 'devminor': devminor,
                'linkname': linkname,
            }
    if bad:
        print(f'warning: {bad} unparsed lln lines', file=sys.stderr)
    return meta


def walk_actual():
    """Yield relative paths (parents first, sorted) for all real fs entries."""
    stack = ['.']
    while stack:
        rel = stack.pop()
        yield rel
        full = ROOT if rel == '.' else ROOT / rel
        try:
            entries = sorted(os.scandir(full), key=lambda e: e.name)
        except PermissionError:
            print(f'warning: cannot read dir {full}', file=sys.stderr)
            continue
        dirs = []
        for e in entries:
            if e.name == '.DS_Store' or e.name.startswith('._'):
                continue
            child = e.name if rel == '.' else f'{rel}/{e.name}'
            if e.is_symlink():
                yield child
            elif e.is_dir(follow_symlinks=False):
                dirs.append(child)
            else:
                yield child
        for d in reversed(dirs):
            stack.append(d)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gzip-level', type=int, default=1)
    ap.add_argument('--stats-out', type=Path)
    args = ap.parse_args()

    meta = load_meta()
    print(f'loaded {len(meta)} lln metadata entries', file=sys.stderr)

    seen = set()
    stats = {'files': 0, 'dirs': 0, 'symlinks': 0, 'devs': 0, 'bytes': 0,
             'new': 0, 'dirs_1000': 0}

    raw_out = sys.stdout.buffer
    if args.gzip_level > 0:
        out = gzip.GzipFile(fileobj=raw_out, mode='wb',
                            compresslevel=args.gzip_level, mtime=0)
    else:
        out = raw_out

    inode_seen = {}
    count = 0
    with tarfile.open(fileobj=out, mode='w|', format=tarfile.GNU_FORMAT,
                      encoding='utf-8', errors='surrogateescape') as tf:
        for rel in walk_actual():
            if rel in seen:
                continue
            seen.add(rel)
            full = ROOT if rel == '.' else ROOT / rel
            try:
                st = os.lstat(full)
            except FileNotFoundError:
                continue
            m = meta.get(rel)
            count += 1
            if count % 10000 == 0:
                print(f'  {count} entries, {stats["bytes"]/1e6:.1f} MB data',
                      file=sys.stderr)

            ti = tarfile.TarInfo(rel)
            ti.mtime = int(st.st_mtime)
            ti.uname = ''
            ti.gname = ''
            # Determine type from actual fs unless metadata says char/block dev.
            if m and m['type'] in (tarfile.CHRTYPE, tarfile.BLKTYPE):
                ti.type = m['type']
                ti.mode = m['mode']
                ti.uid, ti.gid = m['uid'], m['gid']
                ti.devmajor, ti.devminor = m['devmajor'], m['devminor']
                ti.size = 0
                tf.addfile(ti)
                stats['devs'] += 1
                continue

            is_home_odin = (rel == 'home/odin' or rel.startswith('home/odin/'))
            if m:
                ti.mode = m['mode']
                ti.uid, ti.gid = m['uid'], m['gid']
            else:
                stats['new'] += 1
                ti.mode = stat.S_IMODE(st.st_mode)
                if is_home_odin:
                    ti.uid = ti.gid = 1000
                else:
                    ti.uid = ti.gid = 0

            if stat.S_ISLNK(st.st_mode):
                target = os.readlink(full)
                ti.type = tarfile.SYMTYPE
                ti.linkname = target
                ti.size = 0
                if not m:
                    ti.mode = 0o777
                tf.addfile(ti)
                stats['symlinks'] += 1
            elif stat.S_ISDIR(st.st_mode):
                ti.type = tarfile.DIRTYPE
                ti.size = 0
                if rel == '.':
                    ti.mode = 0o755
                    ti.uid = ti.gid = 0
                tf.addfile(ti)
                stats['dirs'] += 1
            elif stat.S_ISREG(st.st_mode):
                # Preserve hardlinks within the tree.
                if st.st_nlink > 1:
                    key = (st.st_dev, st.st_ino)
                    first = inode_seen.get(key)
                    if first is not None:
                        ti.type = tarfile.LNKTYPE
                        ti.linkname = first
                        ti.size = 0
                        tf.addfile(ti)
                        stats['files'] += 1
                        continue
                    inode_seen[key] = rel
                ti.type = tarfile.REGTYPE
                ti.size = st.st_size
                if ti.size == 0:
                    tf.addfile(ti)
                else:
                    with open(full, 'rb') as f:
                        tf.addfile(ti, f)
                stats['files'] += 1
                stats['bytes'] += st.st_size
            else:
                print(f'skipping special {rel}', file=sys.stderr)

        # Add character/block device nodes that exist only in the squashfs
        # metadata (host extraction could not create them).
        for rel in sorted(meta):
            if rel in seen:
                continue
            m = meta[rel]
            if m['type'] not in (tarfile.CHRTYPE, tarfile.BLKTYPE):
                continue
            full = ROOT / rel
            if full.exists() and not os.path.islink(full):
                # An actual placeholder is present; use it as a regular/symlink
                continue
            ti = tarfile.TarInfo(rel)
            ti.type = m['type']
            ti.mode = m['mode']
            ti.uid, ti.gid = m['uid'], m['gid']
            ti.devmajor, ti.devminor = m['devmajor'], m['devminor']
            ti.mtime = 0
            tf.addfile(ti)
            seen.add(rel)
            stats['devs'] += 1

    if args.gzip_level > 0:
        out.close()
    print(f'done: {stats}', file=sys.stderr)
    missing = sum(1 for r, m in meta.items()
                  if r not in seen and m['type'] in (tarfile.REGTYPE, tarfile.DIRTYPE))
    print(f'lln entries not on disk: {missing}', file=sys.stderr)
    if args.stats_out:
        args.stats_out.write_text(repr(stats) + '\n')


if __name__ == '__main__':
    main()
