"""Genera apps/desktop/surge.ico: el logotipo de SURGE (rombo violeta con una onda), varios tamanos.
Con --web CARPETA, los de la pantalla de inicio de un telefono: el mismo logotipo con luz, sobre el fondo del programa."""
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFilter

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

def fade(size, a, b):
    """De un color a otro, de arriba abajo."""
    im = Image.new("RGB", (1, size))
    for y in range(size):
        t = y / (size - 1)
        im.putpixel((0, y), tuple(round(p + (q - p) * t) for p, q in zip(a, b)))
    return im.resize((size, size))

def home(size, part):
    """'part': cuanto ocupa el rombo. El sistema recorta las esquinas (o un circulo), asi que el fondo llega hasta el borde."""
    S = size * 2
    im = fade(S, (0x24, 0x1A, 0x4A), (0x0B, 0x0D, 0x12))
    c, r = S / 2, S * part / 2
    mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(mask).polygon([(c, c - r), (c + r, c), (c, c + r), (c - r, c)], fill=255)
    glow = mask.filter(ImageFilter.GaussianBlur(S * 0.07)).point(lambda v: v * 0.85)
    im = ImageChops.screen(im, Image.composite(Image.new("RGB", (S, S), (0x6A, 0x3D, 0xFF)), Image.new("RGB", (S, S)), glow))
    im.paste(fade(S, (0xB7, 0xA0, 0xFF), (0x5B, 0x34, 0xE8)), (0, 0), mask)
    z = [(c - r * 0.5, c + r * 0.05), (c - r * 0.2, c - r * 0.35), (c + r * 0.05, c + r * 0.35), (c + r * 0.3, c - r * 0.2), (c + r * 0.5, c + r * 0.05)]
    d, w = ImageDraw.Draw(im), r * 0.15
    d.line(z, fill=(255, 255, 255), width=round(w), joint="curve")
    for x, y in (z[0], z[-1]):
        d.ellipse([x - w / 2, y - w / 2, x + w / 2, y + w / 2], fill=(255, 255, 255))
    return im.resize((size, size), Image.LANCZOS)

if len(sys.argv) > 2 and sys.argv[1] == "--web":
    for name, size, part in (("icono-180", 180, 0.72), ("icono-192", 192, 0.72), ("icono-512", 512, 0.72), ("icono-512-recorte", 512, 0.56)):
        home(size, part).save(f"{sys.argv[2]}/{name}.png", optimize=True)
    sys.exit()

out = sys.argv[1] if len(sys.argv) > 1 else "apps/desktop/surge.ico"
sizes = [16, 24, 32, 48, 64, 128, 256]
big = logo(256)
big.save(out, sizes=[(s, s) for s in sizes], append_images=[logo(s) for s in sizes[:-1]])
if len(sys.argv) > 2:
    logo(512).save(sys.argv[2])
print("ok", out)
