"""Export the Street Rail meshes, metadata and concrete textures with Blender 5.2.

Run it in Blender:  blender --background --python Tools/export_meshes.py
It writes the FBX meshes (with UCX collision hulls), the concrete textures, Pieces.json (bounds, hull counts,
material slots) and Junctions.json (ports, tracks, signals, piers, lamps of the junctions, from junctions.py) into
Art/, which Tools/import_into_unreal.py reads.

All geometry is written in Unreal's axes (X forward, Y right, Z up) and in metres; create_mesh() mirrors Y for
Blender. Faces are counter-clockwise seen from outside, read as a right-handed system.

Style "moderno": slab with cantilevered wings, glass parapet with handrail, LED strip under the edge,
walkway duct on both sides; a box girder underneath (its depth comes from the spline mesh scale), Y piers.
Junctions: one flat deck mesh and one box mesh per type and width, the same edge details along their outline.
"""

import json
import math
import struct
import sys
import zlib
from pathlib import Path

import bpy
import numpy

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import junctions  # noqa: E402  (geometria degli incroci, Python puro)


ROOT = Path(__file__).resolve().parents[1]
DEST = ROOT / "Art"
PREFIX = "StreetRail"

SLOTS = ("Structure", "Trim", "Glass", "Led", "Duct", "Paint")
COLORS = {
    "Structure": (0.66, 0.66, 0.64, 1),
    "Trim": (0.10, 0.11, 0.12, 1),
    "Glass": (0.60, 0.72, 0.78, 1),
    "Led": (1.0, 0.92, 0.75, 1),
    "Duct": (0.30, 0.30, 0.29, 1),
    "Paint": (0.85, 0.66, 0.10, 1),
}

DECK_LENGTH = 16.0      # pezzo di soletta (SectionLength nel C++)
BOX_LENGTH = 8.0        # pezzo di cassone (BoxPieceLength)
STEP = 1.0              # suddivisione lungo X: la mesh si piega sulla curva della spline
HULL_STEP = 4.0         # gusci di collisione lunghi 4 m: sulla curva più stretta si scostano di pochi cm
SLAB_DEPTH = 0.62       # spessore di soletta e sbalzi al centro (SlabDepth); il cassone parte da qui


def box_top_half(width):
    """Mezza larghezza del cassone in alto (attacco alla soletta) e in basso."""
    top = 0.30 * width + 0.4
    return top + 0.6, top * 0.62


class Piece:
    def __init__(self):
        self.vertices = []
        self.faces = []
        self.slots = []
        self.hulls = []          # ogni guscio: (vertici, facce)

    def face(self, points, slot):
        start = len(self.vertices)
        self.vertices.extend(points)
        self.faces.append(tuple(range(start, len(self.vertices))))
        self.slots.append(slot)

    def sweep(self, profile, slot, x0, x1, step=STEP, caps=True):
        """Profilo (y, z) antiorario spinto lungo X da x0 a x1, con un anello ogni `step` metri."""
        count = max(1, round((x1 - x0) / step))
        stations = [x0 + (x1 - x0) * i / count for i in range(count + 1)]
        n = len(profile)
        for a, b in zip(stations, stations[1:]):
            for i in range(n):
                (y0, z0), (y1, z1) = profile[i], profile[(i + 1) % n]
                self.face([(a, y0, z0), (a, y1, z1), (b, y1, z1), (b, y0, z0)], slot)
        if caps:
            self.face([(x0, y, z) for y, z in reversed(profile)], slot)
            self.face([(x1, y, z) for y, z in profile], slot)

    def hull_sweep(self, profile, x0, x1):
        """Gusci convessi del profilo (convesso), uno ogni HULL_STEP metri."""
        count = max(1, round((x1 - x0) / HULL_STEP))
        n = len(profile)
        for i in range(count):
            a = x0 + (x1 - x0) * i / count
            b = x0 + (x1 - x0) * (i + 1) / count
            vertices = [(a, y, z) for y, z in profile] + [(b, y, z) for y, z in profile]
            faces = [tuple(reversed(range(n))), tuple(range(n, 2 * n))]
            faces += [(j, (j + 1) % n, n + (j + 1) % n, n + j) for j in range(n)]
            self.hulls.append((vertices, faces))

    def loft(self, rings, slot, hull=False):
        """Anelli orizzontali (stesso numero di punti, antiorari visti dall'alto) uniti dal basso verso l'alto."""
        n = len(rings[0])
        for lower, upper in zip(rings, rings[1:]):
            for i in range(n):
                j = (i + 1) % n
                self.face([lower[i], lower[j], upper[j], upper[i]], slot)
        self.face(list(reversed(rings[0])), slot)
        self.face(list(rings[-1]), slot)
        if hull:
            points = [p for ring in rings for p in ring]
            faces = [tuple(reversed(range(n))), tuple(range(n * (len(rings) - 1), n * len(rings)))]
            for r in range(len(rings) - 1):
                faces += [(r * n + i, r * n + (i + 1) % n, (r + 1) * n + (i + 1) % n, (r + 1) * n + i)
                          for i in range(n)]
            self.hulls.append((points, faces))

    def rings(self, rings, slot, caps=True):
        """Anelli 3D con lo stesso numero di punti (profilo antiorario nel piano destra-su), uniti in ordine."""
        n = len(rings[0])
        for lower, upper in zip(rings, rings[1:]):
            for i in range(n):
                j = (i + 1) % n
                self.face([lower[i], lower[j], upper[j], upper[i]], slot)
        if caps:
            self.face(list(reversed(rings[0])), slot)
            self.face(list(rings[-1]), slot)

    def hull_rings(self, rings):
        """Un guscio convesso dai punti di alcuni anelli (Unreal ne prende l'inviluppo convesso)."""
        n = len(rings[0])
        points = [p for ring in rings for p in ring]
        faces = [tuple(reversed(range(n))), tuple(range(n * (len(rings) - 1), n * len(rings)))]
        for r in range(len(rings) - 1):
            faces += [(r * n + i, r * n + (i + 1) % n, (r + 1) * n + (i + 1) % n, (r + 1) * n + i) for i in range(n)]
        self.hulls.append((points, faces))

    def block(self, x0, x1, y0, y1, z0, z1, slot, hull=False):
        ring = lambda z: [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)]
        self.loft([ring(z0), ring(z1)], slot, hull)


def rect(y0, y1, z0, z1):
    return [(y1, z1), (y0, z1), (y0, z0), (y1, z0)]


def mirror(profile):
    """Lo stesso profilo sul lato sinistro (Y negativa), sempre antiorario."""
    return [(-y, z) for y, z in reversed(profile)]


def octagon(half_x, half_y, chamfer, z):
    c = min(chamfer, half_x * 0.45, half_y * 0.45)
    points = [(half_x, half_y - c), (half_x - c, half_y), (-half_x + c, half_y), (-half_x, half_y - c),
              (-half_x, -half_y + c), (-half_x + c, -half_y), (half_x - c, -half_y), (half_x, -half_y + c)]
    return [(x, y, z) for x, y in points]


# --------------------------------------------------------------------------------------------- pezzi

def make_deck(width):
    h = width / 2
    wing, _ = box_top_half(width)
    deck = Piece()
    slab = [(h, 0.0), (-h, 0.0), (-h, -0.30), (-wing, -SLAB_DEPTH), (wing, -SLAB_DEPTH), (h, -0.30)]
    deck.sweep(slab, "Structure", 0.0, DECK_LENGTH)
    for side in (1, -1):
        def place(profile):
            return profile if side > 0 else mirror(profile)
        deck.sweep(place(rect(h, h + 0.03, -0.33, 0.18)), "Trim", 0.0, DECK_LENGTH)          # fascia di bordo
        deck.sweep(place(rect(h - 0.32, h, 0.0, 0.18)), "Structure", 0.0, DECK_LENGTH)      # cordolo
        deck.sweep(place(rect(h - 0.17, h - 0.14, 0.18, 1.02)), "Glass", 0.0, DECK_LENGTH)   # parapetto in vetro
        deck.sweep(place(rect(h - 0.22, h - 0.09, 1.02, 1.10)), "Trim", 0.0, DECK_LENGTH)    # corrimano
        deck.sweep(place(rect(h - 0.28, h - 0.12, -0.37, -0.32)), "Led", 0.0, DECK_LENGTH)   # striscia LED
        deck.sweep(place(rect(h - 0.80, h - 0.35, 0.0, 0.30)), "Duct", 0.0, DECK_LENGTH)     # canalina e camminamento
        deck.sweep(place(rect(h - 1.08, h - 0.95, 0.0, 0.012)), "Paint", 0.0, DECK_LENGTH)   # linea gialla
    deck.hull_sweep([(h + 0.03, 0.0), (-h - 0.03, 0.0), (-h - 0.03, -0.33), (-wing, -SLAB_DEPTH),
                     (wing, -SLAB_DEPTH), (h + 0.03, -0.33)], 0.0, DECK_LENGTH)
    for side in (1, -1):
        def place(profile):
            return profile if side > 0 else mirror(profile)
        deck.hull_sweep(place(rect(h - 0.32, h + 0.03, 0.0, 1.10)), 0.0, DECK_LENGTH)        # niente cadute
        deck.hull_sweep(place(rect(h - 0.80, h - 0.35, 0.0, 0.30)), 0.0, DECK_LENGTH)
    return deck


def make_box(width):
    """Cassone alto 1 m sotto lo zero: il C++ lo abbassa di 62 cm e lo allunga in verticale."""
    top, bottom = box_top_half(width)
    box = Piece()
    profile = [(top, 0.0), (-top, 0.0), (-bottom, -1.0), (bottom, -1.0)]
    box.sweep(profile, "Structure", 0.0, BOX_LENGTH)
    box.hull_sweep(profile, 0.0, BOX_LENGTH)
    return box


def make_pier_trunk():
    """Tronco unitario (z 0..1 m, base ±1 m): il C++ lo scala a mezza larghezza e altezza del pilone."""
    pier = Piece()
    pier.loft([octagon(1.0, 1.0, 0.30, 0.0), octagon(0.62, 0.82, 0.22, 1.0)], "Structure", hull=True)
    return pier


def make_pier_arm():
    """Braccio unitario della Y (e colonna dei piloni bassi): si allarga un po' verso il cassone."""
    arm = Piece()
    arm.loft([octagon(1.0, 1.0, 0.35, 0.0), octagon(1.19, 1.0, 0.35, 1.0)], "Structure", hull=True)
    return arm


def make_pier_foot():
    foot = Piece()
    square = lambda half, z: [(half, half, z), (-half, half, z), (-half, -half, z), (half, -half, z)]
    foot.loft([square(1.0, -1.0), square(1.0, -0.08), square(0.92, 0.0)], "Structure", hull=True)
    return foot


def make_lamp():
    """Lampione moderno: palo di 6,45 m, braccio verso -Y lungo 1,75 m, testa piatta con LED sotto."""
    lamp = Piece()
    lamp.block(-0.15, 0.15, -0.15, 0.15, 0.0, 0.04, "Trim")
    lamp.loft([octagon(0.07, 0.07, 0.02, 0.0), octagon(0.05, 0.05, 0.015, 6.45)], "Trim", hull=True)
    lamp.block(-0.05, 0.05, -1.75, 0.04, 6.35, 6.45, "Trim")
    lamp.block(-0.14, 0.14, -1.80, -1.10, 6.30, 6.40, "Trim")
    lamp.block(-0.12, 0.12, -1.75, -1.15, 6.285, 6.30, "Led")
    return lamp


# --------------------------------------------------------------------------------------------- incroci

BAND_PROFILES = (           # (d verso l'interno dal bordo, z) come le fasce di make_deck
    ("Trim", (-0.03, 0.0, -0.33, 0.18)),       # fascia di bordo
    ("Structure", (0.0, 0.32, 0.0, 0.18)),     # cordolo
    ("Glass", (0.14, 0.17, 0.18, 1.02)),       # parapetto in vetro
    ("Trim", (0.09, 0.22, 1.02, 1.10)),        # corrimano
    ("Led", (0.12, 0.28, -0.37, -0.32)),       # striscia LED
    ("Duct", (0.35, 0.80, 0.0, 0.30)),         # canalina e camminamento
    ("Paint", (0.95, 1.08, 0.0, 0.012)),       # linea gialla
)
JUNCTION_BOX_BOTTOM = 2.0   # JunctionBoxDepth nel C++
JUNCTION_BOX_HULL = 8.0


def path_ring(path, s, profile):
    (x, y), psi = path.frame(s)
    rx, ry = -math.sin(psi), math.cos(psi)
    return [(x + rx * lateral, y + ry * lateral, z) for lateral, z in profile]


def path_sweep(piece, path, profile, slot, step=STEP):
    piece.rings([path_ring(path, s, profile) for s in path.stations(step=step)], slot)


def path_hulls(piece, path, profile, length):
    count = max(1, math.ceil(path.length / length - 1e-9))
    for i in range(count):
        a, b = path.length * i / count, path.length * (i + 1) / count
        piece.hull_rings([path_ring(path, s, profile) for s in path.stations(a, b, step=length)])


def chain_rings(chain, profile):
    """Anelli del profilo (d, z) in ogni vertice del bordo, raccordati negli spigoli."""
    miters, _ = junctions.miter_normals(chain)
    return [[(v[0] + m[0] * d, v[1] + m[1] * d, z) for d, z in profile] for v, m in zip(chain, miters)]


def chain_pieces(chain, length=HULL_STEP, corner=20.0):
    """Tratti del bordo lunghi al massimo `length` metri, spezzati dove il bordo gira più di `corner` gradi."""
    points = [chain[0]]
    for a, b in zip(chain, chain[1:]):
        count = max(1, math.ceil(junctions.dist(a, b) / length - 1e-9))
        points += [(a[0] + (b[0] - a[0]) * k / count, a[1] + (b[1] - a[1]) * k / count) for k in range(1, count + 1)]
    sharp = set()
    for k in range(1, len(points) - 1):
        a, b, c = points[k - 1], points[k], points[k + 1]
        d1, d2 = (b[0] - a[0], b[1] - a[1]), (c[0] - b[0], c[1] - b[1])
        turn = abs(math.degrees(math.atan2(d1[0] * d2[1] - d1[1] * d2[0], d1[0] * d2[0] + d1[1] * d2[1])))
        if turn > corner:
            sharp.add(k)
    pieces, start, run = [], 0, 0.0
    for k in range(1, len(points)):
        run += junctions.dist(points[k - 1], points[k])
        if k == len(points) - 1 or k in sharp or run + junctions.dist(points[k], points[k + 1]) > length + 1e-6:
            pieces.append((start, k))
            start, run = k, 0.0
    return points, pieces


def make_junction_deck(j):
    """Soletta piana dell'incrocio: piano superiore sul contorno, sottosoletta con sbalzi lungo ogni fascia,
    bordi con parapetto in vetro, LED, canaline e linea gialla come i viadotti."""
    h = j.h
    wing, _ = box_top_half(j.width)
    deck = Piece()
    outline = j.outline()
    deck.face([(x, y, 0.0) for x, y in outline], "Structure")
    for a, b in zip(outline, outline[1:] + outline[:1]):
        deck.face([(a[0], a[1], 0.0), (a[0], a[1], -0.30), (b[0], b[1], -0.30), (b[0], b[1], 0.0)], "Structure")
    underside = [(h, -0.30), (-h, -0.30), (-wing, -SLAB_DEPTH), (wing, -SLAB_DEPTH)]
    for strip in j.strips:
        path_sweep(deck, strip, underside, "Structure")
    for chain in j.chains:
        for slot, (d0, d1, z0, z1) in BAND_PROFILES:
            deck.rings(chain_rings(chain, rect(d0, d1, z0, z1)), slot)
    slab = [(h + 0.03, 0.0), (-h - 0.03, 0.0), (-h - 0.03, -0.33), (-wing, -SLAB_DEPTH), (wing, -SLAB_DEPTH),
            (h + 0.03, -0.33)]
    for strip in j.strips:
        path_hulls(deck, strip, slab, HULL_STEP)
    for chain in j.chains:
        points, pieces = chain_pieces(chain)
        for profile in (rect(-0.03, 0.32, 0.0, 1.10), rect(0.35, 0.80, 0.0, 0.30)):      # niente cadute, canaline
            rings = chain_rings(points, profile)
            for first, last in pieces:
                deck.hull_rings(rings[first:last + 1])
    return deck


def make_junction_box(j):
    """Cassone sotto ogni fascia, dal fondo della soletta a 2 m: come le estremità dei viadotti."""
    wing, _ = box_top_half(j.width)
    bottom = (0.30 * j.width + 0.4) * 0.62
    profile = [(wing, -SLAB_DEPTH), (-wing, -SLAB_DEPTH), (-bottom, -JUNCTION_BOX_BOTTOM), (bottom, -JUNCTION_BOX_BOTTOM)]
    box = Piece()
    for strip in j.strips:
        path_sweep(box, strip, profile, "Structure")
        path_hulls(box, strip, profile, JUNCTION_BOX_HULL)
    return box


# --------------------------------------------------------------------------------------------- texture

def png(path, image):
    """PNG a 8 bit da un array numpy (altezza, larghezza, 3) già in 0..255."""
    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    height, width = image.shape[:2]
    raw = numpy.zeros((height, 1 + width * 3), dtype=numpy.uint8)
    raw[:, 1:] = numpy.clip(numpy.rint(image), 0, 255).astype(numpy.uint8).reshape(height, -1)
    header = struct.pack(">2I5B", width, height, 8, 2, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                     chunk(b"IDAT", zlib.compress(raw.tobytes(), 6)) + chunk(b"IEND", b""))


def periodic_noise(rng, size, slope, low, high):
    """Rumore ripetibile (si chiude sui bordi) con le frequenze tra `low` e `high` cicli per ripetizione."""
    frequencies = numpy.fft.fftfreq(size) * size
    fx, fy = numpy.meshgrid(frequencies, frequencies)
    k = numpy.hypot(fx, fy)
    k[0, 0] = 1.0
    gain = k ** (-slope) * numpy.exp(-(k / high) ** 2) * (1.0 - numpy.exp(-(k / low) ** 2))
    gain[0, 0] = 0.0
    out = numpy.real(numpy.fft.ifft2(numpy.fft.fft2(rng.standard_normal((size, size))) * gain))
    return (out - out.mean()) / out.std()


def periodic_spots(rng, size, count, radius):
    """Macchioline tonde sparse (bolle d'aria, inerti), ripetibili: impulsi casuali sfumati con una gaussiana."""
    impulses = numpy.zeros((size, size))
    ys, xs = rng.integers(0, size, count), rng.integers(0, size, count)
    numpy.add.at(impulses, (ys, xs), rng.uniform(0.6, 1.0, count))
    frequencies = numpy.fft.fftfreq(size)
    fx, fy = numpy.meshgrid(frequencies, frequencies)
    kernel = numpy.exp(-2.0 * (numpy.pi * radius) ** 2 * (fx ** 2 + fy ** 2))
    out = numpy.real(numpy.fft.ifft2(numpy.fft.fft2(impulses) * kernel))
    return out / max(out.max(), 1e-9)


CONCRETE_SIZE = 2048        # 4 m per ripetizione in gioco: circa 5 pixel al centimetro
CONCRETE_TONES = (          # nome, colore medio (sRGB), forza delle macchie
    ("ConcreteLight", (171, 167, 158), 1.0),
    ("ConcreteDark", (58, 58, 60), 0.8),
)


def concrete_textures():
    """Calcestruzzo gettato in opera, ripetibile: macchie larghe, grana, inerti chiari e scuri, bolle d'aria.
    Stessa struttura per le due tinte; una sola normal map con grana e bolle; una texture di variazione larga
    (usata a 23 m) che spezza la ripetizione."""
    size = CONCRETE_SIZE
    rng = numpy.random.default_rng(401)
    blotches = periodic_noise(rng, size, 1.4, 1.5, 40.0)
    clouds = periodic_noise(rng, size, 1.0, 20.0, 260.0)
    grain = periodic_noise(rng, size, 0.2, 300.0, 1400.0)
    light_specks = periodic_spots(rng, size, 30000, 0.7)
    dark_specks = periodic_spots(rng, size, 26000, 0.7)
    small_pores = numpy.clip(periodic_spots(rng, size, 2600, 1.3) * 2.2 - 0.9, 0.0, 1.0)
    large_pores = numpy.clip(periodic_spots(rng, size, 420, 2.6) * 2.0 - 0.8, 0.0, 1.0)
    pores = numpy.maximum(small_pores, large_pores)

    for name, base, strength in CONCRETE_TONES:
        shade = (1.0 + strength * (0.032 * blotches + 0.028 * clouds + 0.040 * grain)
                 + 0.16 * light_specks - 0.14 * dark_specks) * (1.0 - 0.38 * pores)
        image = numpy.stack([shade * channel for channel in base], axis=-1)
        png(DEST / f"T_{PREFIX}_{name}.png", image)

    height = 0.35 * clouds + 0.18 * grain + 0.25 * light_specks - 3.0 * pores + 0.6 * blotches * 0.05
    dx = (numpy.roll(height, -1, axis=1) - numpy.roll(height, 1, axis=1)) * 0.5
    dy = (numpy.roll(height, -1, axis=0) - numpy.roll(height, 1, axis=0)) * 0.5
    bumpiness = 0.55
    normal = numpy.stack([-dx * bumpiness, dy * bumpiness, numpy.ones_like(height)], axis=-1)
    normal /= numpy.linalg.norm(normal, axis=-1, keepdims=True)
    png(DEST / f"T_{PREFIX}_ConcreteNormal.png", (normal * 0.5 + 0.5) * 255.0)

    macro = periodic_noise(numpy.random.default_rng(403), 512, 1.2, 1.0, 12.0)
    # Valori lineari attorno a 0,5 salvati in sRGB: nel materiale (campionatore "Color") tornano lineari.
    macro = numpy.clip(0.5 + 0.18 * macro, 0.02, 0.98) ** (1.0 / 2.2) * 255.0
    png(DEST / f"T_{PREFIX}_ConcreteMacro.png", numpy.stack([macro] * 3, axis=-1))


# --------------------------------------------------------------------------------------------- esportazione

def create_mesh(name, vertices, faces):
    mesh = bpy.data.meshes.new(name)
    # La Y locale di Unreal punta a destra, quella di Blender a sinistra.
    mesh.from_pydata([(x, -y, z) for x, y, z in vertices], [], [tuple(reversed(f)) for f in faces])
    if mesh.validate():
        raise ValueError(f"{name}: invalid mesh topology")
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj.select_set(True)
    return obj


def planar_uv(points):
    """UV proiettate sul piano più vicino alla faccia, 2 m per ripetizione."""
    (ax, ay, az), (bx, by, bz), (cx, cy, cz) = points[0], points[1], points[2]
    ux, uy, uz = bx - ax, by - ay, bz - az
    vx, vy, vz = cx - ax, cy - ay, cz - az
    normal = (abs(uy * vz - uz * vy), abs(uz * vx - ux * vz), abs(ux * vy - uy * vx))
    axis = normal.index(max(normal))
    if axis == 2:
        return [(x / 2, y / 2) for x, y, _ in points]
    if axis == 1:
        return [(x / 2, z / 2) for x, _, z in points]
    return [(y / 2, z / 2) for _, y, z in points]


def export(name, piece):
    """Scrive SM_StreetRail_<name>.fbx con uno slot per superficie usata e i gusci UCX."""
    bpy.ops.object.select_all(action="DESELECT")
    mesh_name = f"SM_{PREFIX}_{name}"
    obj = create_mesh(mesh_name, piece.vertices, piece.faces)
    bpy.context.view_layer.objects.active = obj
    used = [slot for slot in SLOTS if slot in piece.slots]
    for slot in used:
        material = bpy.data.materials.get(slot) or bpy.data.materials.new(slot)
        material.diffuse_color = COLORS[slot]
        obj.data.materials.append(material)
    uv = obj.data.uv_layers.new(name="UVMap")
    for polygon, face, slot in zip(obj.data.polygons, piece.faces, piece.slots):
        polygon.material_index = used.index(slot)
        coords = planar_uv([piece.vertices[i] for i in reversed(face)])
        for loop_index, value in zip(polygon.loop_indices, coords):
            uv.uv[loop_index].vector = value
    for i, (vertices, faces) in enumerate(piece.hulls):
        create_mesh(f"UCX_{mesh_name}_{i:03d}", vertices, faces)
    bpy.ops.export_scene.fbx(
        filepath=str(DEST / f"{mesh_name}.fbx"), use_selection=True,
        object_types={"MESH"}, axis_forward="-Y", axis_up="Z",
        apply_unit_scale=True, mesh_smooth_type="FACE", add_leaf_bones=False,
        use_triangles=True, bake_anim=False,
    )
    for selected in list(bpy.context.selected_objects):
        bpy.data.objects.remove(selected, do_unlink=True)
    return used


def cm(values):
    return [round(v * 100, 3) for v in values]


def build_pieces():
    return [
        ("Deck12", make_deck(12.0)),
        ("Deck20", make_deck(20.0)),
        ("Box12", make_box(12.0)),
        ("Box20", make_box(20.0)),
        ("PierTrunk", make_pier_trunk()),
        ("PierArm", make_pier_arm()),
        ("PierFoot", make_pier_foot()),
        ("Lamp", make_lamp()),
    ] + [piece for j in JUNCTIONS for piece in ((f"{j.mesh_id}Deck", make_junction_deck(j)),
                                                (f"{j.mesh_id}Box", make_junction_box(j)))]


# Un incrocio per tipo e larghezza (i due toni usano le stesse mesh).
JUNCTIONS = junctions.all_junctions()


def main():
    DEST.mkdir(exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.unit_settings.system = "METRIC"
    bpy.context.scene.unit_settings.scale_length = 1.0
    concrete_textures()
    assets = []
    for name, piece in build_pieces():
        extents = list(zip(*piece.vertices))
        materials = export(name, piece)
        assets.append({
            "id": name, "collision_hulls": len(piece.hulls), "materials": materials,
            "bounds": [cm([min(axis) for axis in extents]), cm([max(axis) for axis in extents])],
        })
    (DEST / "Pieces.json").write_text(json.dumps(assets, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    data = [junctions.export_data(j) for j in JUNCTIONS]
    (DEST / "Junctions.json").write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    print(f"Street Rail: {len(assets)} mesh esportate e {len(data)} incroci in {DEST}")


if __name__ == "__main__":
    main()
