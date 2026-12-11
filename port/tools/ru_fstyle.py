# Buka's Russian fstyle.sty: font 6 (the frontend's small red and white font, unused by the game, used by the port for its
# group titles) has only the 144 Western glyphs. Font 7 has the same shapes (pixel data identical glyph by glyph) and the
# Cyrillic ones up to 210. Give font 6 font 7's glyphs 144..209 with font 6's own palette: new SPRX entries pointing at the
# same SPRG pixels, PALX entries for them, SPRB font count, FONB font 6 count, PALB sprite count.
# Usage: python3 ru_fstyle.py <Buka's fstyle.sty> <data/ru/fstyle.sty>
import struct, sys
src = open(sys.argv[1], 'rb').read()
head, pos, chunks = src[:6], 6, []
while pos + 8 <= len(src):
    tag, size = src[pos:pos + 4].decode('latin-1'), struct.unpack_from('<I', src, pos + 4)[0]
    chunks.append([tag, bytearray(src[pos + 8:pos + 8 + size])]); pos += 8 + size
assert pos == len(src)
ch = {t: c for t, c in chunks}
sprb = list(struct.unpack_from('<6H', ch['SPRB']))
n = struct.unpack_from('<H', ch['FONB'])[0]
counts = list(struct.unpack_from('<%dH' % n, ch['FONB'], 2))
pb = list(struct.unpack_from('<8H', ch['PALB']))
assert n == 14 and counts[6] == 144 and counts[7] == 210, counts
x, g = ch['SPRX'], ch['SPRG']
def pixels(i):
    off, w, h = struct.unpack_from('<IBB', x, i * 8); page, rest = divmod(off, 65536); oy, ox = divmod(rest, 256)
    return w, h, bytes(b''.join(g[page * 65536 + (oy + r) * 256 + ox: page * 65536 + (oy + r) * 256 + ox + w] for r in range(h)))
fb = lambda f: sum(sprb[:5]) + sum(counts[:f])
assert all(pixels(fb(6) + k) == pixels(fb(7) + k) for k in range(144)), 'fonts 6 and 7 differ in shape'
palx = list(struct.unpack_from('<%dH' % (len(ch['PALX']) // 2), ch['PALX']))
assert pb[1] == len(x) // 8 == sum(sprb)
used = sum(pb)
assert all(v == 0 for v in palx[used + 66:]) or len(palx) - used >= 66
pal6 = palx[pb[0] + fb(6)]
assert all(palx[pb[0] + fb(6) + k] == pal6 for k in range(144))
add = 66
at = fb(6) + 144                       # sprite index where the new glyphs go, before font 7's first
new_sprx = b''.join(bytes(x[(fb(7) + k) * 8:(fb(7) + k) * 8 + 8]) for k in range(144, 210))
ch['SPRX'][at * 8:at * 8] = new_sprx
palx[pb[0] + at:pb[0] + at] = [pal6] * add
assert all(v == 0 for v in palx[-add:]), 'PALX has no room'
palx = palx[:len(palx) - add]
ch['PALX'][:] = struct.pack('<%dH' % len(palx), *palx)
sprb[5] += add; ch['SPRB'][:] = struct.pack('<6H', *sprb)
counts[6] += add; ch['FONB'][2:] = struct.pack('<%dH' % n, *counts)
pb[1] += add; ch['PALB'][:] = struct.pack('<8H', *pb)
out = bytearray(head)
for t, c in chunks:
    out += t.encode('latin-1') + struct.pack('<I', len(c)) + c
open(sys.argv[2], 'wb').write(out)
print('font 6:', 144, '->', counts[6], 'glyphs; sprites', sum(sprb), 'palette', pal6, 'bytes', len(src), '->', len(out))
