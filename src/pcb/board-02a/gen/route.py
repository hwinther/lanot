"""Routes the board (board-02a.kicad_pcb) and adds a ground pour on the bottom layer.

Uses Freerouting when it is installed (FREEROUTING_JAR, or the default
install under %LOCALAPPDATA%/freerouting) and Java is on the PATH. Otherwise
it falls back to a small grid maze router written for this board
(through-hole parts only, two layers, 0.3175 mm grid); --builtin forces that.
It needs the unrouted board from gen_pcb.py. Run with KiCad's Python:
    H:\\KiCad\\10.0\\bin\\python.exe route.py
"""
import heapq
import math
import os
import shutil
import subprocess
import sys
import tempfile

import pcbnew

# Another board reuses these scripts by pointing LANOT_DESIGN_DIR at the
# directory that holds its own design.py.
DESIGN = os.environ.get("LANOT_DESIGN_DIR") or os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, DESIGN)
import design as d  # noqa: E402

OUT = os.path.dirname(os.path.abspath(DESIGN))
MM = pcbnew.FromMM
OX, OY = d.ORIGIN

P = 0.3175                      # grid pitch
W = int(round(d.BOARD_W / P)) + 1
H = int(round(d.BOARD_H / P)) + 1
N = W * H
CLR = 0.2                       # copper clearance
EDGE = 0.5                      # copper to board edge
SLACK = P / 2                   # a track between two nodes is this far from one
W_SIGNAL, W_POWER = 0.25, 0.6
VIA_D, VIA_DRILL = 0.8, 0.4
CAP = 0.8                       # distances above this are not tracked
STEP, STEP_AGAINST, BEND, VIA = 10, 13, 12, 300
DIRS = [(1, 0), (-1, 0), (0, 1), (0, -1)]


def need(radius):
    """Distance a node must keep so everything between nodes is clear too."""
    return math.hypot(radius + CLR, SLACK)


class Copper:
    """Rounded box: |x-cx|<=ax, |y-cy|<=ay, grown by r. layers: 0=F, 1=B."""

    def __init__(self, net, layers, cx, cy, ax, ay, r):
        self.net, self.layers = net, layers
        self.cx, self.cy, self.ax, self.ay, self.r = cx, cy, ax, ay, r

    def stamp(self, dist):
        reach = self.r + CAP
        i0 = max(0, int(math.ceil((self.cx - self.ax - reach) / P)))
        i1 = min(W - 1, int((self.cx + self.ax + reach) / P))
        j0 = max(0, int(math.ceil((self.cy - self.ay - reach) / P)))
        j1 = min(H - 1, int((self.cy + self.ay + reach) / P))
        for j in range(j0, j1 + 1):
            dy = max(abs(j * P - self.cy) - self.ay, 0.0)
            row = j * W
            for i in range(i0, i1 + 1):
                dx = max(abs(i * P - self.cx) - self.ax, 0.0)
                v = math.hypot(dx, dy) - self.r
                for layer in self.layers:
                    if v < dist[layer][row + i]:
                        dist[layer][row + i] = v


def edge_distance():
    base = [0.0] * N
    for j in range(H):
        for i in range(W):
            e = min(i * P, j * P, d.BOARD_W - i * P, d.BOARD_H - j * P)
            base[j * W + i] = min(CAP, e - EDGE + CLR)
    return base


def node_of(x, y):
    return int(round(y / P)) * W + int(round(x / P))


def route_net(name, pads, width, copper, base, out):
    """pads: list of (x, y). Returns the number of pads left unconnected."""
    dist = [list(base), list(base)]
    for c in copper:
        if c.net != name:
            c.stamp(dist)
    rt, rv = need(width / 2), need(VIA_D / 2)
    ok = [bytearray(1 if v >= rt else 0 for v in dist[layer]) for layer in (0, 1)]
    via_ok = bytearray(1 if min(a, b) >= rv else 0 for a, b in zip(*dist))

    pad_nodes = {node_of(x, y): (x, y) for x, y in pads}
    for n in pad_nodes:          # own pads are always enterable
        ok[0][n] = ok[1][n] = 1
    first = next(iter(pad_nodes))
    tree = {(0, first), (1, first)}
    todo = set(pad_nodes) - {first}
    failed = 0

    while todo:
        best = {}
        prev = {}
        heap = []
        for layer, n in tree:
            s = (layer * N + n) * 5 + 4
            best[s] = 0
            heap.append((0, s))
        heapq.heapify(heap)
        goal = None
        while heap:
            cost, s = heapq.heappop(heap)
            if cost > best.get(s, 1 << 60):
                continue
            ln, dr = divmod(s, 5)
            layer, n = divmod(ln, N)
            if n in todo:
                goal = s
                break
            i, j = n % W, n // W
            for k, (di, dj) in enumerate(DIRS):
                ni, nj = i + di, j + dj
                if not (0 <= ni < W and 0 <= nj < H):
                    continue
                nn = nj * W + ni
                if not ok[layer][nn]:
                    continue
                with_grain = (k >= 2) == (layer == 0)   # F vertical, B horizontal
                c = cost + (STEP if with_grain else STEP_AGAINST)
                if dr != 4 and dr != k:
                    c += BEND
                ns = (layer * N + nn) * 5 + k
                if c < best.get(ns, 1 << 60):
                    best[ns] = c
                    prev[ns] = s
                    heapq.heappush(heap, (c, ns))
            other = 1 - layer
            if n in pad_nodes or (via_ok[n] and ok[other][n]):
                c = cost + (1 if n in pad_nodes else VIA)
                ns = (other * N + n) * 5 + 4
                if c < best.get(ns, 1 << 60):
                    best[ns] = c
                    prev[ns] = s
                    heapq.heappush(heap, (c, ns))
        if goal is None:
            # Nothing reachable: start a new tree from one of the remaining
            # pads so the rest of the net still gets routed.
            failed += 1
            n = todo.pop()
            tree |= {(0, n), (1, n)}
            continue

        path = []
        s = goal
        while s is not None:
            ln = s // 5
            layer, n = divmod(ln, N)
            if not path or path[-1] != (layer, n):
                path.append((layer, n))
            s = prev.get(s)
        target = path[0][1]
        todo.discard(target)
        tree |= set(path) | {(0, target), (1, target)}

        run = [path[0]]
        for a in path[1:] + [None]:
            if a is not None and a[0] == run[-1][0]:
                run.append(a)
                continue
            emit(name, run, width, pad_nodes, copper, out)
            if a is not None:
                n = a[1]
                if n not in pad_nodes:
                    x, y = (n % W) * P, (n // W) * P
                    out.append(("via", name, x, y))
                    copper.append(Copper(name, (0, 1), x, y, 0, 0, VIA_D / 2))
                run = [a]
    return failed


def emit(name, run, width, pad_nodes, copper, out):
    layer = run[0][0]
    pts = [((n % W) * P, (n // W) * P) for _, n in run]
    # Finish exactly on the pad centre when the pad is off the grid.
    if run[0][1] in pad_nodes:
        pts.insert(0, pad_nodes[run[0][1]])
    if run[-1][1] in pad_nodes:
        pts.append(pad_nodes[run[-1][1]])
    corners = [pts[0]]
    for a, b in zip(pts[1:], pts[2:] + [None]):
        p = corners[-1]
        if a == p:
            continue
        straight = b is not None and (
            (abs(a[0] - p[0]) < 1e-6 and abs(b[0] - a[0]) < 1e-6) or
            (abs(a[1] - p[1]) < 1e-6 and abs(b[1] - a[1]) < 1e-6))
        if not straight:
            corners.append(a)
    for (x1, y1), (x2, y2) in zip(corners, corners[1:]):
        out.append(("seg", name, layer, x1, y1, x2, y2, width))
        copper.append(Copper(name, (layer,), (x1 + x2) / 2, (y1 + y2) / 2,
                             abs(x2 - x1) / 2, abs(y2 - y1) / 2, width / 2))


def freerouting_jar():
    jar = os.environ.get("FREEROUTING_JAR") or os.path.join(
        os.environ.get("LOCALAPPDATA", ""), "freerouting", "app",
        "freerouting-executable.jar")
    return jar if os.path.exists(jar) and shutil.which("java") else None


LAYERS = {"F": pcbnew.F_Cu, "B": pcbnew.B_Cu}


def route_freerouting(board, jar):
    with tempfile.TemporaryDirectory() as tmp:
        dsn, ses = os.path.join(tmp, "board.dsn"), os.path.join(tmp, "board.ses")
        # The keepouts only exist in the copy that is exported for routing.
        scratch = pcbnew.LoadBoard(board.GetFileName())
        for layers, x1, y1, x2, y2 in d.KEEPOUTS:
            for layer in layers:
                z = pcbnew.ZONE(scratch)
                z.SetIsRuleArea(True)
                z.SetLayer(LAYERS[layer])
                z.SetDoNotAllowTracks(True)
                z.SetDoNotAllowVias(True)
                z.SetDoNotAllowZoneFills(False)
                z.SetDoNotAllowPads(False)
                z.SetDoNotAllowFootprints(False)
                outline = z.Outline()
                outline.NewOutline()
                for x, y in ((x1, y1), (x2, y1), (x2, y2), (x1, y2)):
                    outline.Append(MM(OX + x), MM(OY + y))
                scratch.Add(z)
        if not pcbnew.ExportSpecctraDSN(scratch, dsn):
            sys.exit("Specctra DSN export failed")
        subprocess.run(["java", "-jar", jar, "-de", dsn, "-do", ses, "-mp", "30",
                        "--gui.enabled=false"], check=True, cwd=tmp)
        if not os.path.exists(ses) or not pcbnew.ImportSpecctraSES(board, ses):
            sys.exit("Freerouting produced no usable session file")
    tracks = board.GetTracks()
    # Freerouting necks tracks down to 75 % of their width in tight spots
    # (0.19 mm for signals); the project's minimum track width allows that.
    vias = sum(1 for t in tracks if t.Type() == pcbnew.PCB_VIA_T)
    print("Freerouting: %d segments, %d vias" % (len(tracks) - vias, vias))


def add_fat_tracks(board):
    for net, layers, pts, width in d.FAT_TRACKS:
        for layer in layers:
            for (x1, y1), (x2, y2) in zip(pts, pts[1:]):
                t = pcbnew.PCB_TRACK(board)
                t.SetStart(pcbnew.VECTOR2I(MM(OX + x1), MM(OY + y1)))
                t.SetEnd(pcbnew.VECTOR2I(MM(OX + x2), MM(OY + y2)))
                t.SetWidth(MM(width))
                t.SetLayer(LAYERS[layer])
                t.SetNet(board.FindNet(d.pcb_net(net)))
                board.Add(t)


def add_ground_pour(board):
    # Bottom only: on the top layer the pour breaks up into small islands
    # between the tracks, which hang on single pads and add nothing.
    z = pcbnew.ZONE(board)
    z.SetLayer(pcbnew.B_Cu)
    z.SetNet(board.FindNet(d.pcb_net("GND")))
    z.SetLocalClearance(MM(0.3))
    z.SetMinThickness(MM(0.25))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
    z.SetThermalReliefGap(MM(0.4))
    z.SetThermalReliefSpokeWidth(MM(0.5))
    z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
    outline = z.Outline()
    outline.NewOutline()
    for x, y in ((0, 0), (d.BOARD_W, 0), (d.BOARD_W, d.BOARD_H), (0, d.BOARD_H)):
        outline.Append(MM(OX + x), MM(OY + y))
    board.Add(z)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())


def main():
    path = os.path.join(OUT, d.NAME + ".kicad_pcb")
    board = pcbnew.LoadBoard(path)
    if board.GetTracks() or board.Zones():
        sys.exit("The board already has tracks or zones; run gen_pcb.py first.")
    jar = None if "--builtin" in sys.argv else freerouting_jar()
    if jar:
        route_freerouting(board, jar)
    else:
        route_builtin(board)
    add_fat_tracks(board)
    add_ground_pour(board)
    pcbnew.SaveBoard(path, board)


def route_builtin(board):
    copper = []
    for layers, x1, y1, x2, y2 in d.KEEPOUTS:
        copper.append(Copper(None, tuple("FB".index(c) for c in layers),
                             (x1 + x2) / 2, (y1 + y2) / 2,
                             (x2 - x1) / 2, (y2 - y1) / 2, 0))
    nets = {}
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            bb = pad.GetBoundingBox()
            x = pcbnew.ToMM(pad.GetPosition().x) - OX
            y = pcbnew.ToMM(pad.GetPosition().y) - OY
            w, h = pcbnew.ToMM(bb.GetWidth()), pcbnew.ToMM(bb.GetHeight())
            name = pad.GetNetname()
            if pad.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
                r = pcbnew.ToMM(pad.GetDrillSize().x) / 2 + 0.1
                copper.append(Copper(None, (0, 1), x, y, 0, 0, r))
                continue
            if pad.GetShape() in (pcbnew.PAD_SHAPE_CIRCLE, pcbnew.PAD_SHAPE_OVAL):
                r = min(w, h) / 2
                copper.append(Copper(name, (0, 1), x, y, w / 2 - r, h / 2 - r, r))
            else:   # rectangles, and anything else as its bounding box
                copper.append(Copper(name, (0, 1), x, y, w / 2, h / 2, 0))
            if name:
                nets.setdefault(name, []).append((x, y))

    power = [d.pcb_net(n) for n in d.POWER_NETS]
    gnd = d.pcb_net("GND")

    def span(name):
        xs, ys = zip(*nets[name])
        return max(xs) - min(xs) + max(ys) - min(ys)

    order = ([n for n in power if n in nets and n != gnd] +
             sorted((n for n in nets if n not in power), key=span) + [gnd])
    base = edge_distance()
    out = []
    total_failed = 0
    for name in order:
        if len(nets[name]) < 2:
            continue
        failed = route_net(name, nets[name], W_POWER if name in power else W_SIGNAL,
                           copper, base, out)
        total_failed += failed
        print("%-12s %2d pads%s" % (name, len(nets[name]),
                                    "  UNROUTED: %d" % failed if failed else ""))

    layer_id = (pcbnew.F_Cu, pcbnew.B_Cu)
    for item in out:
        net = board.FindNet(item[1])
        if item[0] == "seg":
            _, _, layer, x1, y1, x2, y2, width = item
            t = pcbnew.PCB_TRACK(board)
            t.SetStart(pcbnew.VECTOR2I(MM(OX + x1), MM(OY + y1)))
            t.SetEnd(pcbnew.VECTOR2I(MM(OX + x2), MM(OY + y2)))
            t.SetWidth(MM(width))
            t.SetLayer(layer_id[layer])
        else:
            t = pcbnew.PCB_VIA(board)
            t.SetPosition(pcbnew.VECTOR2I(MM(OX + item[2]), MM(OY + item[3])))
            t.SetWidth(pcbnew.F_Cu, MM(VIA_D))
            t.SetDrill(MM(VIA_DRILL))
        t.SetNet(net)
        board.Add(t)

    segs = sum(1 for i in out if i[0] == "seg")
    print("%d segments, %d vias, %d connections left unrouted"
          % (segs, len(out) - segs, total_failed))


if __name__ == "__main__":
    main()
