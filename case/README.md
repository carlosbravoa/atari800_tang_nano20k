# 3D-printed case — Tang Nano 20K + CH9350

> **Licence — this directory only: CC BY-NC-SA 4.0.**
> The ventilation louvre is transplanted geometry from wt808's
> [Atari-Compatible eclaire Mini](https://www.thingiverse.com/thing:3562690)
> (CC BY-NC-SA), so this case is an **Adapted Work**. ShareAlike requires it to
> carry the same licence, which means the repository's `GPL-3.0-or-later`
> option does **not** apply to `case/`. See [Credits](#credits).

An Atari-styled clamshell enclosure for this project's hardware: a **Sipeed Tang
Nano 20K** plus a **CH9350 USB-host keyboard module**, wired as in the main
[README](../README.md) (one data wire to Pin 53, GND + 5 V, DB9 joysticks on
GPIO pins).

| | |
|---|---|
| ![closed](img/closed.png) | ![top](img/top_plan.png) |
| Front: Fuji, LED window, S1/S2 plunger holes, comb ribs over the edge | Top: the comb wraps the front edge; branding behind it |
| ![rear](img/rear.png) | ![section](img/section.png) |
| Rear: vent grill and flank slits | Cutaway (front at left): Tang on edge, jumpers, CH9350, DB9 bay |
| ![tray](img/tray.png) | ![fitcheck](img/fitcheck.png) |
| Tray with both boards dropped in | `fitcheck` — the front ends of both shells |
| ![right](img/right.png) | ![left](img/left.png) |
| Right: USB-C + microSD, dual USB-A (keyboard), DB9 | Left: HDMI and the other DB9 |
| ![cover](img/cover_inside.png) | ![louvre](img/louvre.png) |
| Cover underside: screw posts, CH9350 pads, lip bars, upper corner guides | Louvre close-up: ribs wrapping the front corner |
| ![buttons](img/buttons.png) | |
| S1/S2 plungers, three lengths | |

## The two ideas that make this work

**1. The Tang Nano stands on edge.** It sits upright behind the front panel with
its component side facing *forward*. That puts the status **LEDs and both
buttons on the front panel**, where you can see and reach them, and it turns the
GPIO headers sideways so the Dupont jumpers lie flat behind the board instead of
stacking up under the lid.

**2. It is a clamshell split through the connectors.** The parting line runs at
Z = 15 mm, which is *below the top of every connector that overhangs its board
edge* and *above the DB9 screw holes*, but below the top of the DB9 apertures. Every port opening is therefore a notch
that is open at the parting line, so **the boards go in from above** and the cover
closes over them. (The DB9 sockets go in first, sideways from inside the tray.)

## What changed in v2

- **The board drops in.** The v1 card slot was 3 mm wide, but the PCB plus the
  plastic strip of its pin headers is about 4 mm, and the HDMI notch was narrower
  than the HDMI connector. The openings now clear the connector bodies, and there
  is no slot.
- **HDMI opening.** 16 × 7.6 mm around the connector (v1: 14 mm), inside a
  22 × 12 mm pocket for the plug's grip, so the cable can seat fully. USB-C gets
  the same treatment.
- **No clamps.** Loose, tapered guides hold only the four bare PCB corners.
- **Buttons.** S1 and S2 are pressed by printed plungers instead of a finger
  through a deep hole.

## What's here

Print the **tray, the cover and the buttons** (plus a cheap test), all with **no
supports**:

```
case/
├── tang_nano_20k_ch9350_case.scad   # the parametric model (edit this)
├── stl/
│   ├── bottom.stl     # tray: corner guides, CH9350 seat, DB9 mounts, front
│   ├── top.stl        # cover: vents, branding, screw posts, corner guides
│   ├── buttons.stl    # S1/S2 plungers, three lengths, two of each
│   └── fitcheck.stl   # front ends of both shells — PRINT THIS FIRST
├── ref/
│   ├── louvre_tile.stl # THIRD-PARTY: one pitch of wt808's vent comb
│   └── README.md       # what it is, where it came from, what changed
└── img/               # rendered previews
```

Outer size: **≈ 60 × 97 × 31 mm**. The width is pinned by the Tang — its two
ends carry HDMI and USB-C, so both have to reach a side wall — and the depth is
the sum of the connector zone, the jumper stack, the CH9350 and the DB9 bay.

## ⚠️ Print `fitcheck.stl` first

`fitcheck` is the front end of the tray and of the cover, about a third of the
plastic. Print it with `buttons.stl`. Put a plunger in the **lower** hole from the
inside, flange inwards. Drop the Tang in **on edge, components forward, HDMI on
the left, S1 and the LEDs at the top**. Rest the second plunger in the half-hole on
top of the front wall, put the cover piece on, and check that

1. the board drops in without force and the cover closes with no gap,
2. the HDMI and USB-C cables seat fully, and the microSD card goes in,
3. the LEDs show in the window,
4. both buttons click and spring back. The plungers come in three lengths, marked
   with one, two or three notches on the switch end; start with two notches. Go
   shorter (one) if a switch stays pressed, longer (three) if it does not click.

Then adjust the variables at the top of the `.scad` (every dimension is one) and
print the real `bottom.stl` + `top.stl`.

`measure_sheet.py` regenerates `img/measure_sheet.png`, the annotated diagram of
every board dimension this model depends on — handy if you need to re-measure.

Every Tang position comes from **Sipeed's STEP model** of board rev 3921
(`dl.sipeed.com`, `TANG/Nano_20K/5_3D_file`), compared with photos of a real board:
buttons, LEDs, microSD, HDMI, USB-C, header strips and display connector. The
finished shells were also checked against that model, dropping the board in and
lowering the cover. The CH9350 and DB9 dimensions are not from a model; the CH9350's
mounting holes were scaled from photos of the module.

## Layout

Front to back: **front panel → Tang (upright) → jumper space → CH9350 → DB9 bay**.

- **Front panel** — Fuji logo, the 6-LED window, and the plungers for **S1**
  (high, on the LED line) and **S2** (low; opens the OSD).
- **Left wall** — HDMI, plus one DB9 in the rear bay.
- **Right wall** — USB-C and microSD merged into one stepped opening (so no
  fragile sliver of wall is left between them), the CH9350's **stacked dual
  USB-A** keyboard port, and the second DB9.
- **Rear wall** — ventilation grill only. Power comes in on USB-C and the
  GND / 5 V / Pin-53 links are internal jumpers, so nothing needs to leave the
  case.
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

### Assembly

1. Wire the two DB9 sockets. Push each one out through its side wall from inside
   the tray, wide side down and pins up, and screw it on.
2. Put the **S2 plunger** in the lower front hole from the inside, flange inwards.
   Drop in the **Tang** (on edge, components forward, S1 and the LEDs at the top).
   Tilt the **CH9350**, push its pin-header end under the two lips, then press the
   USB end down flat. Rest the **S1 plunger** in the half-hole on top of the front
   wall.
3. Plug the Dupont jumpers onto the Tang's headers — they point backwards into
   the open bay, so this is comfortable with the cover off.
4. Lower the **cover** straight down and fasten **5 × M3 × 10–12 mm
   self-tapping screws (head up to 6 mm) from underneath** — two at the front, one
   in the middle, two in the rear bay — into the posts moulded to the cover. Start
   all five loosely, then tighten them. Nothing shows on top.

   The middle post lands in the clear band between the jumper bay and the
   CH9350. That band is the only spot in the middle of the case where a post
   touches neither board, neither set of pins, nor the Dupont plugs; `gap_tj` is
   widened to 9 mm to make room for it, which is where ~5 mm of the case's depth
   goes.

Keep the pin + Dupont stack under ~18 mm behind the PCB (`jumper_len` is 17 mm).

### DB9 joystick ports — wiring & parts

You supply **two panel-mount female DB9 connectors** (solder-cup type) and four
M3 (or #4-40) screws + nuts. Mount each socket from the inside and wire its pins
to the GPIO header per the main
[README joystick table](../README.md#atari-db9-joystick):

```
DB9 pin 1 Up    DB9 pin 3 Left   DB9 pin 4 Right   DB9 pin 6 Fire   DB9 pin 8 GND
Joy1 -> pins 27 / 28 / 29 / 30 / 31     Joy2 -> pins 32 / 41 / 42 / 48 / 77
```

All active-low; no resistors (internal FPGA pull-ups). Don't wire pin 7 (+5 V).
Set `db9_enable = false` to drop both ports and shorten the case.

## Printing

The STLs are already the right way up (the cover is upside down on purpose), so
load them and do not rotate them.

| | |
|---|---|
| Material | PLA, or PETG if the case will sit somewhere hot |
| Layer height | 0.2 mm, 0.4 mm nozzle |
| Walls / top / bottom | 3 walls, 5 top layers, 4 bottom layers |
| Infill | 15 % |
| Supports | **off** |
| Brim | 5 mm for `buttons.stl`, none for the rest |

ABS warps on an open printer; avoid it unless yours is enclosed and ventilated.

The remaining bridges are short: the LED window (9 mm), the louvre slots, the
screw recesses and the lettering. PrusaSlicer reports no stability problem except
"long bridging extrusions" for the cover, which is the lettering's 0.6 mm deep
grooves.

## Regenerating the STLs

```sh
openscad -o stl/bottom.stl   -D 'part="bottom"'   tang_nano_20k_ch9350_case.scad
openscad -o stl/top.stl      -D 'part="top"'      tang_nano_20k_ch9350_case.scad
openscad -o stl/buttons.stl  -D 'part="buttons"'  tang_nano_20k_ch9350_case.scad
openscad -o stl/fitcheck.stl -D 'part="fitcheck"' tang_nano_20k_ch9350_case.scad
```

`part="assembly"`, `"section"` and `"closed"` are preview-only views.

`part="check_drop"`, `"check_tuck"`, `"check_db9"`, `"check_cover"` and
`"check_closed"` intersect the case with models of the boards, their connectors and
headers: while the Tang drops in, the CH9350 is tucked in, the DB9 sockets go in and
the cover comes down, and once closed. All five must report an **empty**
object; run them after changing any dimension.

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
