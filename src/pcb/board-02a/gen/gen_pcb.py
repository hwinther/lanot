"""Writes the board (board-02a.kicad_pcb) with all footprints placed and nets assigned,
but no tracks. route.py adds the tracks. Run with KiCad's Python:
    H:\\KiCad\\10.0\\bin\\python.exe gen_pcb.py
"""
import os
import sys

import pcbnew

# Another board reuses these scripts by pointing LANOT_DESIGN_DIR at the
# directory that holds its own design.py.
DESIGN = os.environ.get("LANOT_DESIGN_DIR") or os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, DESIGN)
import design as d  # noqa: E402
import gen_sch  # noqa: E402

OUT = os.path.dirname(os.path.abspath(DESIGN))
KICAD_SHARE = os.environ.get("KICAD_SHARE", r"H:\KiCad\10.0\share\kicad")
MM = pcbnew.FromMM
OX, OY = d.ORIGIN


def pt(x, y):
    return pcbnew.VECTOR2I(MM(OX + x), MM(OY + y))


def text(board, s, x, y, angle=0, size=1.0, hjust=pcbnew.GR_TEXT_H_ALIGN_CENTER):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(s)
    t.SetLayer(pcbnew.F_SilkS)
    t.SetPosition(pt(x, y))
    t.SetTextSize(pcbnew.VECTOR2I(MM(size), MM(size)))
    t.SetTextThickness(MM(max(0.12, size * 0.15)))
    t.SetTextAngleDegrees(angle)
    t.SetHorizJustify(hjust)
    board.Add(t)


def main():
    path = os.path.join(OUT, d.NAME + ".kicad_pcb")
    if os.path.exists(path):
        os.remove(path)
    board = pcbnew.NewBoard(path)

    nets = {}
    for p in d.PARTS:
        for name in p["nets"].values():
            if name and name not in nets:
                nets[name] = pcbnew.NETINFO_ITEM(board, d.pcb_net(name))
                board.Add(nets[name])

    for p in d.PARTS:
        if not p["fp"]:
            continue
        lib, name = p["fp"].split(":")
        libdir = (os.path.join(OUT, "lanot.pretty") if lib == "lanot"
                  else os.path.join(KICAD_SHARE, "footprints", lib + ".pretty"))
        fp = pcbnew.FootprintLoad(libdir, name)
        fp.SetFPID(pcbnew.LIB_ID(lib, name))
        fp.SetReference(p["ref"])
        fp.SetValue(p["value"])
        fp.SetPath(pcbnew.KIID_PATH("/" + d.uid("sym", p["ref"])))
        # KiCad compares these fields between schematic and board.
        for prop in gen_sch.find(gen_sch.lib_symbol(p["sym"]), "property"):
            key = prop[1].strip('"')
            if key in ("Datasheet", "Description"):
                fp.SetField(key, prop[2][1:-1])
        x, y, rot = p["pcb"]
        fp.SetPosition(pt(x, y))
        fp.SetOrientationDegrees(rot)
        if p.get("hide_ref"):
            fp.Reference().SetVisible(False)
        if p["ref"][0] == "R":  # reference inside the resistor body
            ref = fp.Reference()
            if rot == 90:       # pad 2 is above pad 1
                ref.SetPosition(pt(x, y - 3.81))
                ref.SetTextAngleDegrees(90)
            else:
                ref.SetPosition(pt(x + 3.81, y))
            ref.SetTextSize(pcbnew.VECTOR2I(MM(0.8), MM(0.8)))
            ref.SetTextThickness(MM(0.12))
        board.Add(fp)
        names = {}
        for unit in gen_sch.find(gen_sch.lib_symbol(p["sym"]), "symbol"):
            for pin in gen_sch.find(unit, "pin"):
                names[gen_sch.find(pin, "number")[0][1].strip('"')] = (
                    gen_sch.find(pin, "name")[0][1].strip('"'))
        for pad in fp.Pads():
            n = pad.GetNumber()
            net = p["nets"].get(n)
            if net:
                pad.SetNet(nets[net])
            elif n in names:    # unused pin: the net name KiCad gives it
                name = "unconnected-(%s-%sPad%s)" % (
                    p["ref"], names[n] + "-" if names[n] else "", n)
                if name not in nets:
                    nets[name] = pcbnew.NETINFO_ITEM(board, name)
                    board.Add(nets[name])
                pad.SetNet(nets[name])

        # Pin labels on the silkscreen next to connectors.
        lab = p.get("lab")
        if lab:
            for pad in fp.Pads():
                px = pcbnew.ToMM(pad.GetPosition().x) - OX
                py = pcbnew.ToMM(pad.GetPosition().y) - OY
                s = p["labels"][int(pad.GetNumber()) - 1]
                L, R = pcbnew.GR_TEXT_H_ALIGN_LEFT, pcbnew.GR_TEXT_H_ALIGN_RIGHT
                off = p["lab_off"]
                if lab == "L":
                    text(board, s, px - off, py, 0, 0.8, R)
                elif lab == "R":
                    text(board, s, px + off, py, 0, 0.8, L)
                elif lab == "U":
                    text(board, s, px, py - off, 90, 0.8, L)
                else:
                    text(board, s, px, py + off, 90, 0.8, R)
        if p.get("title"):
            s, dx, dy = p["title"]
            text(board, s, x + dx, y + dy, 0, 1.0,
                 pcbnew.GR_TEXT_H_ALIGN_RIGHT if dx < 0 else pcbnew.GR_TEXT_H_ALIGN_LEFT)

    for s, x, y, angle, size in d.SILK:
        text(board, s, x, y, angle, size)

    lx, ly = d.LOGO_AT
    for poly in d.LOGO:
        shape = pcbnew.PCB_SHAPE(board)
        shape.SetShape(pcbnew.SHAPE_T_POLY)
        shape.SetPolyPoints([pt(lx + x * d.LOGO_SCALE, ly + y * d.LOGO_SCALE)
                             for x, y in poly])
        shape.SetFilled(True)
        shape.SetWidth(0)
        shape.SetLayer(pcbnew.F_SilkS)
        board.Add(shape)

    edge = pcbnew.PCB_SHAPE(board)
    edge.SetShape(pcbnew.SHAPE_T_RECT)
    edge.SetStart(pt(0, 0))
    edge.SetEnd(pt(d.BOARD_W, d.BOARD_H))
    edge.SetLayer(pcbnew.Edge_Cuts)
    edge.SetWidth(MM(0.1))
    board.Add(edge)

    pcbnew.SaveBoard(path, board)
    print("wrote", path, "with", len(board.GetFootprints()), "footprints,",
          len(nets), "nets")


if __name__ == "__main__":
    main()
