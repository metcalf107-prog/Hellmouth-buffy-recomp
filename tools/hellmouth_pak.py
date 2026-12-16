#!/usr/bin/env python3
"""Unpacks the game's .pak files, for making mods (README.md, "Mods").

  python3 tools/hellmouth_pak.py list    <file.pak>                list the resources in a pak
  python3 tools/hellmouth_pak.py extract <file.pak> <out_dir>      unpack every resource, keeping its path
  python3 tools/hellmouth_pak.py extract-iso <disc.iso> <out_dir>  unpack every pak on the disc into one tree

A file written here, changed and put at the same path under mods/<your mod>/ replaces that resource in every pak that
has it (src/game/mods.cpp).

The pak, as read from the USA disc (the engine's TResourceManager::Pak_* functions):
  header: u32 0x00052014, u32 string pool size, ..., then the string pool and a table of u16s
  record: u32 kind, u32 offset of the record, u32 record size, u32 data size, u32 flags, u32 name length, name
          flags 0: u32 part length, part name, u32 0, then the data (the record's last data-size bytes)
          flags 1: the rest of the record is the data
  The records follow one another (next = offset + size) to the end, which is zeros.
A resource's key is its name, and its part name after a backslash when it has one: textures in a .mtx are parts,
as textures\\levels\\sunnydale\\high school\\halls_classrm.mtx\\hsw04. When a pak still has two resources of one key, the
second is key.2, the third key.3 and so on.
"""
import hashlib
import os
import struct
import sys

PAK_VERSION = 0x00052014


def _is_record(d, r):
    if r + 24 > len(d) or struct.unpack_from('<I', d, r + 4)[0] != r:
        return False
    size, data_size, flags, name_len = struct.unpack_from('<4I', d, r + 8)
    return 24 + name_len <= size and r + size <= len(d) and data_size <= size and flags <= 1 and 0 < name_len < 260


def records(d):
    """(key, data, offset) for each resource in pak bytes d, in order"""
    if len(d) < 4 or struct.unpack_from('<I', d, 0)[0] != PAK_VERSION:
        raise ValueError('not a pak')
    r = next((q for q in range(0x1c, len(d) - 24) if _is_record(d, q)), None)
    seen = {}
    while r is not None and _is_record(d, r):
        _, _, size, data_size, flags, name_len = struct.unpack_from('<6I', d, r)
        key = d[r + 24:r + 24 + name_len].decode('latin1').replace('/', '\\')
        if flags == 0:
            part_len = struct.unpack_from('<I', d, r + 24 + name_len)[0]
            if part_len:
                key += '\\' + d[r + 28 + name_len:r + 28 + name_len + part_len].decode('latin1')
            data = d[r + size - data_size:r + size]
        else:
            data = d[r + 24 + name_len:r + size]
        low = key.lower()
        seen[low] = seen.get(low, 0) + 1
        if seen[low] > 1:
            key += f'.{seen[low]}'
        yield key, data, r
        r += size


def safe_path(out, key):
    parts = [p for p in key.split('\\') if p not in ('', '.', '..') and ':' not in p]
    return os.path.join(out, *parts)


def write(out, key, data):
    p = safe_path(out, key)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'wb') as f:
        f.write(data)


def iso_paks(iso):
    """(path, bytes) of each .pak on an Xbox disc image"""
    f = open(iso, 'rb')
    base = None
    for off in (0, 0x18300000, 0x30600000, 0x0FD90000):
        f.seek(off + 0x10000)
        if f.read(20) == b'MICROSOFT*XBOX*MEDIA':
            base = off
            break
    if base is None:
        sys.exit(f'{iso}: not an Xbox disc image')
    f.seek(base + 0x10000 + 20)
    root_sector, root_size = struct.unpack('<II', f.read(8))

    def walk(sector, size, prefix):
        f.seek(base + sector * 2048)
        table = f.read(size)
        stack, seen, found = [0], set(), []
        while stack:
            o = stack.pop()
            if o in seen or o * 4 + 14 > len(table):
                continue
            seen.add(o)
            b = o * 4
            left, right, s, sz, attr, name_len = struct.unpack_from('<HHIIBB', table, b)
            if left == 0xFFFF:
                continue
            name = table[b + 14:b + 14 + name_len].decode('latin1')
            stack += [x for x in (left, right) if x]
            if attr & 0x10:
                found += walk(s, sz, prefix + name + '/')
            elif name.lower().endswith('.pak'):
                found.append((prefix + name, s, sz))
        return found

    for path, s, sz in sorted(walk(root_sector, root_size, '')):
        f.seek(base + s * 2048)
        yield path, f.read(sz)


def extract_iso(iso, out):
    """Every pak into one tree. The levels share most resources, so a key is written once. Where paks hold different
    bytes under one key, the first is written as the key and the others under _variants/<pak>/; a mod's file
    replaces the resource in every pak either way. index.csv lists each key and the paks that have it."""
    first = {}  # key lower -> sha1 of the bytes written
    paks_of = {}
    variants = 0
    for path, d in iso_paks(iso):
        pak = os.path.splitext(os.path.basename(path))[0]
        new = 0
        for key, data, _ in records(d):
            low = key.lower()
            h = hashlib.sha1(data).digest()
            if low not in first:
                first[low] = h
                write(out, key, data)
                new += 1
            elif first[low] != h:
                write(os.path.join(out, '_variants', pak), key, data)
                variants += 1
            paks_of.setdefault(low, (key, set()))[1].add(pak)
        print(f'{path}: {new} new', flush=True)
    with open(os.path.join(out, 'index.csv'), 'w', encoding='utf-8') as f:
        f.write('resource,paks\n')
        for low in sorted(paks_of):
            key, paks = paks_of[low]
            f.write(f'"{key}","{" ".join(sorted(paks))}"\n')
    print(f'{len(first)} resources, {variants} variants in _variants')


def main(a):
    if len(a) == 2 and a[0] == 'list':
        for key, data, off in records(open(a[1], 'rb').read()):
            print(f'{off:10x} {len(data):10d}  {key}')
    elif len(a) == 3 and a[0] == 'extract':
        n = 0
        for key, data, _ in records(open(a[1], 'rb').read()):
            write(a[2], key, data)
            n += 1
        print(n, 'resources')
    elif len(a) == 3 and a[0] == 'extract-iso':
        extract_iso(a[1], a[2])
    else:
        print(__doc__)
        sys.exit(2)


if __name__ == '__main__':
    main(sys.argv[1:])
