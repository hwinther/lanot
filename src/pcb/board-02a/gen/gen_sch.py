"""Writes the schematic (board-02a.kicad_sch), the project file, and the project libraries.

Every pin gets a short wire stub and a net label, so the schematic has no
long wires; nets are joined by name. Run with any Python 3:
    python gen_sch.py
"""
import json
import math
import os
import re
import sys

# Another board reuses these scripts by pointing LANOT_DESIGN_DIR at the
# directory that holds its own design.py.
DESIGN = os.environ.get("LANOT_DESIGN_DIR") or os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, DESIGN)
import design as d  # noqa: E402

OUT = os.path.dirname(os.path.abspath(DESIGN))
KICAD_SHARE = os.environ.get("KICAD_SHARE", r"H:\KiCad\10.0\share\kicad")
G = 2.54
FONT = "(effects (font (size 1.27 1.27)))"


# --- s-expressions ----------------------------------------------------------
def parse(text):
    stack = [[]]
    for tok in re.findall(r'"(?:\\.|[^"\\])*"|[()]|[^\s()"]+', text):
        if tok == "(":
            stack.append([])
        elif tok == ")":
            node = stack.pop()
            stack[-1].append(node)
        else:
            stack[-1].append(tok)
    return stack[0][0]


def dump(node, ind=0):
    if isinstance(node, str):
        return node
    if all(isinstance(c, str) for c in node):
        return "(" + " ".join(node) + ")"
    out = "(" + node[0]
    for c in node[1:]:
        out += " " + c if isinstance(c, str) else "\n" + "\t" * (ind + 1) + dump(c, ind + 1)
    return out + "\n" + "\t" * ind + ")"


def find(node, key):
    return [c for c in node if isinstance(c, list) and c and c[0] == key]


def num(v):
    return ("%.4f" % v).rstrip("0").rstrip(".")


# --- symbols ------------------------------------------------------------------
def xiao_symbol(name, pin_names, descr):
    pins = []
    for i in range(7):
        y = 7.62 - 2.54 * i
        pins.append('(pin passive line (at -22.86 %s 0) (length 2.54) (name "%s" %s) '
                    '(number "%d" %s))' % (num(y), pin_names[i], FONT, i + 1, FONT))
        pins.append('(pin passive line (at 22.86 %s 180) (length 2.54) (name "%s" %s) '
                    '(number "%d" %s))' % (num(y), pin_names[13 - i], FONT, 14 - i, FONT))
    hide = "(effects (font (size 1.27 1.27)) (hide yes))"
    return parse('''(symbol "%(n)s" (exclude_from_sim no) (in_bom yes) (on_board yes)
  (property "Reference" "A" (at -20.32 11.43 0) (effects (font (size 1.27 1.27)) (justify left)))
  (property "Value" "%(n)s" (at 20.32 11.43 0) (effects (font (size 1.27 1.27)) (justify right)))
  (property "Footprint" "lanot:XIAO_Socket" (at 0 -12.7 0) %(h)s)
  (property "Datasheet" "https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/" (at 0 0 0) %(h)s)
  (property "Description" "%(d)s" (at 0 0 0) %(h)s)
  (symbol "%(n)s_0_1" (rectangle (start -20.32 10.16) (end 20.32 -10.16)
    (stroke (width 0.254) (type default)) (fill (type background))))
  (symbol "%(n)s_1_1" %(p)s)
  (embedded_fonts no))''' % dict(n=name, h=hide, d=descr, p=" ".join(pins)))


C6_PINS = ["D0 GPIO0", "D1 GPIO1", "D2 GPIO2", "D3 GPIO21", "D4 GPIO22 SDA",
           "D5 GPIO23 SCL", "D6 GPIO16", "D7 GPIO17", "D8 GPIO19 SCK",
           "D9 GPIO20 MISO", "D10 GPIO18 MOSI", "3V3", "GND", "5V"]
GEN_PINS = ["D0", "D1", "D2", "D3", "D4 SDA", "D5 SCL", "D6", "D7", "D8", "D9",
            "D10", "3V3", "GND", "5V"]
LOCAL = {
    "XIAO_ESP32C6": xiao_symbol("XIAO_ESP32C6", C6_PINS,
                                "Seeed XIAO ESP32C6 in two 1x7 sockets"),
    "XIAO": xiao_symbol("XIAO", GEN_PINS,
                        "Any Seeed XIAO format board in two 1x7 sockets"),
}

_libs = {}


def lib_symbol(lib_id):
    lib, name = lib_id.split(":")
    if lib == "lanot":
        node = LOCAL[name]
    else:
        if lib not in _libs:
            path = os.path.join(KICAD_SHARE, "symbols", lib + ".kicad_sym")
            with open(path, encoding="utf-8") as f:
                _libs[lib] = parse(f.read())
        node = next(s for s in find(_libs[lib], "symbol") if s[1] == '"%s"' % name)
        ext = find(node, "extends")
        if ext:     # derived symbol: the parent's body with its own properties
            parent = lib_symbol(lib + ":" + ext[0][1].strip('"'))
            old = parent[1].strip('"') + "_"
            body = [c for c in parent[2:] if c[0] != "property"]
            units = [[c[0], '"%s_%s' % (name, c[1][1:][len(old):])] + c[2:]
                     for c in body if c[0] == "symbol"]
            node = (node[:2] + [c for c in body if c[0] not in ("symbol", "embedded_fonts")]
                    + find(node, "property") + units + find(parent, "embedded_fonts"))
    return node


def pins_of(node):
    pins = {}
    for unit in find(node, "symbol"):
        for p in find(unit, "pin"):
            at = find(p, "at")[0]
            pins[find(p, "number")[0][1].strip('"')] = (
                float(at[1]), float(at[2]), int(float(at[3])), p[1])
    return pins


# --- schematic ----------------------------------------------------------------
def main():
    items = []
    used = {}
    for p in d.PARTS:
        node = lib_symbol(p["sym"])
        used[p["sym"]] = node
        X, Y = p["sch"][0] * G, p["sch"][1] * G
        ref = p["ref"]
        s = ['(symbol (lib_id "%s") (at %s %s 0) (unit 1) (exclude_from_sim no) '
             '(in_bom %s) (on_board yes) (dnp no) (uuid "%s")'
             % (p["sym"], num(X), num(Y), "no" if ref[0] in "#H" else "yes",
                d.uid("sym", ref))]
        values = {"Reference": ref, "Value": p["value"], "Footprint": p["fp"]}
        for prop in find(node, "property"):
            key = prop[1].strip('"')
            if key not in ("Reference", "Value", "Footprint", "Datasheet", "Description"):
                continue
            prop = [list(c) if isinstance(c, list) else c for c in prop]
            if key in values:
                prop[2] = '"%s"' % values[key]
            at = find(prop, "at")[0]
            at[1], at[2] = num(X + float(at[1])), num(Y - float(at[2]))
            s.append(dump(prop, 1))
        pins = pins_of(node)
        for n in sorted(pins, key=lambda v: int(v)):
            s.append('(pin "%s" (uuid "%s"))' % (n, d.uid("pin", ref, n)))
        s.append('(instances (project "%s" (path "/%s" (reference "%s") (unit 1))))'
                 % (d.NAME, d.uid("root"), ref))
        items.append("\n\t".join(s) + ")")

        for n, (px, py, ang, kind) in pins.items():
            net = p["nets"].get(n)
            x, y = X + px, Y - py
            if net is None:     # unused pin
                if kind != "no_connect":
                    items.append('(no_connect (at %s %s) (uuid "%s"))'
                                 % (num(x), num(y), d.uid("nc", ref, n)))
                continue
            dx = -round(math.cos(math.radians(ang)))
            dy = round(math.sin(math.radians(ang)))
            x2, y2 = x + dx * G, y + dy * G
            items.append('(wire (pts (xy %s %s) (xy %s %s)) (stroke (width 0) '
                         '(type default)) (uuid "%s"))'
                         % (num(x), num(y), num(x2), num(y2), d.uid("wire", ref, n)))
            angle, just = {(-1, 0): (180, "right"), (1, 0): (0, "left"),
                           (0, -1): (90, "left"), (0, 1): (270, "right")}[(dx, dy)]
            items.append('(label "%s" (at %s %s %d) (effects (font (size 1.27 1.27)) '
                         '(justify %s bottom)) (uuid "%s"))'
                         % (net, num(x2), num(y2), angle, just, d.uid("label", ref, n)))

    for i, (text, gx, gy) in enumerate(d.SCH_TEXT):
        items.append('(text "%s" (exclude_from_sim no) (at %s %s 0) (effects (font '
                     '(size 2 2) (bold yes)) (justify left bottom)) (uuid "%s"))'
                     % (text, num(gx * G), num(gy * G), d.uid("text", i)))

    libsyms = []
    for lib_id, node in sorted(used.items()):
        node = list(node)
        node[1] = '"%s"' % lib_id
        libsyms.append(dump(node, 2))

    sch = ('(kicad_sch\n\t(version 20250114)\n\t(generator "eeschema")\n'
           '\t(generator_version "10.0")\n\t(uuid "%s")\n\t(paper "A3")\n'
           '\t(title_block (title "%s") (rev "%s") (comment 1 "Generated by gen/gen_sch.py"))\n'
           '\t(lib_symbols\n\t\t%s\n\t)\n\t%s\n'
           '\t(sheet_instances (path "/" (page "1")))\n\t(embedded_fonts no)\n)\n'
           % (d.uid("root"), d.TITLE, d.REV, "\n\t\t".join(libsyms),
              "\n\t".join(items)))
    write(d.NAME + ".kicad_sch", sch)

    write(d.NAME + ".kicad_pro", json.dumps(project(), indent=2) + "\n")
    if not any(p["sym"].startswith("lanot:") for p in d.PARTS):
        return      # no project libraries needed
    lib =('(kicad_symbol_lib\n\t(version 20241209)\n\t(generator "kicad_symbol_editor")\n'
           '\t(generator_version "10.0")\n\t%s\n)\n'
           % "\n\t".join(dump(n, 1) for n in LOCAL.values()))
    write("lanot.kicad_sym", lib)
    write("sym-lib-table", '(sym_lib_table\n\t(version 7)\n\t(lib (name "lanot")(type "KiCad")'
          '(uri "${KIPRJMOD}/lanot.kicad_sym")(options "")(descr ""))\n)\n')
    write("fp-lib-table", '(fp_lib_table\n\t(version 7)\n\t(lib (name "lanot")(type "KiCad")'
          '(uri "${KIPRJMOD}/lanot.pretty")(options "")(descr ""))\n)\n')
    write(os.path.join("lanot.pretty", "XIAO_Socket.kicad_mod"), xiao_footprint())


def xiao_footprint():
    pads = []
    for i in range(7):
        y = -7.62 + 2.54 * i
        pads.append('(pad "%d" thru_hole %s (at -7.62 %s) (size 1.7 1.7) (drill 1) '
                    '(layers "*.Cu" "*.Mask"))' % (i + 1, "rect" if i == 0 else "circle", num(y)))
        pads.append('(pad "%d" thru_hole circle (at 7.62 %s) (size 1.7 1.7) (drill 1) '
                    '(layers "*.Cu" "*.Mask"))' % (14 - i, num(y)))
    silk = '(stroke (width 0.12) (type solid)) (layer "F.SilkS")'
    lines = []
    for sx in (-1, 1):  # corner marks of the 17.8 x 21 mm board outline
        for sy in (-1, 1):
            lines.append('(fp_line (start %s %s) (end %s %s) %s)'
                         % (num(sx * 6.3), num(sy * 10.5), num(sx * 4.6), num(sy * 10.5), silk))
    return ('''(footprint "XIAO_Socket"
	(version 20241229)
	(generator "pcbnew")
	(generator_version "10.0")
	(layer "F.Cu")
	(descr "Seeed XIAO format board in two 1x7 2.54 mm sockets, rows 15.24 mm apart. USB end at pin 1/14.")
	(tags "XIAO ESP32C6 socket")
	(property "Reference" "REF**" (at 0 3.2 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
	(property "Value" "XIAO_Socket" (at 0 12 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
	(attr through_hole)
	(fp_rect (start -8.9 -10.5) (end 8.9 10.5) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))
	(fp_rect (start -4.5 -12) (end 4.5 -4.7) (stroke (width 0.12) (type solid)) (fill no) (layer "F.SilkS"))
	(fp_text user "USB" (at 0 -8.3 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
	%s
	(fp_rect (start -9.4 -12.5) (end 9.4 11) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))
	%s
)
''' % ("\n\t".join(lines), "\n\t".join(pads)))


def project():
    def netclass(name, width):
        return {"name": name, "clearance": 0.2, "track_width": width,
                "via_diameter": 0.8, "via_drill": 0.4, "bus_width": 12,
                "diff_pair_gap": 0.25, "diff_pair_via_gap": 0.25,
                "diff_pair_width": 0.2, "line_style": 0, "microvia_diameter": 0.3,
                "microvia_drill": 0.1, "pcb_color": "rgba(0, 0, 0, 0.000)",
                "priority": 2147483647 if name == "Default" else 0,
                "schematic_color": "rgba(0, 0, 0, 0.000)", "wire_width": 6}
    return {
        "board": {"design_settings": {"rules": {
            "min_clearance": 0.15, "min_track_width": 0.15,
            "min_through_hole_diameter": 0.3, "min_via_diameter": 0.6,
            "min_copper_edge_clearance": 0.3, "min_resolved_spokes": 1, "min_hole_clearance": 0.25}}},
        "meta": {"filename": d.NAME + ".kicad_pro", "version": 3},
        "net_settings": {
            "classes": [netclass("Default", 0.25), netclass("Power", 0.6)],
            "meta": {"version": 4},
            "netclass_patterns": [{"netclass": "Power", "pattern": d.pcb_net(n)}
                                  for n in d.POWER_NETS],
        },
    }


def write(rel, text):
    path = os.path.join(OUT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("wrote", rel)


if __name__ == "__main__":
    main()
