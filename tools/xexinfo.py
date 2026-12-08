"""Print the basics of an Xbox 360 XEX2 header."""
import struct, sys
d = open(sys.argv[1], 'rb').read()
magic, mflags, pe_off, _, sec_off, nhdr = struct.unpack_from('>4sIIIII', d, 0)
print('magic', magic, 'module_flags %08X' % mflags, 'pe_offset %X' % pe_off, 'sec_info %X' % sec_off, 'headers', nhdr)
hdrs = {}
for i in range(nhdr):
    k, v = struct.unpack_from('>II', d, 24 + i * 8)
    hdrs[k] = v
    print('  key %08X -> %08X' % (k, v))
def u32(o): return struct.unpack_from('>I', d, o)[0]
if 0x00040006 in hdrs:
    o = hdrs[0x00040006]
    mid, ver, base, tid, plat, ev, dn, dc = struct.unpack_from('>IIIIBBBB', d, o)
    print('title id %08X media %08X version %08X base %08X disc %d/%d' % (tid, mid, ver, base, dn, dc))
print('entry %08X' % hdrs.get(0x00010100, 0), 'image base %08X' % hdrs.get(0x00010201, 0))
if 0x000003FF in hdrs:
    o = hdrs[0x000003FF]; size = u32(o); enc, comp = struct.unpack_from('>HH', d, o + 4)
    print('file format: encryption', enc, '(0 none,1 normal) compression', comp, '(1 basic,2 normal/LZX,3 delta)')
print('load address %08X image size %08X' % (u32(sec_off + 0x110), u32(sec_off + 4)))
print('image flags %08X' % u32(sec_off + 0x10C))
if 0x000103FF in hdrs:
    o = hdrs[0x000103FF]; size, strsz, nlib = struct.unpack_from('>III', d, o)
    names = d[o + 12:o + 12 + strsz].split(b'\0')
    print('import libs:', [n.decode() for n in names if n])
if 0x000200FF in hdrs:
    o = hdrs[0x000200FF]; size = u32(o)
    for i in range((size - 4) // 16):
        name = d[o + 4 + i * 16:o + 12 + i * 16].rstrip(b'\0').decode()
        v = u32(o + 12 + i * 16)
        print('  static lib %-8s %d.%d.%d.%d' % (name, v >> 28, (v >> 24) & 15, (v >> 8) & 0xFFFF, v & 0xFF))
for k, n in ((0x000183FF, 'bound path'), (0x000080FF, 'original pe name')):
    if k in hdrs:
        o = hdrs[k]; size = u32(o); print(n, d[o + 4:o + size].rstrip(b'\0'))
