#!/usr/bin/env python3
"""unpack_gog.py — extract the DOS game files from GOG's Pirates! Gold macOS installer.

  python3 unpack_gog.py pirates__gold_enUS_1_0_32867.pkg OUTDIR

Chain: .pkg (xar) -> package.pkg/Scripts (gzip cpio) -> game/DATA.DAT (ISO 9660)
       -> PIRATESG.CD/PIRATES.001-006 (multi-volume PKZIP, 1993) -> OUTDIR/PIR/*  (incl. ASOUND.PIR)
Pure Python standard library.

BSD 2-clause licence: third_party/pir2mid/LICENSE.
"""
import sys, os, struct, zlib, gzip, io, xml.etree.ElementTree as ET

def xar_file(path, want):
    f = open(path, 'rb'); magic, hs, ver, tcl, tul, ck = struct.unpack('>4sHHQQI', f.read(28))
    assert magic == b'xar!', 'not a xar/.pkg file'
    f.seek(hs); toc = ET.fromstring(zlib.decompress(f.read(tcl))); heap = hs + tcl
    def walk(node, prefix):
        for fe in node.findall('file'):
            name = prefix + fe.findtext('name')
            if fe.findtext('type') == 'directory':
                r = walk(fe, name + '/')
                if r is not None: return r
            elif name == want:
                d = fe.find('data'); f.seek(heap + int(d.findtext('offset')))
                b = f.read(int(d.findtext('length')))
                return zlib.decompress(b) if 'gzip' in d.find('encoding').get('style') else b
    r = walk(toc.find('toc'), '')
    assert r is not None, want + ' not found in pkg'
    return r

def cpio_file(data, suffix):
    i = 0
    while i < len(data):
        m = data[i:i+6]
        if m == b'070707':                                   # odc
            h = data[i:i+76]; nl = int(h[59:65], 8); fs = int(h[65:76], 8)
            name = data[i+76:i+76+nl-1].decode(); body = i + 76 + nl; nxt = body + fs
        elif m in (b'070701', b'070702'):                     # newc
            h = data[i:i+110]; fs = int(h[54:62], 16); nl = int(h[94:102], 16)
            name = data[i+110:i+110+nl-1].decode(); body = (i + 110 + nl + 3) & ~3; nxt = (body + fs + 3) & ~3
        else: raise ValueError('bad cpio header at %d' % i)
        if name == 'TRAILER!!!': break
        if name.endswith(suffix): return data[body:body+fs]
        i = nxt
    raise FileNotFoundError(suffix)

def iso_files(iso):
    """yield (path, bytes) for every file in an ISO 9660 image"""
    pvd = iso[0x8000:0x8800]; assert pvd[1:6] == b'CD001'
    def walk(lba, size, prefix):
        d = iso[lba*2048: lba*2048 + size]; j = 0
        while j < len(d):
            L = d[j]
            if L == 0: j = (j // 2048 + 1) * 2048; continue
            rec = d[j:j+L]; ext, ln = struct.unpack('<I', rec[2:6])[0], struct.unpack('<I', rec[10:14])[0]
            fl = rec[25]; nl = rec[32]; name = rec[33:33+nl]
            if name not in (b'\x00', b'\x01'):
                nm = name.decode('latin1').split(';')[0]
                if fl & 2: yield from walk(ext, ln, prefix + nm + '/')
                else: yield prefix + nm, iso[ext*2048: ext*2048 + ln]
            j += L
    root = pvd[156:190]
    yield from walk(struct.unpack('<I', root[2:6])[0], struct.unpack('<I', root[10:14])[0], '')

def zip_scan(data):
    """walk local headers of a (spanned, concatenated) PKZIP archive"""
    i = 0
    while True:
        i = data.find(b'PK\x03\x04', i)
        if i < 0: return
        ver, flag, meth, t, dt, crc, cs, us, nl, el = struct.unpack('<HHHHHIIIHH', data[i+4:i+30])
        name = data[i+30:i+30+nl].decode('latin1').replace('\\', '/'); s = i + 30 + nl + el
        try: b = zlib.decompress(data[s:s+cs], -15) if meth == 8 else data[s:s+cs] if meth == 0 else None
        except zlib.error: b = None
        if b is not None and len(b) == us and zlib.crc32(b) & 0xffffffff == crc:
            yield name, b; i = s + cs
        else: i += 4

def main(pkg, out):
    print('reading', pkg)
    scripts = gzip.decompress(xar_file(pkg, 'package.pkg/Scripts'))
    iso = cpio_file(scripts, 'game/DATA.DAT')
    vols = {}
    for p, b in iso_files(iso):
        if p.upper().startswith('PIRATESG.CD/PIRATES.0'): vols[p] = b
    assert vols, 'PIRATES.00x not found on CD image'
    n = 0
    for name, b in zip_scan(b''.join(vols[k] for k in sorted(vols))):
        dst = os.path.join(out, name); os.makedirs(os.path.dirname(dst), exist_ok=True)
        open(dst, 'wb').write(b); n += 1
    print(f'{n} files -> {out}   (music driver: {os.path.join(out, "PIR", "ASOUND.PIR")})')

if __name__ == '__main__':
    if len(sys.argv) != 3: sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
