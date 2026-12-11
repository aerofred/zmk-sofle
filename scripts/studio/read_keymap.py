#!/usr/bin/env python3
"""Lit le keymap actuel du clavier via ZMK Studio (USB) et le convertit en syntaxe .keymap.

Lecture seule côté clavier : seules des requêtes get_* sont envoyées.

Usage :
    python scripts/studio/read_keymap.py                 # affiche les couches
    python scripts/studio/read_keymap.py --write         # met à jour config/eyelash_sofle.keymap
    python scripts/studio/read_keymap.py --port COM4 --dump keymap.json
"""
import argparse
import json
import re
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
DEFAULT_KEYMAP = REPO / "config" / "eyelash_sofle.keymap"
ROWS = [13, 13, 13, 13, 12]  # disposition Eyelash Sofle : 64 touches

ZMK_VID, ZMK_PID = 0x1D50, 0x615E


# --------------------------------------------------------------------------- protobuf

def load_protos():
    """Compile les .proto embarqués dans un dossier temporaire et importe studio_pb2."""
    from grpc_tools import protoc
    import grpc_tools

    out = Path(tempfile.mkdtemp(prefix="zmk_studio_pb_"))
    proto_dir = HERE / "proto"
    std_include = Path(grpc_tools.__file__).parent / "_proto"
    rc = protoc.main(["protoc", f"-I{proto_dir}", f"-I{std_include}", f"--python_out={out}",
                      *[str(p) for p in sorted(proto_dir.glob("*.proto"))]])
    if rc != 0:
        sys.exit("échec de la compilation des .proto")
    sys.path.insert(0, str(out))
    import studio_pb2
    return studio_pb2


# --------------------------------------------------------------------------- transport série

SOF, ESC, EOF = 0xAB, 0xAC, 0xAD


def frame(payload):
    out = bytearray([SOF])
    for x in payload:
        if x in (SOF, ESC, EOF):
            out.append(ESC)
        out.append(x)
    out.append(EOF)
    return bytes(out)


class StudioConnection:
    def __init__(self, port, pb, timeout=3.0):
        import serial
        self.pb = pb
        self.timeout = timeout
        self.s = serial.Serial(port, 115200, timeout=0.2)
        self.s.reset_input_buffer()
        self.rid = 0
        self.buf = bytearray()

    def close(self):
        self.s.close()

    def _read_frame(self, deadline):
        state, cur = None, bytearray()
        while time.time() < deadline:
            self.buf.extend(self.s.read(256))
            while self.buf:
                x = self.buf.pop(0)
                if state is None:
                    if x == SOF:
                        state, cur = "in", bytearray()
                elif state == "esc":
                    cur.append(x)
                    state = "in"
                elif x == ESC:
                    state = "esc"
                elif x == EOF:
                    return bytes(cur)
                else:
                    cur.append(x)
        return None

    def call(self, **kw):
        self.rid += 1
        req = self.pb.Request(request_id=self.rid, **kw)
        self.s.write(frame(req.SerializeToString()))
        deadline = time.time() + self.timeout
        while True:
            f = self._read_frame(deadline)
            if f is None:
                raise TimeoutError("pas de réponse du clavier")
            r = self.pb.Response()
            r.ParseFromString(f)
            if r.HasField("request_response") and r.request_response.request_id == self.rid:
                return r.request_response


def connect(port, pb):
    """Ouvre le port donné, ou essaie chaque port série ZMK jusqu'à trouver ZMK Studio."""
    from serial.tools import list_ports

    if port:
        candidates = [port]
    else:
        candidates = [p.device for p in list_ports.comports() if (p.vid, p.pid) == (ZMK_VID, ZMK_PID)]
        if not candidates:
            sys.exit("aucun clavier ZMK trouvé en USB (branche la moitié gauche, firmware studio)")
    for dev in candidates:
        try:
            c = StudioConnection(dev, pb, timeout=1.5)
            info = c.call(core={"get_device_info": True}).core.get_device_info
            c.timeout = 3.0
            print(f"connecté à {info.name!r} sur {dev}", file=sys.stderr)
            return c
        except Exception as e:  # port occupé ou pas l'interface Studio
            print(f"{dev} : {e}", file=sys.stderr)
            try:
                c.close()
            except Exception:
                pass
    sys.exit("ZMK Studio ne répond sur aucun port (ferme ZMK Studio s'il est ouvert)")


def read_device(conn):
    from google.protobuf.json_format import MessageToDict

    lock = conn.call(core={"get_lock_state": True}).core.get_lock_state
    if lock != 1:
        sys.exit("le clavier est verrouillé : appuie sur &studio_unlock puis relance")
    behaviors = {}
    for bid in conn.call(behaviors={"list_all_behaviors": True}).behaviors.list_all_behaviors.behaviors:
        d = conn.call(behaviors={"get_behavior_details": {"behavior_id": bid}}).behaviors.get_behavior_details
        behaviors[bid] = d.display_name
    keymap = conn.call(keymap={"get_keymap": True}).keymap.get_keymap
    unsaved = conn.call(keymap={"check_unsaved_changes": True}).keymap.check_unsaved_changes
    return behaviors, keymap, unsaved, MessageToDict(keymap)


# --------------------------------------------------------------------------- décodage

KB = {0x04 + i: chr(ord("A") + i) for i in range(26)}
KB.update({0x1E + i: f"N{i + 1}" for i in range(9)})
KB[0x27] = "N0"
KB.update({0x3A + i: f"F{i + 1}" for i in range(12)})
KB.update({0x68 + i: f"F{i + 13}" for i in range(12)})
KB.update({0x59 + i: f"KP_N{i + 1}" for i in range(9)})
KB.update({
    0x28: "RETURN", 0x29: "ESC", 0x2A: "BACKSPACE", 0x2B: "TAB", 0x2C: "SPACE", 0x2D: "MINUS",
    0x2E: "EQUAL", 0x2F: "LEFT_BRACKET", 0x30: "RIGHT_BRACKET", 0x31: "BSLH", 0x32: "NON_US_HASH",
    0x33: "SEMI", 0x34: "APOS", 0x35: "GRAVE", 0x36: "COMMA", 0x37: "DOT", 0x38: "FSLH", 0x39: "CAPS",
    0x46: "PSCRN", 0x47: "SCROLLLOCK", 0x48: "PAUSE_BREAK", 0x49: "INSERT", 0x4A: "HOME",
    0x4B: "PG_UP", 0x4C: "DELETE", 0x4D: "END", 0x4E: "PG_DN", 0x4F: "RIGHT_ARROW",
    0x50: "LEFT_ARROW", 0x51: "DOWN_ARROW", 0x52: "UP_ARROW", 0x53: "KP_NUM",
    0x54: "KP_SLASH", 0x55: "KP_MULTIPLY", 0x56: "KP_MINUS", 0x57: "KP_PLUS", 0x58: "KP_ENTER",
    0x62: "KP_N0", 0x63: "KP_DOT", 0x64: "NON_US_BSLH", 0x65: "K_APP",
    0xE0: "LEFT_CONTROL", 0xE1: "LSHFT", 0xE2: "LEFT_ALT", 0xE3: "LEFT_GUI",
    0xE4: "RCTRL", 0xE5: "RSHFT", 0xE6: "RALT", 0xE7: "RGUI",
})
CONSUMER = {
    0xCD: "C_PLAY_PAUSE", 0xE9: "C_VOL_UP", 0xEA: "C_VOL_DN", 0xE2: "C_MUTE", 0xB5: "C_NEXT",
    0xB6: "C_PREV", 0xB7: "C_STOP", 0x6F: "C_BRI_UP", 0x70: "C_BRI_DN",
}
MODS = ["LC", "LS", "LA", "LG", "RC", "RS", "RA", "RG"]
RGB = ["RGB_TOG", "RGB_ON", "RGB_OFF", "RGB_HUI", "RGB_HUD", "RGB_SAI", "RGB_SAD", "RGB_BRI",
       "RGB_BRD", "RGB_SPI", "RGB_SPD", "RGB_EFF", "RGB_EFR"]
BT = {0: "BT_CLR", 1: "BT_NXT", 2: "BT_PRV", 4: "BT_CLR_ALL"}
MOUSE_BTN = {1: "LCLK", 2: "RCLK", 4: "MCLK", 8: "MB4", 16: "MB5"}
OUT = ["OUT_TOG", "OUT_USB", "OUT_BLE"]
# valeurs définies en tête de config/eyelash_sofle.keymap (ZMK_POINTING_DEFAULT_*_VAL)
MOVE_VAL, SCRL_VAL = 1000, 10


def hid(v):
    mods, page, uid = v >> 24, (v >> 16) & 0xFF, v & 0xFFFF
    name = (KB if page == 0x07 else CONSUMER if page == 0x0C else {}).get(uid)
    if name is None:
        print(f"attention : code HID inconnu {v:#x}, écrit en hexadécimal", file=sys.stderr)
        return f"{v:#x}"
    for i, m in enumerate(MODS):
        if mods & (1 << i):
            name = f"{m}({name})"
    return name


def s16(x):
    return x - 0x10000 if x & 0x8000 else x


def pointing(v, val, names):
    x, y = s16(v >> 16), s16(v & 0xFFFF)
    table = {(0, -val): names[0], (0, val): names[1], (-val, 0): names[2], (val, 0): names[3]}
    if (x, y) in table:
        return table[(x, y)]
    return f"{v:#x}"


def binding(behaviors, b):
    name = behaviors.get(b.behavior_id)
    p1, p2 = b.param1, b.param2
    decoders = {
        "Key Press": lambda: f"&kp {hid(p1)}",
        "Key Toggle": lambda: f"&kt {hid(p1)}",
        "Sticky Key": lambda: f"&sk {hid(p1)}",
        "Transparent": lambda: "&trans",
        "None": lambda: "&none",
        "Momentary Layer": lambda: f"&mo {p1}",
        "Toggle Layer": lambda: f"&tog {p1}",
        "To Layer": lambda: f"&to {p1}",
        "Sticky Layer": lambda: f"&sl {p1}",
        "Layer-Tap": lambda: f"&lt {p1} {hid(p2)}",
        "Mod-Tap": lambda: f"&mt {hid(p1)} {hid(p2)}",
        "Mouse Key Press": lambda: f"&mkp {MOUSE_BTN.get(p1, p1)}",
        "mouse_move": lambda: "&mmv " + pointing(p1, MOVE_VAL, ["MOVE_UP", "MOVE_DOWN", "MOVE_LEFT", "MOVE_RIGHT"]),
        "mouse_scroll": lambda: "&msc " + pointing(p1, SCRL_VAL, ["SCRL_DOWN", "SCRL_UP", "SCRL_LEFT", "SCRL_RIGHT"]),
        "Bluetooth": lambda: (f"&bt BT_SEL {p2}" if p1 == 3 else f"&bt BT_DISC {p2}" if p1 == 5 else f"&bt {BT[p1]}"),
        "Output Selection": lambda: f"&out {OUT[p1]}",
        "Underglow": lambda: f"&rgb_ug {RGB[p1]}",
        "Bootloader": lambda: "&bootloader",
        "Reset": lambda: "&sys_reset",
        "Studio Unlock": lambda: "&studio_unlock",
        "Caps Word": lambda: "&caps_word",
        "Key Repeat": lambda: "&key_repeat",
        "Grave/Escape": lambda: "&gresc",
        "z_so_off": lambda: "&soft_off",
    }
    if name not in decoders:
        sys.exit(f"behavior non géré par le script : {name!r} (id {b.behavior_id}, params {p1}, {p2})")
    return decoders[name]()


def format_layer(bindings):
    rows = ROWS if len(bindings) == sum(ROWS) else [13] * -(-len(bindings) // 13)
    grid, i = [], 0
    for r in rows:
        grid.append(bindings[i:i + r])
        i += r
    ncols = max(len(g) for g in grid)
    widths = [max(len(g[c]) for g in grid if c < len(g)) for c in range(ncols)]
    return "\n".join("  ".join(x.ljust(widths[c]) for c, x in enumerate(g)).rstrip() for g in grid)


def write_keymap(path, layers):
    with open(path, encoding="utf-8", newline="") as f:  # conserve les fins de ligne (CRLF/LF)
        src = f.read()
    pat = re.compile(r"(bindings = <\r?\n)(.*?)(\r?\n\s*>;)", re.S)
    found = len(pat.findall(src))
    if found != len(layers):
        sys.exit(f"{path} contient {found} couches, le clavier {len(layers)} : mise à jour manuelle nécessaire")
    nl = "\r\n" if "\r\n" in src else "\n"
    it = iter(layers)
    src = pat.sub(lambda m: m.group(1) + format_layer(next(it)["bindings"]).replace("\n", nl) + m.group(3), src)
    path.write_text(src, encoding="utf-8", newline="")


# --------------------------------------------------------------------------- main

def main():
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="port série (ex. COM4) ; détecté automatiquement sinon")
    ap.add_argument("--write", nargs="?", const=str(DEFAULT_KEYMAP), metavar="KEYMAP",
                    help=f"met à jour les blocs bindings du fichier (défaut : {DEFAULT_KEYMAP.relative_to(REPO)})")
    ap.add_argument("--dump", metavar="JSON", help="enregistre aussi la réponse brute du clavier")
    args = ap.parse_args()

    pb = load_protos()
    conn = connect(args.port, pb)
    try:
        behaviors, keymap, unsaved, raw = read_device(conn)
    finally:
        conn.close()

    if unsaved:
        print("attention : le clavier a des modifications non sauvegardées (lues telles quelles)", file=sys.stderr)

    layers = [{"id": L.id, "name": L.name, "bindings": [binding(behaviors, b) for b in L.bindings]}
              for L in keymap.layers]

    for L in layers:
        print(f"--- couche {L['id']} : {L['name']}")
        print(format_layer(L["bindings"]))

    if args.dump:
        Path(args.dump).write_text(json.dumps({"behaviors": behaviors, "keymap": raw}, indent=1), encoding="utf-8")
    if args.write:
        write_keymap(Path(args.write), layers)
        print(f"écrit : {args.write}", file=sys.stderr)


if __name__ == "__main__":
    main()
