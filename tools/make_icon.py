"""Genera apps/desktop/surge.ico: el logotipo de SURGE (rombo violeta con una onda), varios tamanos."""
import sys
from PIL import Image, ImageDraw

def logo(size):
    k = 4  # sobremuestreo para suavizar bordes
    S = size * k
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    c, r = S / 2, S * 0.48
    d.polygon([(c, c - r), (c + r, c), (c, c + r), (c - r, c)], fill=(0x89, 0x65, 0xFF, 255))
    z = [(c - r * 0.5, c + r * 0.05), (c - r * 0.2, c - r * 0.35), (c + r * 0.05, c + r * 0.35),
         (c + r * 0.3, c - r * 0.2), (c + r * 0.5, c + r * 0.05)]
    d.line(z, fill=(0xF3, 0xF5, 0xFA, 255), width=max(2, int(S * 0.075)), joint="curve")
    return im.resize((size, size), Image.LANCZOS)

out = sys.argv[1] if len(sys.argv) > 1 else "apps/desktop/surge.ico"
sizes = [16, 24, 32, 48, 64, 128, 256]
big = logo(256)
big.save(out, sizes=[(s, s) for s in sizes], append_images=[logo(s) for s in sizes[:-1]])
if len(sys.argv) > 2:
    logo(512).save(sys.argv[2])
print("ok", out)
