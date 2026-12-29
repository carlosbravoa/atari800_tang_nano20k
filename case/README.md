# 3D-printed case: Tang Nano 20K + CH9350

An Atari-style case for this project's hardware: a **Sipeed Tang Nano 20K**, a
**CH9350 USB keyboard board** and two **DB9 joystick sockets**. About
**60 × 97 × 31 mm**, printed in two halves plus the button caps, with no supports.
Printed and working on the real boards.

> **Licence, this directory only: [CC BY-NC-SA 4.0](../LICENSES/CC-BY-NC-SA-4.0.txt).**
> The ventilation louvre is geometry from wt808's
> [Atari-Compatible eclaire Mini](https://www.thingiverse.com/thing:3562690)
> (CC BY-NC-SA), so this case is an adapted work and the repository's
> `GPL-3.0-or-later` option does **not** apply to it. See [Credits](#credits).

| | |
|---|---|
| ![closed](img/closed.png) | ![rear](img/rear.png) |
| Front: Fuji, LED window, S1 and S2 buttons, louvre | Rear: vents |
| ![right](img/right.png) | ![left](img/left.png) |
| Right: USB-C and microSD, keyboard USB, joystick port | Left: HDMI and the other joystick port |
| ![tray](img/tray.png) | ![cover](img/cover_inside.png) |
| Bottom with both boards in place | Inside of the cover |
| ![section](img/section.png) | ![buttons](img/buttons.png) |
| Cutaway, front at left | S1/S2 buttons, three lengths |

## What to print

| File | What | Time* |
|---|---|---|
| `stl/bottom.stl` | bottom half | 2 h |
| `stl/top.stl` | cover | 2 h 40 |
| `stl/buttons.stl` | S1/S2 buttons, three lengths, two of each | 20 min |
| `stl/fitcheck.stl` | optional test: only the front ends of both halves | 1 h |

\* slicer estimates at 0.2 mm layers.

The files are already the right way up (the cover is upside down on purpose), so do
not rotate them.

| | |
|---|---|
| Material | PLA, or PETG if the case will sit somewhere hot |
| Layer height | 0.2 mm, 0.4 mm nozzle |
| Walls / top / bottom | 3 walls, 5 top layers, 4 bottom layers |
| Infill | 15 % |
| Supports | **off** |
| Brim | 5 mm for `buttons.stl`, none for the rest |

You also need **4 × M3 × 10–12 mm self-tapping screws** (head up to 6 mm), and two
panel-mount female DB9 sockets with their screws if you want joysticks.

## Assembly

1. Wire the two DB9 sockets. Push each one out through its side wall from inside
   the tray (the bottom half), wide side down and pins up, and screw it on.
2. Put the **S2 plunger** in the lower front hole from the inside, flange inwards.
   Drop in the **Tang** (on edge, components forward, S1 and the LEDs at the top).
   Tilt the **CH9350**, push its pin-header end under the two lips, then press the
   USB end down flat. Rest the **S1 plunger** in the half-hole on top of the front
   wall.
3. Plug the Dupont jumpers onto the Tang's headers — they point backwards into
   the open bay, so this is comfortable with the cover off.
4. Lower the **cover** straight down and fasten **4 × M3 × 10–12 mm
   self-tapping screws (head up to 6 mm) from underneath** — two in the
   middle, two in the rear bay — into the posts moulded to the cover. Start
   all four loosely, then tighten them. Nothing shows on top.

   The middle pair stands in the band between the jumper plugs and the CH9350,
   close to the CH9350, so the wires have about 3 mm to bend. Keep the wires
   clear of these two posts, and of the two pads over the CH9350, when you lower
   the cover.

Keep the pin + Dupont stack under ~18 mm behind the PCB (`jumper_len` is 17 mm).

**Button length:** start with the two-notch buttons. Use one notch (shorter) if a switch
stays pressed, three (longer) if it does not click.

### Joystick wiring

Pins as in the main [pin reference](../README.md#pin-reference), which is the
authority. Follow the pin numbers marked on the socket, because it sits upside down.

| DB9 pin | 1 Up | 2 Down | 3 Left | 4 Right | 6 Fire | 8 GND |
|---|---|---|---|---|---|---|
| Joystick 1 | 27 | 28 | 25 | 26 | 29 | GND |
| Joystick 2 | 42 | 41 | 56 | 54 | 48 | GND |

Active low, no resistors. Do not wire DB9 pin 7 (+5 V). `db9_enable = false` removes
both ports.

## Design notes

Front to back: **front panel → Tang (on its long edge) → jumper plugs → CH9350 →
joystick sockets**. The Tang stands on edge with its components facing forward, so the
LEDs and both buttons are on the front panel and the jumper wires lie flat behind it.

The two halves meet at Z = 15 mm, through the connectors. Every port opening is open at
that line, so the boards go in from above and nothing needs a bridge.

- **Cooling** — the louvre comb on the **front-top corner is wt808's actual
  geometry**, not a reproduction: `ref/louvre_tile.stl` is one 4.0 mm pitch cut
  out of their 800-style top shell and tiled nine times across the front. Their
  ribs are an *edge* treatment — each runs from the top face, over the corner,
  and dies into the front face — which is what makes it read as part of the
  shell rather than a window cut in the lid. Their top plate is 2.0 mm, the
  same as ours, so it grafts flush; the cover's own wedge chamfer is pocketed
  away underneath the band. Their slots are 1.0 mm wide on a 4.0 mm pitch and
  are cut **straight** (upright); here the whole band is **sheared 26° in the
  X–Z plane** (`louvre_slant`) so the ribs lean and read as the angled "//////"
  louvre of a real 65XE front. Set `louvre_slant = 0` for the source geometry
  exactly as wt808 drew it. The band sits directly over
  the Tang, and intake slots in the floor sit underneath it, giving a chimney
  past the standing board; upright slits around the rear flanks and floor slots
  under the rear bay vent the back half.

### How the boards are held

- The **Tang** stands on 1 mm rests. Tapered ribs behind the PCB at both ends, and
  in front of it at the HDMI end, reach 0.8–1.7 mm over the board, clear of the
  header strips (1.3 mm from the USB-C end, 1.9 mm from the HDMI end). At the USB-C
  end S1 and S2 sit too close to the corners for a front rib, so the USB-C
  connector in its opening is the front stop.
- The **CH9350** sits on four corner ledges. The end away from the USB block tucks
  under two sloped lips, small ridges on the side ribs squeeze it lightly, and two
  pads on the cover press on the mounting holes next to the USB block. If your
  module has parts at those two holes, set `ch_pad_r = 0.01` or cut the pads off.
- The **DB9 sockets** are mounted upside down (wide side of the D at the bottom),
  which leaves about 10 mm above them for pins that would otherwise hit the floor.
  They screw to the tray; the cover closes the top of their openings, so nothing
  has to bridge over them.
- The **case screws** clamp a 2 mm seat inside a boss in the tray. The cover's posts
  stop 0.2 mm short of the bosses, so tightening pulls the two shells together.

### Changing the model

Every dimension is a variable at the top of `tang_nano_20k_ch9350_case.scad`
(OpenSCAD). To make the STLs again:

```sh
for p in bottom top buttons fitcheck; do
  openscad -o stl/$p.stl -D "part=\"$p\"" tang_nano_20k_ch9350_case.scad
done
```

The parts `check_drop`, `check_tuck`, `check_db9`, `check_cover` and `check_closed`
intersect the case with models of the boards while they go in, while the cover comes
down, and once closed. All five must report an **empty** object, so run them after any
change.

The Tang positions come from Sipeed's STEP model of board rev 3921
(`dl.sipeed.com`, `TANG/Nano_20K/5_3D_file`). The CH9350 and DB9 dimensions do not come
from a model; the CH9350's mounting holes were scaled from photos.

## Credits

The ventilation louvre in this case is **transplanted geometry**, not a
reproduction:

> **Enclosure v1.12, Atari-Compatible eclaire Mini** — by **wt808**
> https://www.thingiverse.com/thing:3562690
> Licensed **CC BY-NC-SA** (Attribution — NonCommercial — ShareAlike)

`ref/louvre_tile.stl` is one 4.0 mm pitch of the vent comb cut out of that
work's `v1.12eclaire800top.stl`. **Changes made:** the source mesh was repaired
to watertight, sliced to a single pitch through the centre of a rib at each end
so it tiles, and trimmed in depth and height for this much smaller case; it is
then re-tiled and re-oriented by the script. See `ref/README.md`.

The rest of the styling — clamshell shells, wedge front, split ports, front
panel, branding — is drawn from scratch in OpenSCAD, but that does not matter
for licensing: because the tile is copied mesh, the whole enclosure is an
**Adapted Work** under CC BY-NC-SA and is licensed **CC BY-NC-SA 4.0 only**.
ShareAlike does not permit offering it under the repository's
`GPL-3.0-or-later` option as well, so that option does not extend to `case/`.
NonCommercial costs nothing extra here — the project as a whole is already
non-commercial because of the upstream Atari core (see the root `LICENSE`).

If you want the real thing for an eclaire board, go and print wt808's excellent
models rather than this one.

"Atari" and the Fuji mark are trademarks of Atari Interactive, Inc. The mark
here is a loose stylised approximation drawn in code, for personal use.
