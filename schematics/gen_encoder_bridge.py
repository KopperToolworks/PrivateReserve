#!/usr/bin/env python3
"""Generate Encoder_Bridge.svg — XIAO AS5600 UART bridge Perma-Proto."""

from pathlib import Path

OUT = Path(__file__).with_name("Encoder_Bridge.svg")

W, H = 1800, 1180

C_V5 = "#b42318"
C_V33 = "#dc6803"
C_GND = "#101828"
C_UART = "#175cd3"
C_I2C = "#7f56d9"
C_WARN = "#dc6803"
C_ERR = "#d92d20"
C_INK = "#222"


def esc(s: str) -> str:
    return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


class Svg:
    def __init__(self) -> None:
        self.b: list[str] = []

    def add(self, s: str) -> None:
        self.b.append(s)

    def line(self, x1, y1, x2, y2, cls: str) -> None:
        self.add(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" class="{cls}"/>')

    def path(self, d: str, cls: str) -> None:
        self.add(f'<path d="{d}" class="{cls}"/>')

    def circle(self, x, y, r, fill: str) -> None:
        self.add(f'<circle cx="{x}" cy="{y}" r="{r}" fill="{fill}"/>')

    def rect(self, x, y, w, h, cls: str, rx: int = 0) -> None:
        self.add(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{rx}" class="{cls}"/>')

    def text(self, x, y, cls: str, t: str, anchor: str = "") -> None:
        a = f' text-anchor="{anchor}"' if anchor else ""
        self.add(f'<text x="{x}" y="{y}" class="{cls}"{a}>{esc(t)}</text>')

    def diode_vertical_series(
        self,
        x: int,
        y_cathode: int,
        y_anode: int,
        label: str,
        wire_cls: str = "wire",
    ) -> None:
        """Vertical diode: cathode (K) at top toward +5V, anode (A) at bottom toward source."""
        k_bar = y_cathode + 16
        a_tip = y_anode - 16
        mid = (y_cathode + y_anode) // 2

        self.line(x, y_cathode, x, k_bar, wire_cls)
        self.line(x - 14, k_bar, x + 14, k_bar, wire_cls)
        self.line(x - 14, k_bar + 6, x + 14, k_bar + 6, wire_cls)
        self.add(
            f'<polygon points="{x - 12},{a_tip} {x + 12},{a_tip} {x},{k_bar + 6}" '
            f'fill="none" stroke="{C_INK}" stroke-width="3"/>'
        )
        self.line(x, a_tip, x, y_anode, wire_cls)
        self.text(x + 22, mid + 5, "label", label)

    def cap(self, x, y, label: str, err: bool = False) -> None:
        cls = "errpart" if err else "part"
        self.line(x, y, x, y + 18, "wire")
        self.line(x - 16, y + 18, x - 16, y + 38, cls)
        self.line(x + 16, y + 18, x + 16, y + 38, cls)
        self.line(x - 16, y + 38, x + 16, y + 38, cls)
        self.line(x, y + 38, x, y + 56, "wire")
        self.text(x + 24, y + 32, "errlabel" if err else "label", label)

    def ceramic_cap_to_gnd(
        self,
        x: int,
        y_tap: int,
        y_gnd_rail: int,
        ref: str,
        value: str,
        note: str = "",
        gnd_drop_x: int | None = None,
    ) -> None:
        """Decoupling cap tapped from a net at y_tap down to GND."""
        stub = 8
        plate_gap = 14
        top_plate = y_tap + stub
        bot_plate = top_plate + plate_gap
        mid = (top_plate + bot_plate) // 2
        drop_x = gnd_drop_x if gnd_drop_x is not None else x

        self.line(x, y_tap, x, top_plate, "v33")
        self.line(x - 22, top_plate, x + 22, top_plate, "part")
        self.line(x - 22, bot_plate, x + 22, bot_plate, "part")
        if drop_x == x:
            self.line(x, bot_plate, x, y_gnd_rail, "gnd")
        else:
            self.path(f"M{x} {bot_plate} H{drop_x} V{y_gnd_rail}", "gnd")

        self.text(x + 30, mid - 6, "label", ref)
        self.text(x + 30, mid + 12, "text", value)
        if note:
            self.text(x + 30, mid + 28, "small", note)

    def terminal_block(
        self,
        x: int,
        y: int,
        title: str,
        subtitle: str,
        side: str,
        pins: list[tuple[str, str, str, str]],
    ) -> dict[str, tuple[int, int, str]]:
        """Four-position screw-terminal strip (2× 2-pin blocks stacked)."""
        w, row_h = 248, 76
        h = 58 + len(pins) * row_h
        self.rect(x, y, w, h, "termbox", 5)
        self.text(x + 12, y + 22, "label", title)
        self.text(x + 12, y + 40, "small", subtitle)

        exit_x = x + w if side == "left" else x
        positions: dict[str, tuple[int, int, str]] = {}
        py = y + 62

        for pin_id, net, note, cls in pins:
            pocket_y = py - 24
            pocket_h = 58
            # Screw-terminal pocket
            self.add(
                f'<rect x="{x + 10}" y="{pocket_y}" width="{w - 20}" height="{pocket_h}" '
                f'rx="3" fill="#eef4ff" stroke="#175cd3" stroke-width="1.8"/>'
            )
            screw_y = pocket_y + pocket_h // 2
            self.circle(x + 28, screw_y, 7, "#175cd3")
            self.add(
                f'<circle cx="{x + 28}" cy="{screw_y}" r="3" fill="#fff" '
                f'stroke="#175cd3" stroke-width="1"/>'
            )
            self.text(x + 46, pocket_y + 14, "pin", pin_id)
            self.text(x + 46, pocket_y + 28, "text", net)
            self.text(x + 46, pocket_y + 44, "small", note)
            wire_cls = {"v5": "v5", "v33": "v33", "gnd": "gnd", "uart": "uart", "i2c": "i2c"}.get(
                cls, "wire"
            )
            dot = pin_color(cls)
            self.circle(exit_x, screw_y, 4.5, dot)
            positions[pin_id.lower()] = (exit_x, screw_y, wire_cls)
            py += row_h

        return positions


# Official Seeed pinout (USB at top in XIAO_SAMD21_front_pinout.png).
# On the Perma-Proto: USB-C toward row 1 · left header col E · right col F.
# Row 7 is the edge away from USB; row 1 is the USB end (matches pinout rotated
# 90° CW — D0…D6 along the top physical row, power/UART RX row along the bottom).
XIAO_ROWS = (7, 6, 5, 4, 3, 2, 1)
XIAO_LEFT = [
    ("1", "D0", "proto · see photo", "wire"),
    ("2", "D1", "proto · see photo", "wire"),
    ("3", "D2", "→ TB4 proto route", "wire"),
    ("4", "D3", "→ TB3 proto route", "wire"),
    ("5", "D4 / SDA", "I²C → AS5600", "i2c"),
    ("6", "D5 / SCL", "I²C → AS5600", "i2c"),
    ("7", "D6 / TX", "UART stream out", "uart"),
]
XIAO_RIGHT = [
    ("14", "VBUS", "+5V in ← J1 via D1", "v5"),
    ("13", "GND", "GND", "gnd"),
    ("12", "3V3", "+3V3 out", "v33"),
    ("11", "D10", "NC", "wire"),
    ("10", "D9", "NC", "wire"),
    ("9", "D8", "proto route → TB3", "uart"),
    ("8", "D7 / RX", "UART cmd in", "uart"),
]


def pin_color(cls: str) -> str:
    return {
        "uart": C_UART,
        "i2c": C_I2C,
        "v5": C_V5,
        "v33": C_V33,
        "gnd": C_GND,
    }.get(cls, C_INK)


def draw_xiao(s: Svg, x: int, y: int, w: int, h: int) -> dict[str, tuple[int, int, str]]:
    """Draw U1 with correct pin order. Returns {net_key: (x, y, wire_class)}."""
    s.rect(x, y, w, h, "part", 6)
    s.text(x + 14, y + 24, "label", "U1  Seeeduino XIAO SAMD21")
    s.text(
        x + 14,
        y + 42,
        "small",
        "cols E (left) · F (right) · rows 1–7 · pinout per Seeed front diagram",
    )
    s.text(x + 14, y + 58, "small", "USB-C · proto row 1 · shown at top edge")

    row_top = y + 78
    row_pitch = 38
    row_y = {row: row_top + i * row_pitch for i, row in enumerate(XIAO_ROWS)}
    left_x = x + 10
    right_x = x + w - 10

    positions: dict[str, tuple[int, int, str]] = {}

    for (row, (num, name, note, cls)) in zip(XIAO_ROWS, XIAO_LEFT):
        py = row_y[row]
        s.text(x + 18, py, "pin", f"{num}  {name}")
        s.text(x + 18, py + 14, "small", note)
        s.circle(left_x, py - 2, 4, pin_color(cls))
        key = name.split("/")[0].strip().replace(" ", "")
        if "SDA" in name:
            positions["sda"] = (left_x, py - 2, "i2c")
        elif "SCL" in name:
            positions["scl"] = (left_x, py - 2, "i2c")
        elif "TX" in name:
            positions["tx"] = (left_x, py - 2, "uart")

    for (row, (num, name, note, cls)) in zip(XIAO_ROWS, XIAO_RIGHT):
        py = row_y[row]
        s.text(x + w - 18, py, "pin", f"{num}  {name}", anchor="end")
        s.text(x + w - 18, py + 14, "small", note, anchor="end")
        s.circle(right_x, py - 2, 4, pin_color(cls))
        if "VBUS" in name:
            positions["vbus"] = (right_x, py - 2, "v5")
        elif name == "GND":
            positions["gnd"] = (right_x, py - 2, "gnd")
        elif "3V3" in name:
            positions["v33"] = (right_x, py - 2, "v33")
        elif "RX" in name:
            positions["rx"] = (right_x, py - 2, "uart")

    usb_cx = x + w // 2
    usb_y = y + 6
    s.add(
        f'<rect x="{usb_cx - 28}" y="{usb_y}" width="56" height="14" rx="3" '
        f'fill="#e4e7ec" stroke="#667085" stroke-width="1.5"/>'
    )
    s.text(usb_cx, usb_y + 11, "small", "USB-C", anchor="middle")
    s.add(
        f'<path d="M{usb_cx} {usb_y} v-14" fill="none" stroke="#667085" '
        f'stroke-width="2" marker-end="url(#usbArrow)"/>'
    )

    return positions


def main() -> None:
    s = Svg()

    s.add('<?xml version="1.0" encoding="UTF-8"?>')
    s.add(
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" '
        f'viewBox="0 0 {W} {H}" version="1.1" role="img" '
        f'aria-labelledby="title desc">'
    )
    s.add("<title id=\"title\">Encoder bridge — XIAO AS5600 UART</title>")
    s.add(
        "<desc id=\"desc\">Service schematic for the Private Reserve encoder "
        "bridge Perma-Proto. Seeeduino XIAO SAMD21, local AS5600 I²C, UART "
        "field cable to Board A T9/T10.</desc>"
    )
    s.add(
        "<defs><style>"
        ".wire{fill:none;stroke:#222;stroke-width:3;stroke-linecap:round;stroke-linejoin:round}"
        ".v5{fill:none;stroke:#b42318;stroke-width:4;stroke-linecap:round;stroke-linejoin:round}"
        ".v33{fill:none;stroke:#dc6803;stroke-width:3;stroke-linecap:round;stroke-linejoin:round}"
        ".gnd{fill:none;stroke:#101828;stroke-width:3;stroke-linecap:round;stroke-linejoin:round}"
        ".uart{fill:none;stroke:#175cd3;stroke-width:3;stroke-linecap:round;stroke-linejoin:round}"
        ".i2c{fill:none;stroke:#7f56d9;stroke-width:3;stroke-linecap:round;stroke-linejoin:round}"
        ".box{fill:#fff;stroke:#344054;stroke-width:2}"
        ".part{fill:#f9fafb;stroke:#344054;stroke-width:2}"
        ".onboard{fill:#fff;stroke:#344054;stroke-width:2.4}"
        ".termbox{fill:#fff;stroke:#344054;stroke-width:2}"
        ".warn{fill:#fffaeb;stroke:#dc6803;stroke-width:2}"
        ".errbox{fill:#fef3f2;stroke:#d92d20;stroke-width:2;stroke-dasharray:6 4}"
        ".errpart{fill:#fef3f2;stroke:#d92d20;stroke-width:2.4}"
        ".title{font:700 26px sans-serif;fill:#101828}"
        ".section{font:700 16px sans-serif;fill:#101828}"
        ".label{font:600 15px sans-serif;fill:#101828}"
        ".errlabel{font:600 14px sans-serif;fill:#d92d20}"
        ".text{font:14px sans-serif;fill:#344054}"
        ".small{font:12px sans-serif;fill:#475467}"
        ".pin{font:12px monospace;fill:#344054}"
        ".v5text{font:700 13px sans-serif;fill:#b42318}"
        ".v33text{font:700 13px sans-serif;fill:#dc6803}"
        ".gndtext{font:700 13px sans-serif;fill:#101828}"
        ".uarttext{font:700 12px sans-serif;fill:#175cd3}"
        ".i2ctext{font:700 12px sans-serif;fill:#6941c6}"
        "</style>"
        '<marker id="usbArrow" markerWidth="8" markerHeight="8" refX="6" refY="3" '
        'orient="auto"><path d="M0,0 L6,3 L0,6 Z" fill="#667085"/></marker>'
        "</defs>"
    )

    s.add(f'<rect width="{W}" height="{H}" fill="#fff"/>')
    s.text(40, 40, "title", "Encoder bridge — XIAO + AS5600")
    s.text(
        40,
        64,
        "text",
        "Private Reserve · as-built Adafruit Perma-Proto 1/2 · Seeeduino XIAO SAMD21 · Rev 2026-09-07",
    )

    s.rect(40, 78, 1720, 68, "warn", 5)
    s.text(56, 102, "label", "Bench assembly beside the motor shaft. Earth domain · 3.3 V logic only.")
    s.text(
        56,
        124,
        "text",
        "Field cable reuses Board A T9/T10 (GPIO44 RX / GPIO43 TX). Do not apply 5 V to UART or I²C pins.",
    )

    # On-board region
    s.rect(40, 162, 1180, 960, "onboard", 8)
    s.text(56, 186, "section", "ENCODER BRIDGE · on-board")
    s.text(
        280,
        186,
        "small",
        "USB-C faces operator · XIAO straddles center gap cols E–F rows 1–7 · photos in docs/Encoder_Bridge/",
    )

    # GND lead J2 → around U1 → J6 (no global GND rail)
    xiao_x, xiao_y, xiao_w, xiao_h = 420, 400, 340, 360
    xiao_bottom = xiao_y + xiao_h

    # Screw terminals: 2× stacked 2-pin blocks per side (4 positions each)
    field = s.terminal_block(
        56,
        440,
        "J1–J4 · Field cable",
        "left edge · 2× 2-pin blocks · Board A field cable",
        "left",
        [
            ("J1", "+5V", "T15 field → D1 → VBUS", "v5"),
            ("J2", "GND", "T14 · GND lead origin", "gnd"),
            ("J3", "UART RX", "T9 / GPIO44 ← D6 TX", "uart"),
            ("J4", "UART TX", "T10 / GPIO43 → D7 RX", "uart"),
        ],
    )
    as5600 = s.terminal_block(
        900,
        440,
        "J5–J8 · AS5600",
        "right edge · 2× 2-pin blocks · short local harness",
        "right",
        [
            ("J5", "+3V3", "XIAO pin 12 · module VCC", "v33"),
            ("J6", "GND", "GND lead · AS5600 return", "gnd"),
            ("J7", "SDA", "XIAO D4 · pin 5", "i2c"),
            ("J8", "SCL", "XIAO D5 · pin 6", "i2c"),
        ],
    )

    j1_x, j1_y, _ = field["j1"]
    j2_x, j2_y, _ = field["j2"]
    j3_x, j3_y, _ = field["j3"]
    j4_x, j4_y, _ = field["j4"]
    j5_x, j5_y, _ = as5600["j5"]
    j6_x, j6_y, _ = as5600["j6"]
    j7_x, j7_y, _ = as5600["j7"]
    j8_x, j8_y, _ = as5600["j8"]

    gnd_west_x = 380
    gnd_east_x = 870
    gnd_run_y = xiao_bottom + 72

    pins = draw_xiao(s, xiao_x, xiao_y, xiao_w, xiao_h)

    # GND lead: J2 → west → under U1 → east → J6
    s.path(
        f"M{j2_x} {j2_y} H{gnd_west_x} V{gnd_run_y} H{gnd_east_x} V{j6_y} H{j6_x}",
        "gnd",
    )
    s.text(gnd_west_x - 8, gnd_run_y + 18, "gndtext", "GND lead", anchor="end")
    s.text(gnd_west_x - 8, gnd_run_y + 34, "small", "J2 → under U1 → J6", anchor="end")

    # XIAO power / signal hooks
    vbus_x, vbus_y, _ = pins["vbus"]
    gnd_x, gnd_y, _ = pins["gnd"]
    v33_x, v33_y, _ = pins["v33"]
    s.path(f"M{gnd_x} {gnd_y} H{gnd_east_x} V{gnd_run_y}", "gnd")

    # J1 +5V → D1 → VBUS (pin 14)
    v5_stub_x = j1_x + 30
    d1_x = v5_stub_x
    d1_y_k = 438
    d1_y_a = 498
    s.path(f"M{j1_x} {j1_y} H{d1_x} V{d1_y_a}", "v5")
    s.diode_vertical_series(d1_x, d1_y_k, d1_y_a, "D1", wire_cls="v5")
    v5_route_y = xiao_y - 24
    v5_east_x = xiao_x + xiao_w + 36
    s.path(
        f"M{d1_x} {d1_y_k} V{v5_route_y} H{v5_east_x} V{vbus_y} H{vbus_x}",
        "v5",
    )
    s.text(d1_x + 22, d1_y_a + 18, "small", "1N5819 · J1 → VBUS")
    s.text(d1_x + 22, d1_y_a + 32, "small", "A H8 · K G7 (band) → pin 14")

    # C1 bulk — between J1/J2, right of terminal strip (not under the block)
    c1_x = 368
    c1_y = (j1_y + j2_y) // 2 - 28
    c1_bot = c1_y + 56
    s.cap(c1_x, c1_y, "C1\n100µF\n16V")
    s.path(f"M{d1_x} {d1_y_a} V{c1_y} H{c1_x}", "v5")
    s.path(f"M{j2_x} {j2_y} H{c1_x} V{c1_bot}", "gnd")
    s.path(f"M{c1_x} {c1_bot} H{gnd_west_x}", "gnd")

    tx_x, tx_y, _ = pins["tx"]
    rx_x, rx_y, _ = pins["rx"]

    # Dedicated routing channels — each net gets its own x lane and bus y
    w_rx = 326
    w_sda = 348
    w_scl = 376
    e_v33 = 784
    e_rx = 836
    e_sda = 860
    e_scl = 884
    bus_rx = xiao_bottom + 18
    bus_sda = xiao_bottom + 38
    bus_scl = xiao_bottom + 58

    # D6 TX → J3: direct west, then up (no shared segment with RX)
    s.path(f"M{tx_x} {tx_y} H{j3_x} V{j3_y}", "uart")
    # J4 → D7 RX: own west drop, own bus, own east rise
    s.path(
        f"M{j4_x} {j4_y} H{w_rx} V{bus_rx} H{e_rx} V{rx_y} H{rx_x}",
        "uart",
    )

    # AS5600 block → +3V3 and I²C; GND via lead at J6
    s.path(f"M{v33_x} {v33_y} H{e_v33} V{j5_y} H{j5_x}", "v33")
    c3_tap_y = (v33_y + j5_y) // 2
    s.ceramic_cap_to_gnd(
        e_v33,
        c3_tap_y,
        gnd_run_y,
        "C3",
        "100 nF",
        "XIAO pin 12 · near module",
        gnd_drop_x=gnd_east_x,
    )
    sda_x, sda_y, _ = pins["sda"]
    scl_x, scl_y, _ = pins["scl"]
    s.path(
        f"M{sda_x} {sda_y} H{w_sda} V{bus_sda} H{e_sda} V{j7_y} H{j7_x}",
        "i2c",
    )
    s.path(
        f"M{scl_x} {scl_y} H{w_scl} V{bus_scl} H{e_scl} V{j8_y} H{j8_x}",
        "i2c",
    )
    s.text(520, bus_rx - 4, "uarttext", "RX in")
    s.text(520, bus_sda - 4, "i2ctext", "SDA")
    s.text(520, bus_scl - 4, "i2ctext", "SCL")

    # Field cable callout
    s.rect(1240, 900, 520, 200, "termbox", 5)
    s.text(1256, 924, "label", "Field cable → Board A")
    s.text(
        1256,
        946,
        "small",
        "Legacy net names SCL/SDA · UART roles below · docs/XIAO_UART_AS5600.md",
    )
    rows = [
        ("T9 / GPIO44", "RX", "← XIAO D6 TX", "38400 stream 0xA5 0x56"),
        ("T10 / GPIO43", "TX", "→ XIAO D7 RX", "ASCII bridge commands"),
        ("T14 / GND", "GND", "↔ XIAO GND", "required"),
        ("T15 / +5V", "+5V", "→ D1 → XIAO VBUS/5V", "not Board A 3V header"),
    ]
    ty = 972
    for a, b, c, d in rows:
        s.text(1268, ty, "pin", a)
        s.text(1380, ty, "text", f"{b}  {c}")
        s.text(1380, ty + 14, "small", d)
        ty += 32

    # AS5600 off-board
    s.rect(40, 1020, 520, 120, "box", 5)
    s.text(56, 1046, "section", "Off-board · AS5600 module")
    s.text(56, 1070, "text", "Short local harness from J5–J8 (+3V3, GND, SDA, SCL).")
    s.text(56, 1092, "text", "Addr 0x36 · D4/D5 on XIAO · 100 kHz · see docs/components/parts/AS5600/")

    # Wire legend
    s.rect(580, 1020, 580, 120, "box", 5)
    s.text(596, 1046, "section", "Wire colors (as-built · approximate)")
    legend = [
        ("Red", " +5V via D1 (1N5819), UART routes, AS5600 3V3 feed"),
        ("Blue", " GND lead J2–J6, SDA route"),
        ("Orange", " D7–E7 proto jumper · top bridge"),
        ("Yellow", " C3 decoupling · D3–E2 tie"),
    ]
    ly = 1070
    for color, note in legend:
        s.text(608, ly, "text", f"{color} —{note}")
        ly += 18

    s.add("</svg>")
    OUT.write_text("\n".join(s.b) + "\n", encoding="utf-8")
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
