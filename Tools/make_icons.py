"""Draw the build-menu icons of Street Rail (Python 3 + Pillow).

One icon per variant: single or double track, light or dark tone. A span of the modern viaduct seen from slightly
above: the box girder grows deeper over the Y pier, glass parapets, a lamp post and the tracks on the deck.
Plus one icon per junction (type, width and tone) seen from above, and a white category icon.
Run it from any folder:
    python Tools/make_icons.py
"""

import math
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import junctions  # noqa: E402

ART = Path(__file__).resolve().parents[1] / "Art"
SUPER = 4                      # disegno a 512 px, poi riduzione a 128 px
SIZE = 128 * SUPER
MARGIN = 5 * SUPER

ELEVATION = math.radians(22)   # vista poco sopra l'orizzonte: si vedono il cassone e i binari
AZIMUTH = math.radians(28)     # quasi di fianco: il viadotto attraversa l'icona
VIEW = (math.cos(ELEVATION) * math.sin(AZIMUTH), math.cos(ELEVATION) * math.cos(AZIMUTH), math.sin(ELEVATION))
LIGHT = (-0.35, 0.55, 0.76)

TONES = {
    "Light": {"structure": (186, 182, 174), "footing": (160, 157, 150), "trim": (50, 54, 60)},
    "Dark": {"structure": (64, 65, 68), "footing": (84, 85, 88), "trim": (196, 199, 204)},
}
GLASS = (176, 208, 224, 120)
SLEEPERS = (92, 86, 80)
RAILS = (214, 218, 224)
LAMP = (255, 226, 160)

LENGTH = 32.0                  # metri di viadotto nell'icona
PIER_HEIGHT = 17.0             # dall'estradosso al terreno


def normalize(v):
    length = math.sqrt(sum(c * c for c in v)) or 1.0
    return tuple(c / length for c in v)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


class Scene:
    """Facce 3D (x lungo il viadotto, y di traverso verso chi guarda, z in alto) disegnate a strati."""

    def __init__(self):
        self.layers = []

    def layer(self):
        self.layers.append([])
        return self.layers[-1]

    @staticmethod
    def prism_x(faces, profile_a, profile_b, xa, xb, color):
        """Profilo (y, z) antiorario in xa che diventa profile_b in xb."""
        n = len(profile_a)
        for i in range(n):
            j = (i + 1) % n
            faces.append(([(xa, *profile_a[i]), (xa, *profile_a[j]), (xb, *profile_b[j]), (xb, *profile_b[i])], color))
        faces.append(([(xa, *p) for p in reversed(profile_a)], color))
        faces.append(([(xb, *p) for p in profile_b], color))

    @staticmethod
    def loft_z(faces, lower, upper, color):
        """Due anelli orizzontali antiorari visti dall'alto."""
        n = len(lower)
        for i in range(n):
            j = (i + 1) % n
            faces.append(([lower[i], lower[j], upper[j], upper[i]], color))
        faces.append((list(reversed(lower)), color))
        faces.append((list(upper), color))

    @staticmethod
    def block(faces, x0, x1, y0, y1, z0, z1, color):
        ring = lambda z: [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)]
        Scene.loft_z(faces, ring(z0), ring(z1), color)

    def render(self, size=128, glow=None):
        points = [p for faces in self.layers for polygon, _ in faces for p in polygon]
        u = lambda p: p[0] * math.cos(AZIMUTH) - p[1] * math.sin(AZIMUTH)
        v = lambda p: (p[0] * math.sin(AZIMUTH) + p[1] * math.cos(AZIMUTH)) * math.sin(ELEVATION) - p[2] * math.cos(ELEVATION)
        us, vs = [u(p) for p in points], [v(p) for p in points]
        scale = (SIZE - 2 * MARGIN) / max(max(us) - min(us), max(vs) - min(vs))
        ox = SIZE / 2 - (max(us) + min(us)) / 2 * scale
        oy = SIZE / 2 - (max(vs) + min(vs)) / 2 * scale
        project = lambda p: (ox + u(p) * scale, oy + v(p) * scale)

        image = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
        for faces in self.layers:
            visible = []
            for polygon, color in faces:
                normal = normalize(cross(tuple(b - a for a, b in zip(polygon[0], polygon[1])),
                                         tuple(b - a for a, b in zip(polygon[1], polygon[2]))))
                if dot(normal, VIEW) <= 1e-4:
                    continue
                centre = tuple(sum(c) / len(polygon) for c in zip(*polygon))
                light = 0.5 + 0.5 * max(0.0, dot(normal, normalize(LIGHT)))
                shaded = tuple(max(0, min(255, round(c * light))) for c in color[:3])
                visible.append((dot(centre, VIEW), [project(p) for p in polygon], shaded + (color[3] if len(color) > 3 else 255,)))
            for _, polygon, fill in sorted(visible, key=lambda item: item[0]):
                if fill[3] == 255:
                    ImageDraw.Draw(image).polygon(polygon, fill=fill)
                else:
                    overlay = Image.new("RGBA", image.size, (0, 0, 0, 0))
                    ImageDraw.Draw(overlay).polygon(polygon, fill=fill)
                    image = Image.alpha_composite(image, overlay)
        if glow:
            draw = ImageDraw.Draw(image)
            for p in glow:
                cx, cy = project(p)
                r = 0.55 * scale
                draw.ellipse((cx - r, cy - r * 0.5, cx + r, cy + r * 0.5), fill=LAMP + (255,))
        return image.resize((size, size), Image.Resampling.LANCZOS)


def depth_at(x):
    """Altezza dell'impalcato: 4,4 m sul pilone (x = 0), 2 m a metà campata (20 m)."""
    return 2.0 + 2.4 * max(0.0, 1.0 - abs(x) / 20.0) ** 2.6


def viaduct(width, tone, single_colour=None):
    colours = dict(TONES[tone])
    if single_colour:
        colours = {key: single_colour for key in colours}
    h = width / 2
    wing = 0.30 * width + 0.4 + 0.6
    bottom = (0.30 * width + 0.4) * 0.62
    scene = Scene()
    half = LENGTH / 2
    ground = -PIER_HEIGHT

    # Pilone a Y sotto il cassone, con plinto.
    pier = scene.layer()
    top = -depth_at(0.0) + 0.3
    split = top - min(11.0, 0.36 * (top - ground))
    across = bottom * 0.85
    oct_ring = lambda cx, hx, hy, z, c: [(cx + x, y, z) for x, y in (
        (hx, hy - c), (hx - c, hy), (-hx + c, hy), (-hx, hy - c),
        (-hx, -hy + c), (-hx + c, -hy), (hx - c, -hy), (hx, -hy + c))]
    Scene.block(pier, -3.2, 3.2, -across - 1.4, across + 1.4, ground - 0.5, ground + 0.6, colours["footing"])
    Scene.loft_z(pier, oct_ring(0, 2.1, across + 0.25, ground, 0.6), oct_ring(0, 1.35, across, split, 0.5),
                 colours["structure"])
    for side in (-1, 1):
        arm_top = -depth_at(6.5) + 0.3
        Scene.loft_z(pier, oct_ring(side * 0.55, 0.8, across, split, 0.35),
                     oct_ring(side * 6.5, 0.95, across, arm_top, 0.35), colours["structure"])

    # Cassone ad altezza variabile, a tratti di 1 m.
    box = scene.layer()
    steps = 32
    for i in range(steps):
        xa = -half + LENGTH * i / steps
        xb = -half + LENGTH * (i + 1) / steps
        profile = lambda x: [(wing, -0.62), (-wing, -0.62), (-bottom, -depth_at(x)), (bottom, -depth_at(x))]
        Scene.prism_x(box, profile(xa), profile(xb), xa, xb, colours["structure"])

    # Soletta con sbalzi e fascia di bordo.
    slab = scene.layer()
    profile = [(h, 0.0), (-h, 0.0), (-h, -0.30), (-wing, -0.62), (wing, -0.62), (h, -0.30)]
    Scene.prism_x(slab, profile, profile, -half, half, colours["structure"])
    for side in (-1, 1):
        y0, y1 = sorted((side * h, side * (h + 0.06)))
        Scene.block(slab, -half, half, y0, y1, -0.33, 0.18, colours["trim"])

    # Sulla soletta: parapetto dietro, binari, lampione, parapetto davanti.
    def parapet(faces, side):
        y0, y1 = sorted((side * (h - 0.32), side * h))
        Scene.block(faces, -half, half, y0, y1, 0.0, 0.18, colours["structure"])
        g0, g1 = sorted((side * (h - 0.17), side * (h - 0.13)))
        Scene.block(faces, -half, half, g0, g1, 0.18, 1.05, GLASS)
        r0, r1 = sorted((side * (h - 0.24), side * (h - 0.06)))
        Scene.block(faces, -half, half, r0, r1, 1.05, 1.17, colours["trim"])

    parapet(scene.layer(), -1)
    lamp = scene.layer()
    lamp_x = -6.0
    Scene.block(lamp, lamp_x - 0.12, lamp_x + 0.12, -h + 0.03, -h + 0.27, 0.18, 6.6, colours["trim"])
    Scene.block(lamp, lamp_x - 0.1, lamp_x + 0.1, -h + 0.15, -h + 1.9, 6.45, 6.6, colours["trim"])
    Scene.block(lamp, lamp_x - 0.22, lamp_x + 0.22, -h + 1.2, -h + 2.0, 6.32, 6.45, colours["trim"])
    tracks = [0.0] if width < 15 else [-4.5, 4.5]
    for axis in tracks:
        bed = scene.layer()
        Scene.block(bed, -half, half, axis - 1.3, axis + 1.3, 0.0, 0.16, SLEEPERS)
        for rail in (-0.75, 0.75):
            Scene.block(bed, -half, half, axis + rail - 0.16, axis + rail + 0.16, 0.16, 0.5,
                        single_colour or RAILS)
    parapet(scene.layer(), 1)
    return scene, None if single_colour else [(lamp_x, -h + 1.6, 6.3)]


# --------------------------------------------------------------------------------------------- incroci

JUNCTION_ELEVATION = math.radians(58)   # vista dall'alto, un po' inclinata: si vedono soletta e parapetti


def junction_icon(j, tone):
    """L'incrocio visto dall'alto (+Y del gioco verso chi guarda): soletta, binari, parapetti, lampioni accesi."""
    colours = TONES[tone]
    outline = j.outline()
    lamps = junctions.lamps(j)
    sin_e, cos_e = math.sin(JUNCTION_ELEVATION), math.cos(JUNCTION_ELEVATION)
    raw = lambda p: (p[0], p[1] * sin_e - p[2] * cos_e)
    corners = [raw((x, y, z)) for x, y in outline for z in (1.2, -1.6)] + [raw((x, y, 6.6)) for x, y, _, _ in lamps]
    us, vs = [c[0] for c in corners], [c[1] for c in corners]
    scale = (SIZE - 2 * MARGIN) / max(max(us) - min(us), max(vs) - min(vs))
    ox = SIZE / 2 - (max(us) + min(us)) / 2 * scale
    oy = SIZE / 2 - (max(vs) + min(vs)) / 2 * scale
    project = lambda x, y, z: (ox + x * scale, oy + (y * sin_e - z * cos_e) * scale)

    image = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    shade = lambda colour, k: tuple(max(0, min(255, round(c * k))) for c in colour[:3])
    # Bordo della soletta e cassone (solo i lati verso chi guarda), poi il piano.
    for a, b in zip(outline, outline[1:] + outline[:1]):
        if b[0] - a[0] > 1e-6:      # normale esterna verso +Y del gioco, cioè verso chi guarda
            draw.polygon([project(a[0], a[1], 0), project(b[0], b[1], 0), project(b[0], b[1], -1.6),
                          project(a[0], a[1], -1.6)], fill=shade(colours["structure"], 0.62))
            draw.polygon([project(a[0], a[1], 0.18), project(b[0], b[1], 0.18), project(b[0], b[1], -0.33),
                          project(a[0], a[1], -0.33)], fill=colours["trim"])
    draw.polygon([project(x, y, 0) for x, y in outline], fill=colours["structure"])
    # Linee gialle del camminamento.
    for chain in j.chains:
        miters, _ = junctions.miter_normals(chain)
        line = [project(v[0] + m[0] * 1.0, v[1] + m[1] * 1.0, 0) for v, m in zip(chain, miters)]
        draw.line(line, fill=(214, 160, 40), width=max(1, round(0.14 * scale)))
    # Binari: massicciata, poi le rotaie.
    for track in j.tracks:
        stations = track.path.stations(track.s0, track.s1, step=1.0)
        left = [track.path.offset(s, -1.3) for s in stations]
        right = [track.path.offset(s, 1.3) for s in stations]
        draw.polygon([project(x, y, 0.1) for x, y in left + right[::-1]], fill=SLEEPERS)
    for track in j.tracks:
        stations = track.path.stations(track.s0, track.s1, step=1.0)
        for rail in (-0.75, 0.75):
            draw.line([project(*track.path.offset(s, rail), 0.3) for s in stations], fill=RAILS,
                      width=max(2, round(0.28 * scale)))
    # Parapetti in vetro con corrimano.
    overlay = Image.new("RGBA", image.size, (0, 0, 0, 0))
    glass = ImageDraw.Draw(overlay)
    for chain in j.chains:
        for a, b in zip(chain, chain[1:]):
            glass.polygon([project(a[0], a[1], 0.18), project(b[0], b[1], 0.18), project(b[0], b[1], 1.05),
                           project(a[0], a[1], 1.05)], fill=GLASS)
    image = Image.alpha_composite(image, overlay)
    draw = ImageDraw.Draw(image)
    for chain in j.chains:
        draw.line([project(x, y, 1.1) for x, y in chain], fill=colours["trim"], width=max(2, round(0.2 * scale)))
    # Lampioni accesi.
    for x, y, z, yaw in lamps:
        head = (x + math.sin(math.radians(yaw)) * 1.45, y - math.cos(math.radians(yaw)) * 1.45)
        draw.line([project(x, y, 0.2), project(x, y, 6.45), project(head[0], head[1], 6.45)],
                  fill=colours["trim"], width=max(2, round(0.18 * scale)))
        cx, cy = project(head[0], head[1], 6.3)
        r = 0.7 * scale
        draw.ellipse((cx - r, cy - r * 0.6, cx + r, cy + r * 0.6), fill=LAMP + (255,))
    return image.resize((128, 128), Image.Resampling.LANCZOS)


def junction_variants():
    """(nome dell'icona, incrocio, tono) per i 20 incroci."""
    out = []
    for j in junctions.all_junctions():
        for tone in ("Light", "Dark"):
            out.append((f"J{j.kind}{'Single' if j.single else 'Double'}{tone}", j, tone))
    return out


def category_icon():
    scene, _ = viaduct(12.0, "Light", single_colour=(255, 255, 255))
    image = scene.render()
    # Bianco con trasparenza dalla luce delle facce: si leggono i volumi come nelle icone del gioco.
    shaded = Image.eval(image.convert("RGB").convert("L"), lambda value: round(90 + 165 * value / 255))
    alpha = ImageChops.multiply(image.getchannel("A"), shaded)
    white = Image.new("RGBA", image.size, (255, 255, 255, 0))
    white.putalpha(alpha)
    white.save(ART / "I_StreetRail_Category.png")


VARIANTS = (
    ("SingleLight", 12.0, "Light"),
    ("SingleDark", 12.0, "Dark"),
    ("DoubleLight", 20.0, "Light"),
    ("DoubleDark", 20.0, "Dark"),
)


def main():
    ART.mkdir(exist_ok=True)
    for name, width, tone in VARIANTS:
        scene, glow = viaduct(width, tone)
        scene.render(glow=glow).save(ART / f"I_StreetRail_{name}.png")
    variants = junction_variants()
    for name, j, tone in variants:
        junction_icon(j, tone).save(ART / f"I_StreetRail_{name}.png")
    category_icon()
    print(f"{len(VARIANTS) + len(variants) + 1} icone scritte in {ART}")


if __name__ == "__main__":
    main()
