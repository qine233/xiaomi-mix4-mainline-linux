#!/usr/bin/env python3
"""Customize the extracted Ubuntu 26.04 ARM64 rootfs for Xiaomi MIX 4 (odin).

Usage: prepare_ubuntu_rootfs.py [/Volumes/ubuntu-cs/rootfs]
Run against the case-sensitive extraction (HFSX image), not the old case-folded tree.
"""
import datetime
import hashlib
import os
import secrets
import shutil
import stat
import subprocess
import sys
import uuid
from pathlib import Path

ROOT = Path(sys.argv[1] if len(sys.argv) > 1 else '/Volumes/ubuntu-cs/rootfs')
REPO = Path(__file__).resolve().parent.parent
UUID_FILE = REPO / '.cache/ubuntu-root-uuid.txt'
USER = 'odin'
UID = GID = 1000
PASSWORD = 'odin'
GROUPS = ['adm', 'dialout', 'cdrom', 'floppy', 'sudo', 'audio', 'dip',
          'video', 'plugdev', 'netdev', 'bluetooth', 'scanner', 'render',
          'input', 'lpadmin']


def write(rel, content, mode=None):
    p = ROOT / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    if p.is_symlink() or p.exists():
        if p.is_dir() and not p.is_symlink():
            raise SystemExit(f'refusing to overwrite directory {p}')
        p.unlink()
    p.write_text(content)
    if mode is not None:
        os.chmod(p, mode)


def ensure_symlink(rel, target):
    p = ROOT / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    if p.is_symlink() or p.exists():
        p.unlink()
    p.symlink_to(target)


def main():
    if not (ROOT / 'etc/os-release').exists():
        raise SystemExit(f'{ROOT} does not look like an Ubuntu rootfs')
    # 1. hostname / hosts / machine-id
    write('etc/hostname', 'odin\n', 0o644)
    write('etc/hosts', (
        '127.0.0.1\tlocalhost\n'
        '127.0.1.1\todin\n'
        '\n'
        '# The following lines are desirable for IPv6 capable hosts\n'
        '::1     localhost ip6-localhost ip6-loopback\n'
        'fe00::0 ip6-localnet\n'
        'ff00::0 ip6-mcastprefix\n'
        'ff02::1 ip6-allnodes\n'
        'ff02::2 ip6-allrouters\n'
    ), 0o644)
    mid_file = ROOT / 'etc/machine-id'
    if not mid_file.exists() or not mid_file.read_text().strip():
        write('etc/machine-id', secrets.token_hex(16) + '\n', 0o444)
    else:
        os.chmod(mid_file, 0o444)

    # 2. root filesystem UUID and fstab
    if UUID_FILE.exists():
        root_uuid = UUID_FILE.read_text().strip()
    else:
        root_uuid = str(uuid.uuid4())
        UUID_FILE.write_text(root_uuid + '\n')
    write('etc/fstab', (
        '# <file system> <mount point> <type> <options> <dump> <pass>\n'
        f'UUID={root_uuid} / ext4 rw,noatime,errors=remount-ro 0 1\n'
    ), 0o644)
    print(f'root UUID: {root_uuid}')

    # 3. user account
    passwd = (ROOT / 'etc/passwd').read_text().splitlines()
    if not any(l.startswith(f'{USER}:') for l in passwd):
        passwd.append(f'{USER}:x:{UID}:{GID}:Odin:/home/{USER}:/bin/bash')
        write('etc/passwd', '\n'.join(passwd) + '\n', 0o644)

    group_lines = (ROOT / 'etc/group').read_text().splitlines()
    names = {l.split(':')[0] for l in group_lines}
    if USER not in names:
        group_lines.append(f'{USER}:x:{GID}:')
    out_groups = []
    for l in group_lines:
        parts = l.split(':')
        name = parts[0]
        if name in GROUPS and len(parts) == 4:
            members = [m for m in parts[3].split(',') if m]
            if USER not in members:
                members.append(USER)
            parts[3] = ','.join(members)
            l = ':'.join(parts)
        out_groups.append(l)
    write('etc/group', '\n'.join(out_groups) + '\n', 0o644)

    gshadow = (ROOT / 'etc/gshadow').read_text().splitlines()
    names = {l.split(':')[0] for l in gshadow}
    if USER not in names:
        gshadow.append(f'{USER}:!::')
    out_gs = []
    for l in gshadow:
        parts = l.split(':')
        name = parts[0]
        if name in GROUPS and len(parts) >= 4:
            members = [m for m in parts[3].split(',') if m]
            if USER not in members:
                members.append(USER)
            parts[3] = ','.join(members)
            l = ':'.join(parts)
        out_gs.append(l)
    write('etc/gshadow', '\n'.join(out_gs) + '\n', 0o640)

    shadow = (ROOT / 'etc/shadow').read_text().splitlines()
    if not any(l.startswith(f'{USER}:') for l in shadow):
        h = subprocess.check_output(
            ['openssl', 'passwd', '-1', '-salt', USER, PASSWORD], text=True).strip()
        days = int(datetime.datetime.now(datetime.timezone.utc).timestamp() // 86400)
        shadow.append(f'{USER}:{h}:{days}:0:99999:7:::')
        write('etc/shadow', '\n'.join(shadow) + '\n', 0o640)

    # 4. home directory from /etc/skel
    home = ROOT / 'home' / USER
    home.mkdir(parents=True, exist_ok=True)
    os.chmod(home, 0o755)
    skel = ROOT / 'etc/skel'
    for item in skel.iterdir():
        dst = home / item.name
        if not dst.exists():
            if item.is_dir():
                shutil.copytree(item, dst)
            else:
                shutil.copy2(item, dst)

    # 5. GDM autologin (Wayland)
    gdm = (ROOT / 'etc/gdm3/custom.conf').read_text()
    if 'AutomaticLogin=' not in gdm:
        marker = '[daemon]'
        addition = (
            '\nAutomaticLoginEnable = true\n'
            f'AutomaticLogin = {USER}\n'
            'WaylandEnable = true\n'
        )
        if marker in gdm:
            gdm = gdm.replace(marker, marker + addition, 1)
        else:
            gdm = '[daemon]' + addition + '\n' + gdm
        write('etc/gdm3/custom.conf', gdm, 0o644)
    else:
        print('GDM autologin already configured')

    # 6. serial getty on USB CDC-ACM port with root autologin
    ensure_symlink(
        'etc/systemd/system/getty.target.wants/serial-getty@ttyGS0.service',
        '/usr/lib/systemd/system/serial-getty@.service')
    write(
        'etc/systemd/system/serial-getty@ttyGS0.service.d/autologin.conf',
        '[Service]\n'
        'ExecStart=\n'
        'ExecStart=-/usr/sbin/agetty -a root --noreset --noclear '
        '--issue-file=/etc/issue:/etc/issue.d:/run/issue.d:/usr/lib/issue.d '
        '--keep-baud 115200,57600,38400,9600 - ${TERM}\n',
        0o644)

    # 7. disable cloud-init and snapd/snap mounts for a clean first boot
    (ROOT / 'etc/cloud').mkdir(parents=True, exist_ok=True)
    write('etc/cloud/cloud-init.disabled', '', 0o644)
    sysdir = ROOT / 'etc/systemd/system'
    for wants in sorted(sysdir.glob('*.wants')):
        for entry in list(wants.iterdir()):
            if entry.name.startswith(('snap', 'cloud')):
                entry.unlink()
    # remove generated snap mount units and snapd timer symlinks
    for pat in ('snap-*.mount', 'snapd.*.service', 'snapd.*.socket', 'snapd.*.timer',
                'snap.mesa-*'):
        for entry in sysdir.glob(pat):
            if entry.is_file() or entry.is_symlink():
                entry.unlink()
    # mask snapd units that might be pulled in by dependencies
    for unit in ('snapd.service', 'snapd.socket', 'snapd.seeded.service',
                 'snapd.apparmor.service', 'snapd.autoimport.service',
                 'snapd.core-fixup.service', 'snapd.system-shutdown.service'):
        ensure_symlink(f'etc/systemd/system/{unit}', '/dev/null')
    # avoid 90s wait without network on first boot
    wait = sysdir / 'network-online.target.wants/NetworkManager-wait-online.service'
    if wait.exists() or wait.is_symlink():
        wait.unlink()

    # 8. remove stock Ubuntu kernel from /boot to save space
    for p in (ROOT / 'boot').iterdir():
        if p.is_symlink() or p.is_file():
            p.unlink()
        elif p.is_dir():
            shutil.rmtree(p)

    # 9. deploy firmware needed by mainline odin bringup
    fwdir = ROOT / 'lib/firmware/qcom'
    fwdir.mkdir(parents=True, exist_ok=True)
    src_fw = REPO / 'out/initramfs-bringup/lib/firmware/qcom'
    for name in ('a660_gmu.bin', 'a660_sqe.fw', 'a660_zap.mbn'):
        src = src_fw / name
        if src.exists():
            shutil.copy2(src, fwdir / name)
            os.chmod(fwdir / name, 0o644)
    fts = Path('/Users/zhouzhou/.gemini/antigravity/scratch/unixnu-odin/UniXNU-odin/facts/st_fts_k8.ftb')
    if fts.exists():
        dst = ROOT / 'lib/firmware/st_fts_k8.ftb'
        shutil.copy2(fts, dst)
        os.chmod(dst, 0o644)
        print('deployed st_fts_k8.ftb')

    print('rootfs customized at', ROOT)


if __name__ == '__main__':
    main()
