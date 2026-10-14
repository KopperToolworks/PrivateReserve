# Private Reserve

Private Reserve is a door controller for openings that a stock garage opener is a poor fit for: a concealed or architectural door, a 140 V DC motor without the manufacturer's logic board, and a close that must seat against the frame rather than hit a hard stop.

An automatic move ramps PWM from a moving floor up to cruise duty, then brakes toward creep duty as the remaining counts run out. A magnetic shaft encoder is the position source. Near-end markers only flag the last fraction of travel. Motor current both stops an obstruction mid-stroke and, after the close marker, snugs the door shut. The same firmware takes commands from a magnetic trigger, dual rocker stations, and the on-box knob and LCD.

The trigger is a hall sensor. With the default polarity, taking the magnet away opens the door and putting it back closes the door. Settings → Triggers and debounce → Key polarity can reverse that; the change takes effect only after Settings → Review and save. Either magnetic pole works after calibration, because the firmware measures distance from the no-magnet reading. The magnet can be hidden in an object; the recess in the bottom of a bottle is one example.

This repository holds operator documentation, as-built wiring notes, and the production firmware image.

The on-box LCD during an open, and the empty-rack current table that sets the mid-stroke trip.

<table>
<tr>
<th width="50%" align="center" valign="top">Main, opening</th>
<th width="50%" align="center" valign="top">Diagnostics, current table</th>
</tr>
<tr>
<td width="50%" align="center">
<img src="docs/html/shots/main-02-opening.png" alt="Main screen while the door is opening" width="400">
</td>
<td width="50%" align="center">
<img src="docs/html/shots/diag-11.png" alt="Diagnostics current table from open to closed" width="400">
</td>
</tr>
<tr>
<td width="50%" align="center" valign="top">Travel, motor current, bottle key, and shaft while the door is moving.</td>
<td width="50%" align="center" valign="top">Empty-rack current from open to closed: mean, ±σ, and trip. The yellow mark is live position.</td>
</tr>
</table>


## Layout

| Path | Contents |
|------|----------|
| [`docs/`](docs/) | Operator docs. Software and wiring HTML in [`docs/html/`](docs/html/), PDF guides in [`docs/pdf/`](docs/pdf/). Rebuild with [`docs/build.mjs`](docs/build.mjs). |
| [`firmware/`](firmware/) | Production operator image (`tdisplay_s3_prod_uart`). Source, PlatformIO env, and the shipped [`.bin`](firmware/images/tdisplay_s3_prod_uart.bin). |
| [`schematics/`](schematics/) | Service drawings. Board A: [`schematics/Board_A.svg`](schematics/Board_A.svg) (`gen_board_a.py`). Board B: [`schematics/Board_B.svg`](schematics/Board_B.svg) (`gen_board_b.py`). Board C: [`schematics/Board_C.svg`](schematics/Board_C.svg) (`gen_board_c.py`). Manufacturer datasheets for Boards A, B, and C are in [`schematics/datasheets/`](schematics/datasheets/). |
| [`models/`](models/) | Printable `.3mf` bodies. Sensor puck, rotary-encoder cover, Board A Perma-Proto standoff, ACS712 mount. See [`models/README.md`](models/README.md). |


## Operator docs

Index: [`docs/README.md`](docs/README.md).

| Guide | HTML | PDF |
|-------|------|-----|
| Software User Manual | [`docs/html/software-manual.html`](docs/html/software-manual.html) | [`docs/pdf/Software_User_Manual.pdf`](docs/pdf/Software_User_Manual.pdf) |
| Wiring Guide | [`docs/html/wiring-guide.html`](docs/html/wiring-guide.html) | [`docs/pdf/Wiring_Guide.pdf`](docs/pdf/Wiring_Guide.pdf) |


Software chapters: [Overview](docs/html/index.html), [Main](docs/html/main.html), [Calibration](docs/html/calibration.html), [Diagnostics](docs/html/diagnostics.html), [Settings](docs/html/settings.html).

Wiring chapters: [Board A](docs/html/board-a/index.html), [Board B](docs/html/board-b/index.html), [Board C](docs/html/board-c/index.html).

Rebuild from [`docs/`](docs/):

```bash
cd docs
npm install
./node_modules/.bin/playwright install chromium
npm run build
```

HTML in [`docs/html/`](docs/html/) is the source. The build reprints the chapter PDFs and the two bound guides.

## Firmware

See [`firmware/README.md`](firmware/README.md). The last published binary is [`firmware/images/tdisplay_s3_prod_uart.bin`](firmware/images/tdisplay_s3_prod_uart.bin).

