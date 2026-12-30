# genera kof_glyphs.bin: glifos en gris 0..64 (como GGO_GRAY8_BITMAP de GDI) con Liberation Sans Bold
import struct, sys
from PIL import Image, ImageDraw, ImageFont
FONT = '/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf'
HEIGHTS = [16, 20, 24, 32, 40, 48, 64]
chars = list(range(0x20, 0x7f)) + list(range(0xa0, 0x180)) + list(range(0x2010, 0x2028)) + list(range(0x2030, 0x203b)) + [0x20ac, 0x2122, 0x2190, 0x2191, 0x2192, 0x2193]
out = [b'KFNT', struct.pack('<I', len(HEIGHTS))]
blobs = []
for H in HEIGHTS:
    em = H * 2048 / (1854 + 434)
    f = ImageFont.truetype(FONT, size=round(em))
    asc = round(1854 / 2048 * round(em)); desc = H - asc
    glyphs = []; data = bytearray()
    for c in chars:
        ch = chr(c)
        try:
            if f.getmask(ch).size == (0, 0) and c != 0x20 and c != 0xa0: continue
        except Exception: continue
        adv = round(f.getlength(ch))
        l, t, r, b = f.getbbox(ch, anchor='ls')
        if r <= l or b <= t:
            bw, bh, ox, oy, pix = 1, 1, 0, 0, b'\0\0\0\0'
        else:
            bw, bh = r - l, b - t
            im = Image.new('L', (bw, bh), 0)
            ImageDraw.Draw(im).text((-l, -t), ch, font=f, fill=255, anchor='ls')
            stride = (bw + 3) & ~3
            px = im.tobytes(); pix = bytearray()
            for y in range(bh):
                row = bytes((v * 64 + 127) // 255 for v in px[y * bw:(y + 1) * bw])
                pix += row + b'\0' * (stride - bw)
            ox, oy = l, -t
        glyphs.append((c, ox, oy, bw, bh, adv, len(data))); data += pix
    hdr = struct.pack('<IIII', H, asc, desc, len(glyphs))
    tab = b''.join(struct.pack('<HhhHHhI', *g) for g in glyphs)
    blobs.append(hdr + tab + struct.pack('<I', len(data)) + bytes(data))
    print(H, asc, desc, len(glyphs), len(data), file=sys.stderr)
open(sys.argv[1], 'wb').write(b''.join(out) + b''.join(blobs))
