"""Geometry of the Street Rail junctions, shared by export_meshes.py (Blender) and make_icons.py (Pillow).

Pure Python, no bpy. Metres, Unreal's axes (X forward, Y right, Z up) read as plain (x, y) numbers: a turn toward +Y
is a "right" turn in the game. Every junction is flat, with the deck top (and the rails) at z = 0.

Each junction gives:
- ports: the ends viaducts attach to, facing outwards (like the ends of a viaduct);
- strips: the axes of the deck bands (main line, branch, stem, corner curves), for the underside and the collision;
- tracks: the game's railway, cut at switches, crossings and 8 m inside every port (the signal joint);
- outline: the deck edge, as chains between the ports (parapets, lamps) closed by the port edges;
- signals: a Path Signal for trains entering and a Block Signal for trains leaving, at the joint 8 m inside each
  port. Double track runs on the right (right-hand traffic), single track both ways;
- piers, lamps, ground samples and clearance boxes.
"""

import math

STUB = 8.0                      # dalla porta al giunto dei segnali
TRACK_STEP = 6.0                # un punto di Hermite ogni 6 m al massimo
SINGLE_LANES = (0.0,)
DOUBLE_LANES = (-4.5, 4.5)      # come i viadotti: binari a 9 m


def heading(psi):
    return math.cos(psi), math.sin(psi)


def right_of(psi):
    """Destra nel gioco (Y): l'asse ruotato di +90°."""
    return -math.sin(psi), math.cos(psi)


def add(p, v, scale=1.0):
    return p[0] + v[0] * scale, p[1] + v[1] * scale


def dist(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


class Path:
    """Tratti dritti e archi da un punto e una direzione (radianti); un arco con angolo positivo gira verso +Y."""

    def __init__(self, x, y, yaw_degrees):
        self.start = (float(x), float(y))
        self.psi0 = math.radians(yaw_degrees)
        self.parts = []             # (lunghezza, curvatura)
        self.length = 0.0

    def line(self, length):
        if length > 1e-6:
            self.parts.append((length, 0.0))
            self.length += length
        return self

    def arc(self, radius, angle_degrees):
        angle = math.radians(angle_degrees)
        length = abs(angle) * radius
        self.parts.append((length, angle / length))
        self.length += length
        return self

    def frame(self, s):
        """Punto e direzione (radianti) alla distanza s."""
        (x, y), psi = self.start, self.psi0
        s = min(max(s, 0.0), self.length)
        for length, curvature in self.parts:
            d = min(s, length)
            if curvature == 0.0:
                x += d * math.cos(psi)
                y += d * math.sin(psi)
            else:
                end = psi + curvature * d
                x += (math.sin(end) - math.sin(psi)) / curvature
                y += (math.cos(psi) - math.cos(end)) / curvature
                psi = end
            s -= d
            if s <= 1e-9:
                break
        return (x, y), psi

    def point(self, s):
        return self.frame(s)[0]

    def offset(self, s, lateral):
        p, psi = self.frame(s)
        return add(p, right_of(psi), lateral)

    def stations(self, s0=0.0, s1=None, step=1.0):
        """Distanze da s0 a s1, con un punto in ogni cambio di tratto e al massimo ogni `step` metri."""
        s1 = self.length if s1 is None else s1
        marks = [s0, s1]
        acc = 0.0
        for length, curvature in self.parts:
            acc += length
            if s0 < acc < s1:
                marks.append(acc)
        marks = sorted(set(round(m, 9) for m in marks))
        out = []
        for a, b in zip(marks, marks[1:]):
            straight = self.is_straight_between(a, b)
            count = 1 if straight else max(1, math.ceil((b - a) / step))
            out.extend(a + (b - a) * i / count for i in range(count))
        out.append(marks[-1])
        return out

    def is_straight_between(self, a, b):
        acc = 0.0
        for length, curvature in self.parts:
            if acc - 1e-9 <= a and b <= acc + length + 1e-9:
                return curvature == 0.0
            acc += length
        return False

    def min_radius(self):
        curved = [abs(1.0 / c) for _, c in self.parts if c != 0.0]
        return min(curved) if curved else math.inf

    def mirrored(self):
        other = Path(self.start[0], -self.start[1], -math.degrees(self.psi0))
        other.parts = [(length, -curvature) for length, curvature in self.parts]
        other.length = self.length
        return other


class Track:
    """Un binario vanilla: la parte da s0 a s1 di un percorso (corsia)."""

    def __init__(self, path, s0, s1):
        self.path, self.s0, self.s1 = path, s0, s1

    @property
    def length(self):
        return self.s1 - self.s0

    def nodes(self):
        """Punti e tangenti di Hermite (m): tangente = direzione per la lunghezza del tratto."""
        count = max(1, math.ceil(self.length / TRACK_STEP - 1e-9))
        step = self.length / count
        out = []
        for i in range(count + 1):
            p, psi = self.path.frame(self.s0 + step * i)
            out.append((p, (math.cos(psi) * step, math.sin(psi) * step)))
        return out

    def end(self, which):
        """Posizione e normale verso l'esterno dell'estremità 0 (inizio) o 1 (fine)."""
        p, psi = self.path.frame(self.s0 if which == 0 else self.s1)
        d = heading(psi)
        return p, ((-d[0], -d[1]) if which == 0 else d)

    def mirrored(self):
        return Track(self.path.mirrored(), self.s0, self.s1)


def split(path, cuts):
    """Binari tra i tagli (distanze lungo il percorso, estremi compresi)."""
    marks = sorted(set([0.0, path.length] + [c for c in cuts if 0.0 < c < path.length]))
    return [Track(path, a, b) for a, b in zip(marks, marks[1:])]


def arc_points(center, radius, start_degrees, end_degrees, step=1.0):
    span = math.radians(end_degrees - start_degrees)
    count = max(1, math.ceil(abs(span) * radius / step))
    return [(center[0] + radius * math.cos(math.radians(start_degrees) + span * i / count),
             center[1] + radius * math.sin(math.radians(start_degrees) + span * i / count)) for i in range(count + 1)]


class Junction:
    def __init__(self, kind, width):
        self.kind = kind
        self.width = width
        self.h = width / 2
        self.single = width < 15
        self.lanes = SINGLE_LANES if self.single else DOUBLE_LANES
        self.ports = []         # (x, y, yaw in gradi), verso l'esterno
        self.strips = []        # assi delle fasce d'impalcato
        self.tracks = []
        self.chains = []        # bordo: catene tra le porte, in senso antiorario (area positiva)
        self.piers = []         # (x, y, yaw in gradi)

    @property
    def name(self):
        return f"{self.kind}{'Single' if self.single else 'Double'}"

    @property
    def mesh_id(self):
        return f"Junction{self.kind}{int(self.width)}"

    # ------------------------------------------------------------------ bordo

    def outline(self):
        points = []
        for chain in self.chains:
            for p in chain:
                if not points or dist(points[-1], p) > 1e-6:
                    points.append(p)
        if dist(points[0], points[-1]) < 1e-6:
            points.pop()
        return points

    def area(self):
        pts = self.outline()
        return 0.5 * sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(pts, pts[1:] + pts[:1]))

    def contains(self, p):
        pts = self.outline()
        inside = False
        for a, b in zip(pts, pts[1:] + pts[:1]):
            if (a[1] > p[1]) != (b[1] > p[1]):
                x = a[0] + (p[1] - a[1]) / (b[1] - a[1]) * (b[0] - a[0])
                if x > p[0]:
                    inside = not inside
        return inside

    def edge_distance(self, p):
        pts = self.outline()
        best = math.inf
        for a, b in zip(pts, pts[1:] + pts[:1]):
            ab = (b[0] - a[0], b[1] - a[1])
            t = max(0.0, min(1.0, ((p[0] - a[0]) * ab[0] + (p[1] - a[1]) * ab[1]) / max(1e-12, ab[0] ** 2 + ab[1] ** 2)))
            best = min(best, dist(p, (a[0] + ab[0] * t, a[1] + ab[1] * t)))
        return best

    # ------------------------------------------------------------------ segnali

    def track_ends(self):
        return [(i, e, *t.end(e)) for i, t in enumerate(self.tracks) for e in (0, 1)]

    def signals(self):
        """Per ogni porta e binario: il binario corto fino al giunto a 8 m e quello che continua. Entrata: segnale di
        percorso (sorveglia la fine del binario corto); uscita: segnale di blocco (sorveglia il binario interno)."""
        ends = self.track_ends()
        out = []
        for px, py, yaw in self.ports:
            psi = math.radians(yaw)
            out_dir, side_dir = heading(psi), right_of(psi)
            for i, e, p, n in ends:
                rel = (p[0] - px, p[1] - py)
                along = rel[0] * out_dir[0] + rel[1] * out_dir[1]
                side = rel[0] * side_dir[0] + rel[1] * side_dir[1]
                if abs(along) > 0.01 or abs(side) > self.h:
                    continue
                stub, joint_end = i, 1 - e
                joint, joint_normal = self.tracks[stub].end(joint_end)
                inner = [(j, f) for j, f, q, m in ends if j != stub and dist(q, joint) < 0.01 and
                         m[0] * joint_normal[0] + m[1] * joint_normal[1] < -0.95]
                if len(inner) != 1:
                    raise ValueError(f"{self.name}: giunto a {joint} con {len(inner)} binari interni")
                j, f = inner[0]
                if side < 0.01:     # entrata (o binario singolo): percorso, verso l'interno
                    out.append({"guarded": [stub, joint_end], "observed": [j, f], "path": True})
                if side > -0.01:    # uscita (o binario singolo): blocco, verso la porta
                    out.append({"guarded": [j, f], "observed": [stub, joint_end], "path": False})
        return out

    # ------------------------------------------------------------------ controlli

    def check(self):
        if self.area() <= 0:
            raise ValueError(f"{self.name}: bordo in senso orario")
        ends = self.track_ends()
        for i, e, p, n in ends:
            facing = [(j, f) for j, f, q, m in ends if j != i and dist(p, q) < 0.01 and
                      n[0] * m[0] + n[1] * m[1] < -0.95]
            at_port = any(abs((p[0] - px) * math.cos(math.radians(yaw)) + (p[1] - py) * math.sin(math.radians(yaw))) < 0.01
                          and dist(p, (px, py)) <= self.h for px, py, yaw in self.ports)
            if not facing and not at_port:
                raise ValueError(f"{self.name}: binario {i} estremità {e} in {p} non collegato")
            if len(facing) > 3:
                raise ValueError(f"{self.name}: più di tre rami in {p}")
        for t in self.tracks:
            if t.length > 99.0 or t.length < 1.0:
                raise ValueError(f"{self.name}: binario lungo {t.length:.1f} m")
            if t.path.min_radius() < 15.0:
                raise ValueError(f"{self.name}: raggio {t.path.min_radius():.1f} m")
        signals = self.signals()
        if len(signals) != len(self.ports) * 2:
            raise ValueError(f"{self.name}: {len(signals)} segnali, attesi {len(self.ports) * 2}")
        return signals

    def signal_spots(self):
        """Dove stanno i pali dei segnali: 4,5 m a destra del binario sorvegliato, nel verso di marcia."""
        out = []
        for spec in self.signals():
            i, e = spec["guarded"]
            p, n = self.tracks[i].end(e)
            out.append((p[0] - n[1] * 4.5, p[1] + n[0] * 4.5))
        return out

    # ------------------------------------------------------------------ specchio (bivio a sinistra)

    def mirrored(self, kind):
        other = Junction(kind, self.width)
        other.ports = [(x, -y, -yaw) for x, y, yaw in self.ports]
        other.strips = [s.mirrored() for s in self.strips]
        other.tracks = [t.mirrored() for t in self.tracks]
        other.chains = [[(x, -y) for x, y in reversed(chain)] for chain in reversed(self.chains)]
        other.piers = [(x, -y, -yaw) for x, y, yaw in self.piers]
        return other


# --------------------------------------------------------------------------------------------- tipi

def y_right(width):
    """Bivio: dritto da A a B, ramo a destra di 30° verso C. Gli scambi stanno a 16 m da A."""
    j = Junction("YRight", width)
    h = j.h
    radius, theta, x0 = (50.0, 30.0, 16.0) if j.single else (80.0, 30.0, 16.0)
    length = 64.0 if j.single else 80.0
    t = math.radians(theta)
    straight = (length - (x0 + radius * math.sin(t))) / math.cos(t)
    branch = Path(x0, 0, 0).arc(radius, theta).line(straight)
    j.strips = [Path(0, 0, 0).line(length), branch]
    pc = branch.point(branch.length)
    j.ports = [(0.0, 0.0, 180.0), (length, 0.0, 0.0), (pc[0], pc[1], theta)]
    for o in j.lanes:
        j.tracks += split(Path(0, o, 0).line(length), [STUB, x0, length - STUB])
        lane = Path(x0, o, 0).arc(radius - o, theta).line(straight)
        j.tracks += split(lane, [lane.length - STUB])

    # Bordo: sotto dritto; sopra la tacca tra il dritto e il ramo (dove il bordo interno del ramo esce dal dritto).
    lo, hi = 0.0, branch.length
    for _ in range(60):
        mid = (lo + hi) / 2
        (lo, hi) = (mid, hi) if branch.offset(mid, -h)[1] < h else (lo, mid)
    notch = branch.offset(hi, -h)
    inner = [branch.offset(s, -h) for s in branch.stations(hi, branch.length)]
    outer = [branch.offset(s, h) for s in reversed(branch.stations())]
    j.chains = [
        [(0.0, -h), (length, -h)],
        [(length, h), notch] + inner[1:],
        outer + [(0.0, h)],
    ]
    j.piers = [(length * 0.25, 0.0, 0.0), (length * 0.75, 0.0, 0.0),
               (*branch.point(branch.length - 12.0), theta)]
    return j


def y_left(width):
    return y_right(width).mirrored("YLeft")


def t_junction(width):
    """A T: dritto da A a B, gambo verso C a destra (+Y). Curve da e per entrambi i lati."""
    j = Junction("T", width)
    h = j.h
    if j.single:
        r, xc, length, yc = 24.0, 40.0, 80.0, 40.0
    else:
        r, xc, length, yc = 30.0, 48.0, 96.0, 48.0
    j.ports = [(0.0, 0.0, 180.0), (length, 0.0, 0.0), (xc, yc, 90.0)]
    j.strips = [Path(0, 0, 0).line(length), Path(xc, 0, 90).line(yc),
                Path(xc - r, 0, 0).arc(r, 90), Path(xc + r, 0, 180).arc(r, -90)]
    if j.single:
        j.tracks += split(Path(0, 0, 0).line(length), [STUB, xc - r, xc + r, length - STUB])
        j.tracks += split(Path(xc, r, 90).line(yc - r), [yc - r - STUB])
        j.tracks += [Track(p, 0.0, p.length) for p in (Path(xc - r, 0, 0).arc(r, 90), Path(xc + r, 0, 180).arc(r, -90))]
    else:
        for o in j.lanes:
            j.tracks += split(Path(0, o, 0).line(length), [STUB, xc - r, xc + r, length - STUB])
            j.tracks += split(Path(xc + o, r, 90).line(yc - r), [yc - r - STUB])
        curves = (
            Path(xc - r, 4.5, 0).arc(r - 4.5, 90),        # A -> C (a destra)
            Path(xc + 4.5, r, -90).arc(r + 4.5, -90),     # C -> A
            Path(xc + r, -4.5, 180).arc(r + 4.5, -90),    # B -> C
            Path(xc + 4.5, r, -90).arc(r - 4.5, 90),      # C -> B
        )
        j.tracks += [Track(p, 0.0, p.length) for p in curves]
    rho = r - h
    j.chains = [
        [(0.0, -h), (length, -h)],
        [(length, h)] + arc_points((xc + r, r), rho, -90, -180) + [(xc + h, yc)],
        [(xc - h, yc)] + arc_points((xc - r, r), rho, 0, -90) + [(0.0, h)],
    ]
    j.piers = [(12.0, 0.0, 0.0), (xc, 0.0, 0.0), (length - 12.0, 0.0, 0.0), (xc, yc - 12.0, 90.0)]
    return j


def cross(width, curves):
    """Croce: due linee che si incrociano a 90° (diamante); con le curve, ogni braccio va anche negli altri due."""
    j = Junction("CrossCurves" if curves else "Cross", width)
    h = j.h
    if curves:
        a, r = (40.0, 24.0) if j.single else (48.0, 30.0)
    else:
        a, r = (16.0, 0.0) if j.single else (24.0, 0.0)
    j.ports = [(0.0, 0.0, 180.0), (2 * a, 0.0, 0.0), (a, a, 90.0), (a, -a, -90.0)]
    j.strips = [Path(0, 0, 0).line(2 * a), Path(a, -a, 90).line(2 * a)]
    cuts = [STUB, a - r, a + r, 2 * a - STUB] if curves else [STUB, 2 * a - STUB]
    for o in j.lanes:
        j.tracks += split(Path(0, o, 0).line(2 * a), cuts)
        j.tracks += split(Path(a + o, -a, 90).line(2 * a), cuts)
    if curves:
        j.strips += [Path(a - r, 0, 0).arc(r, 90), Path(a + r, 0, 180).arc(r, -90),
                     Path(a - r, 0, 0).arc(r, -90), Path(a + r, 0, 180).arc(r, 90)]
        if j.single:
            paths = list(j.strips[2:])
        else:
            paths = [
                Path(a - r, 4.5, 0).arc(r - 4.5, 90),         # A -> C
                Path(a + 4.5, r, -90).arc(r + 4.5, -90),      # C -> A
                Path(a + r, -4.5, 180).arc(r + 4.5, -90),     # B -> C
                Path(a + 4.5, r, -90).arc(r - 4.5, 90),       # C -> B
                Path(a - r, 4.5, 0).arc(r + 4.5, -90),        # A -> D
                Path(a - 4.5, -r, 90).arc(r - 4.5, 90),       # D -> A
                Path(a + r, -4.5, 180).arc(r - 4.5, 90),      # B -> D
                Path(a - 4.5, -r, 90).arc(r + 4.5, -90),      # D -> B
            ]
        j.tracks += [Track(p, 0.0, p.length) for p in paths]
        rho = r - h
        j.chains = [
            [(0.0, -h)] + arc_points((a - r, -r), rho, 90, 0) + [(a - h, -a)],
            [(a + h, -a)] + arc_points((a + r, -r), rho, 180, 90) + [(2 * a, -h)],
            [(2 * a, h)] + arc_points((a + r, r), rho, -90, -180) + [(a + h, a)],
            [(a - h, a)] + arc_points((a - r, r), rho, 0, -90) + [(0.0, h)],
        ]
        arm = a - 12.0
    else:
        j.chains = [
            [(0.0, -h), (a - h, -h), (a - h, -a)],
            [(a + h, -a), (a + h, -h), (2 * a, -h)],
            [(2 * a, h), (a + h, h), (a + h, a)],
            [(a - h, a), (a - h, h), (0.0, h)],
        ]
        arm = 14.0 if not j.single else 0.0
    j.piers = [(a, 0.0, 0.0)]
    if arm:
        j.piers += [(a - arm, 0.0, 0.0), (a + arm, 0.0, 0.0), (a, arm, 90.0), (a, -arm, 90.0)]
    return j


def all_junctions():
    out = []
    for width in (12.0, 20.0):
        out += [y_left(width), y_right(width), t_junction(width), cross(width, False), cross(width, True)]
    for j in out:
        j.check()
    return out


# --------------------------------------------------------------------------------------------- dati per il C++

def miter_normals(chain):
    """Normali verso l'interno nei vertici di una catena (raccordate negli spigoli)."""
    normals = []
    for a, b in zip(chain, chain[1:]):
        d = (b[0] - a[0], b[1] - a[1])
        length = math.hypot(*d)
        normals.append((-d[1] / length, d[0] / length))
    out = [normals[0]]
    for n1, n2 in zip(normals, normals[1:]):
        k = 1.0 + n1[0] * n2[0] + n1[1] * n2[1]
        out.append(((n1[0] + n2[0]) / k, (n1[1] + n2[1]) / k))
    out.append(normals[-1])
    return out, normals


def chain_length(chain):
    return sum(dist(a, b) for a, b in zip(chain, chain[1:]))


def chain_at(chain, s):
    """Punto e normale interna del tratto alla distanza s lungo la catena."""
    for a, b in zip(chain, chain[1:]):
        length = dist(a, b)
        if s <= length or (a, b) == (chain[-2], chain[-1]):
            t = min(1.0, s / length) if length else 0.0
            d = ((b[0] - a[0]) / length, (b[1] - a[1]) / length)
            return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t), (-d[1], d[0])
        s -= length
    raise ValueError("catena vuota")


def sharp_corners(chain, degrees=30.0):
    """Distanze lungo la catena dei vertici dove il bordo gira più di `degrees`."""
    out, acc = [], 0.0
    for a, b, c in zip(chain, chain[1:], chain[2:]):
        acc += dist(a, b)
        d1 = (b[0] - a[0], b[1] - a[1])
        d2 = (c[0] - b[0], c[1] - b[1])
        turn = abs(math.degrees(math.atan2(d1[0] * d2[1] - d1[1] * d2[0], d1[0] * d2[0] + d1[1] * d2[1])))
        if turn > degrees:
            out.append(acc)
    return out


def lamps(j, spacing=30.0, inset=0.15):
    """Lampioni sul bordo, ogni 30 m al centro di ogni catena; spostati di qualche metro se cadono in uno spigolo
    o accanto al palo di un segnale."""
    spots = j.signal_spots()
    out = []
    for chain in j.chains:
        length = chain_length(chain)
        if length < 14.0:
            continue
        corners = sharp_corners(chain)
        count = int((length - 12.0) // spacing) + 1
        first = (length - spacing * (count - 1)) / 2
        for k in range(count):
            for delta in (0, 1, -1, 2, -2, 3, -3, 4, -4, 5, -5, 6, -6, 7, -7, 8, -8):
                s = first + spacing * k + delta
                if s < 2.0 or s > length - 2.0 or any(abs(s - c) < 2.5 for c in corners):
                    continue
                p, n = chain_at(chain, s)
                foot = (p[0] + n[0] * inset, p[1] + n[1] * inset)
                if any(dist(foot, spot) < 3.0 for spot in spots):
                    continue
                # La mesh ha il braccio verso -Y: +Y va verso l'esterno (opposto alla normale interna).
                yaw = math.degrees(math.atan2(n[0], -n[1]))
                out.append((foot[0], foot[1], 0.18, yaw))
                break
    return out


def ground_samples(j, step=5.0):
    """Griglia di 5 m (simmetrica rispetto all'asse) dentro il bordo, ad almeno 80 cm dal bordo."""
    pts = j.outline()
    xs, ys = [p[0] for p in pts], [p[1] for p in pts]
    out = []
    for iy in range(math.floor(min(ys) / step), math.ceil(max(ys) / step) + 1):
        for ix in range(math.floor(min(xs) / step), math.ceil(max(xs) / step) + 1):
            p = ((ix + 0.5) * step, (iy + 0.5) * step)
            if j.contains(p) and j.edge_distance(p) > 0.8:
                out.append(p)
    return out


def clearance_boxes(j):
    """Scatole d'ingombro sopra l'impalcato lungo le fasce, come i viadotti: alte 30 cm, 15 cm dentro i bordi."""
    out = []
    for strip in j.strips:
        usable = strip.length - 0.24
        count = max(1, math.ceil(usable / 4.0))
        for i in range(count):
            a = 0.12 + usable * i / count
            b = 0.12 + usable * (i + 1) / count
            pa, pb = strip.point(a), strip.point(b)
            centre = ((pa[0] + pb[0]) / 2, (pa[1] + pb[1]) / 2)
            yaw = math.degrees(math.atan2(pb[1] - pa[1], pb[0] - pa[0]))
            out.append({"center": [centre[0], centre[1], 0.18], "extent": [max(0.05, dist(pa, pb) / 2 - 0.02),
                        j.h - 0.15, 0.15], "yaw": yaw})
    return out


def cm(v):
    return [round(c * 100.0, 3) for c in v]


def export_data(j):
    tracks = []
    for t in j.tracks:
        nodes = t.nodes()
        tracks.append({"points": [cm((p[0], p[1], 0.0)) for p, _ in nodes],
                       "tangents": [cm((d[0], d[1], 0.0)) for _, d in nodes]})
    return {
        "id": j.mesh_id,
        "name": j.name,
        "kind": j.kind,
        "width": j.width * 100.0,
        "ports": [{"location": cm((x, y, 0.0)), "yaw": yaw} for x, y, yaw in j.ports],
        "tracks": tracks,
        "signals": j.signals(),
        "piers": [[*cm((x, y)), yaw] for x, y, yaw in j.piers],
        "lamps": [{"location": cm((x, y, z)), "yaw": yaw} for x, y, z, yaw in lamps(j)],
        "ground": [cm((x, y, 0.0)) for x, y in ground_samples(j)],
        "clearance": [{"center": cm(b["center"]), "extent": cm(b["extent"]), "yaw": b["yaw"]} for b in clearance_boxes(j)],
        "track_length": round(sum(t.length for t in j.tracks), 2),
        "area": round(j.area(), 1),
    }


if __name__ == "__main__":
    for junction in all_junctions():
        data = export_data(junction)
        print(f"{junction.name:22s} porte {len(junction.ports)} binari {len(junction.tracks):2d} "
              f"({data['track_length']:.0f} m) segnali {len(data['signals'])} piloni {len(junction.piers)} "
              f"lampioni {len(data['lamps'])} campioni {len(data['ground'])} area {data['area']:.0f} m²")
