// =============================================================================
//  Atari-style console case for the Atari800 Tang Nano 20K port
//  Houses a Sipeed Tang Nano 20K + a CH9350 USB-host keyboard module,
//  wired as described in the project README (one data wire to Pin 53,
//  GND + 5V, DB9 joysticks on GPIO pins).
//
//  DESIGN NOTES
//  ------------
//  * The Tang Nano stands ON EDGE behind the front panel, component side
//    facing FORWARD.  The status LEDs and both buttons therefore live on the
//    front panel where you can see and reach them, and the GPIO headers point
//    backwards so the Dupont jumpers lie flat instead of stacking under a lid.
//  * CLAMSHELL: a bottom tray and a top cover meeting at a parting line that
//    runs THROUGH the connectors.  Every port opening is a notch open at that
//    parting line, so both boards drop straight in from above and the cover
//    closes over them.
//  * NO CLAMPS (v2): the Tang's four bare PCB corners sit in loose, tapered
//    guides - the lower two in the tray, the upper two in the cover. Nothing
//    touches the header strips, which reach the board's long edges.
//  * The front wall belongs to the tray up to the centre of S2, so both button
//    plungers are in place before the cover goes on.
//  * DERIVATIVE WORK - READ case/README.md BEFORE REUSING.
//    The louvre band on the front-top corner is TRANSPLANTED GEOMETRY: it tiles
//    case/ref/louvre_tile.stl, which is cut directly out of wt808's
//    "Atari-Compatible eclaire Mini" 800-style top shell (Thingiverse
//    thing:3562690, CC BY-NC-SA).  The surrounding styling - clamshell shells,
//    wedge front, split ports - is an homage drawn from scratch, but because
//    that tile is copied mesh, this case is an Adapted Work: it is licensed
//    CC-BY-NC-SA-4.0 ONLY, and the repository's GPL-3.0 option does NOT apply
//    to case/.  Attribution and the full terms are in case/README.md.
//
//  Board defaults are datasheet + measured values:
//     Tang Nano 20K PCB : 54.04 x 22.55 x ~1.6 mm
//     CH9350 module PCB : 49.6  x 20.5  x ~1.6 mm (stacked dual USB-A)
//
//  >>> READ case/README.md BEFORE PRINTING <<<
//  Print "fitcheck" first (the front end of the tray) plus the buttons, to
//  verify the guides, cutouts and button length against YOUR hardware.
//
//  PARTS (all print without supports):
//     openscad -D 'part="bottom"'   -o bottom.stl   <file>
//     openscad -D 'part="top"'      -o top.stl      <file>
//     openscad -D 'part="fitcheck"' -o fitcheck.stl <file>   (test first)
//     openscad -D 'part="buttons"'  -o buttons.stl  <file>   (3 lengths, 2 each)
//     openscad -D 'part="assembly"' ...                      (preview only)
// =============================================================================

part = "assembly";  // bottom | top | buttons | fitcheck | assembly |
                    // section | closed | check_drop | check_tuck | check_db9 |
                    // check_cover | check_closed
show_top = true;    // assembly preview: false drops the floating cover

$fn = 48;

// -----------------------------------------------------------------------------
//  BOARD DIMENSIONS  (measure yours and adjust)
// -----------------------------------------------------------------------------
tn_len    = 54.04;  // Tang Nano 20K length (HDMI end .. USB-C end) -> case X
tn_wid    = 22.55;  // Tang Nano 20K width  -> becomes HEIGHT (board stands up)
tn_th     = 1.6;    // PCB thickness
tn_r      = 2.54;   // corner radius (Sipeed drawing, board rev 3921)

ch_len    = 49.6;   // CH9350 length (X)
ch_wid    = 20.5;   // CH9350 width  (Y, lies flat)
ch_th     = 1.6;

// Board-local coordinates used throughout:
//   u = along the Tang's length, 0 at the HDMI end       -> X = tn_x0 + u
//   v = across the Tang's width, 0 at the S2 edge        -> Z = tn_z0 + v
// Facing the components with HDMI on the left, S1 and the LEDs are at the TOP and
// S2 is at the bottom. Every Tang position below comes from Sipeed's STEP model
// of board rev 3921 (dl.sipeed.com, TANG/Nano_20K/5_3D_file), where
//   u = 54.04 - x,  v = 22.57 - y,  height above the component face = z - 1.6
// and was compared with photos of a real board in the first print.

// -----------------------------------------------------------------------------
//  TANG NANO FEATURES
//  Each port has a through opening that clears the CONNECTOR BODY (so the board
//  can drop in) and a wider pocket in the outer face that clears the PLUG's
//  moulded grip (so the cable can seat fully).
// -----------------------------------------------------------------------------
port_lip    = 1.0;   // wall left behind the plug pockets

hdmi_w      = 15.0;  // HDMI type A body, across the board width (-> vertical)
hdmi_stand  = 6.6;   // how far the HDMI body stands off the component face
hdmi_over   = 2.35;  // how far it sticks out past the PCB end
hdmi_cl     = 0.5;   // clearance around the body
hdmi_plug_v = 22.0;  // pocket for the HDMI plug grip
hdmi_plug_d = 12.0;

usbc_w      = 9.0;   // USB-C body
usbc_stand  = 3.3;
usbc_over   = 1.63;
usbc_cl     = 0.4;   // in front of the body, which is the board's front stop
usbc_plug_v = 13.5;  // pocket for the USB-C plug grip
usbc_plug_d = 7.5;
sd_v        = 14.0;  // microSD opening; the cage is 12.7 wide, the card 11
sd_stand    = 2.5;   // depth of the opening behind the PIN face
sd_v_off    = 1.2;   // the slot sits towards the S1 / LED edge
sd_enable   = true;

hdr_len     = 50.8;  // 20-pin header strips on the pin face
hdr_w       = 2.54;
hdr_edge    = 1.14;  // pin row -> board edge, so the strip overhangs by 0.13
hdr_u0      = 1.9;   // strip starts here; it ends 1.34 from the USB-C end

fpc_u       = 11.1;  // display connector on the component face
fpc_len     = 23.5;
fpc_v       = 13.95;
fpc_wid     = 5.9;
fpc_h       = 2.1;

// Status LEDs: a 6-LED row on the component face, next to S1.
led_u       = 36.65;
led_u_len   = 8.15;
led_v       = 18.1;
led_v_wid   = 1.6;
led_cl      = 0.4;   // window margin around the row
led_enable  = true;

// S1 / S2: 3.2 mm in from the USB-C end, 4.1 mm in from opposite long edges. The
// board sits ~9 mm behind the panel (the HDMI body sets that gap), so each one is
// pressed by a loose printed plunger, trapped by a flange behind the panel.
btn_u       = 50.87;
btn1_v      = 18.49;  // S1 - high, on the LED line
btn2_v      = 4.08;   // S2 - low
btn_sw_h    = 2.55;   // height of the switch above the component face
btn_gap     = 0.8;    // free play between plunger and switch. Must exceed how far
                      // the board can move forward, or it holds the switch down
btn_d       = 5.0;    // plunger
btn_hole_d  = 5.5;
btn_stem_d  = 3.6;    // clears the USB-C body between the two switches
btn_flange  = 6.4;
btn_flange_t = 1.2;
btn_proud   = 2.2;    // stands out of the panel by more than the gap plus travel
btn_lengths = [-0.4, 0, 0.4];  // printed variants; notches mark them 1, 2, 3
btn_enable  = true;

jumper_len  = 17.0;   // pin header + Dupont plug reach behind the PCB

// -----------------------------------------------------------------------------
//  CH9350 : STACKED DUAL USB-A host port (keyboard), on its +X short end
// -----------------------------------------------------------------------------
usba_w      = 16.0;
usba_h      = 18.0;
usba_z_off  = -1.0;   // relative to the CH9350 PCB top
ch_stand    = 3.0;    // gap under the CH9350 (clears its underside solder)
// How it is held: the end away from the USB block tucks under two sloped lips,
// soft ridges take up the play at the sides, and two pads on the cover press on
// the mounting holes next to the USB block (all copper, no parts around them).
ch_cl_usb   = 0.3;    // play at the USB end...
ch_cl_end   = 0.2;    // ...and at the other end
ch_cl_side  = 0.35;
ch_ridge    = 0.3;    // crush ridges on the side ribs; 0.05 play is left
ch_lip      = 1.0;    // how far the lips reach over the PCB
ch_lip_w    = 3.8;    // stays clear of the pin header's plugs
ch_hole_u   = 13.8;   // mounting hole -> USB end of the PCB   (from photos of
ch_hole_v   = 2.75;   // mounting hole -> long edge             the module)
ch_pad_r    = 2.4;
ch_pad_gap  = 0.1;
ch_usb_out  = 8.0;    // the USB block sticks out this far past the PCB

// -----------------------------------------------------------------------------
//  DB9 JOYSTICK PORTS  (panel-mount female D-sub, one per side wall)
//  Mounted UPSIDE DOWN (wide side of the D at the bottom), because the sockets'
//  pins leave on that side and need the ~10 mm that is free above them. The
//  parting line crosses the aperture above its screw holes, so neither shell
//  needs a bridge. The sockets go in sideways from inside the tray, first.
// -----------------------------------------------------------------------------
db9_enable      = true;
db9_zone        = 33.0;   // rear bay depth (Y) reserved for the two sockets
db9_apt_w       = 18.5;
db9_apt_w2      = 16.2;
db9_apt_h       = 11.0;
db9_screw_pitch = 24.99;
db9_screw_d     = 3.2;
db9_body_depth  = 14.0;   // inward protrusion (clearance reference; not printed)
db9_z           = 12.0;   // aperture centre height; screw holes stay in the tray

// -----------------------------------------------------------------------------
//  CASE BODY
// -----------------------------------------------------------------------------
wall       = 2.4;
wall_front = 3.0;   // thicker: carries the LED window, buttons and logo,
                    // and gives the front wedge something to bite into
floor_th   = 2.0;
top_th     = 2.0;
clear      = 0.5;   // fit clearance around the boards, per side
conn_gap   = 2.2;   // slack between the front wall and the deepest connector
gap_tj     = 9.0;   // gap between the jumper stack and the CH9350. Wide
                    // enough to land the middle cover screw in it: that band is
                    // the only spot in the middle of the case where a post
                    // touches neither board, neither set of pins, nor the
                    // Dupont plugs.
gap_jd     = 2.0;   // gap between the CH9350 and the DB9 bay
head_gap   = 3.0;   // clear space above the tallest internal item
fillet     = 3.0;   // outer vertical corner radius
base_cham  = 1.2;   // chamfer around the bottom edge

// Front wedge: a 45-degree chamfer along the front-top edge. Its leg must stay
// below top_th + wall_front so it cannot eat through the front wall and open a
// slot into the cavity (that bug made the first version look broken).
front_wedge = 4.5;
wedge_inset = -2.0;  // negative = run the chamfer past the rounded corners

// Parting line height (absolute Z). Must sit ABOVE the DB9 screw holes and BELOW
// the top of every port opening (so the boards and sockets can descend past the
// tray walls).
split_z   = 15.0;
split_gap = 0.15;   // gap where the front wall rises past the cover's sides

// Corner guides for the Tang. The PCB corners are rounded, so the board rests on
// pads further in. The guides stay clear of the header strips behind the board
// (1.6 mm from each end) and of the pin solder and S1/S2 in front (2 mm).
rest_h    = 1.0;    // board edge above the floor
rest_len  = 3.5;    // rest pads, starting where the rounded corner ends
guide_f   = 0.3;    // play in front of the PCB
guide_b   = 0.4;    // play behind it
guide_t   = 1.6;
guide_f_in  = 1.7;  // front rib, HDMI end only: at the USB-C end S1 and S2 are in
guide_f_h   = 3.2;  // the way, and the USB-C body in its opening is the stop
guide_f_tap = 1.0;  // taper at the mouth
guide_b_tap = 0.5;
guide_b_hdmi = 1.3; // rear ribs: reach over the PCB end, short of the header strip
guide_b_usb  = 0.8;
guide_b_h    = 3.2; // stays off the microSD cage in the cover...
guide_b_h_lo = 4.5; // ...which leaves more room below it, in the tray
top_play  = 0.6;    // play above the board (the header strip overhangs 0.27)

lip_h     = 2.5;    // parting-line lip on the cover
lip_t     = 1.2;
lip_cl    = 0.35;

// Shell screws: M3, driven UP from underneath into posts moulded to the cover,
// so nothing shows on top. Two at the front, one mid-case, two in the rear bay.
screw_enable  = true;
screw_pilot_d = 2.6;
screw_clear_d = 3.4;
screw_head_d  = 6.4;
screw_head_h  = 2.6;
screw_seat    = 2.0;   // solid material the head clamps against
screw_gap     = 0.2;   // post stops short, so the screw pulls the shells together
screw_boss_r  = 4.6;
post_flat     = 2.4;   // bore axis -> flat, on the posts next to the Tang
screw_bite    = 14.0;  // depth of the pilot bore: any M3 x 10-16 fits, and it
                       // ends below the louvre
post_r        = 2.9;   // leaves 1.6 mm of meat around the pilot bore, and stays
                       // clear of the Tang's front face and the DB9 bodies

// -----------------------------------------------------------------------------
//  VENTILATION
// -----------------------------------------------------------------------------
// Louvre: TRANSPLANTED GEOMETRY, not a reproduction.
// case/ref/louvre_tile.stl is one 4.0 mm pitch of the vent comb cut straight
// out of wt808's 800-style top shell (v1.12eclaire800top.stl), sliced through
// the centre of a rib at each end so it tiles seamlessly. Their top plate is
// 2.0 mm, the same as ours, so it grafts flush: the tile carries their plate,
// their slot and their front-edge corner, and the cover's own wedge chamfer is
// pocketed away underneath it. Slots are 1.0 mm wide on a 4.0 mm pitch and run
// straight (perpendicular to the edge) - the oblique look in the reference
// renders is perspective, not geometry.
//
// The band sits on the FRONT-top corner, directly over the Tang, so it vents
// where the FPGA's heat is; intake slots in the floor sit underneath it.
//
// This tile is a derivative of a CC BY-NC-SA work - see case/README.md.
vent_enable   = true;
louvre_tiles  = 9;       // 9 x 4 mm = 36 mm of comb
louvre_pitch  = 4.0;     // measured from the source mesh
tile_x0       = -56.710; // the tile's own origin, for the transform
tile_ymax     = 467.978;
tile_depth    = 12.078;
tile_height   = 6.000;

// Slant. The source comb is cut with straight, upright slots; this shears the
// grafted band in the X-Z plane so the ribs lean, giving the angled "//////"
// louvre of a real 65XE front. The shear is applied about the cover's top
// surface, so the top face stays flat and only the depth of the band leans.
// 0 = the source geometry exactly as wt808 drew it.
louvre_slant  = 26;      // degrees off vertical
louvre_shear  = tan(louvre_slant);

side_vent_enable = true;  // upright slits around the cover's rear flanks
side_vent_w      = 1.8;
side_vent_pitch  = 4.4;
side_vent_h      = 6.5;
side_vent_z      = 4.5;   // above the parting line

floor_vent_enable = true; // slots in the tray floor, under the rear bay

// -----------------------------------------------------------------------------
//  BRANDING
// -----------------------------------------------------------------------------
brand_enable = true;      // "ATARI 800" engraved in the cover
brand_size   = 7.0;
brand_depth  = 0.6;
brand_w      = 52.0;      // frame around it
brand_h      = 13.0;
brand_line   = 0.8;
stencil      = 0.9;       // bars that tie the letters' islands to the cover

logo_enable  = true;      // Fuji mark on the FRONT panel, left of the LEDs
logo_w       = 14.0;
logo_h       = 11.0;
logo_cx      = 15.0;
logo_cz      = 8.0;
logo_depth   = 0.8;

// =============================================================================
//  DERIVED GEOMETRY
// =============================================================================
// ---- X: pinned by the Tang, whose two ends carry HDMI and USB-C ----
inner_x = tn_len + 2*clear;
out_x   = inner_x + 2*wall;
tn_x0   = wall + clear;                        // board's -X (HDMI) end

// ---- Y: front wall -> connectors -> PCB -> jumpers -> CH9350 -> DB9 bay ----
conn_zone = hdmi_stand + conn_gap;             // deepest forward-facing part
tn_y0   = wall_front + conn_zone;              // component (front) face
tn_y1   = tn_y0 + tn_th;                       // pin face
jump_y  = tn_y1 + jumper_len;
ch_y0   = jump_y + gap_tj;
ch_y1   = ch_y0 + ch_wid;
bay_y0  = ch_y1 + gap_jd;
bay_y1  = bay_y0 + db9_zone;
out_y   = bay_y1 + wall;

// ---- Z ----
boss_z  = screw_head_h + screw_seat;           // top of the screw bosses
tn_z0   = floor_th + rest_h;                   // lower board edge
tn_z1   = tn_z0 + tn_wid;                      // upper board edge
ch_z0   = floor_th + ch_stand;
ch_top  = ch_z0 + ch_th;
usba_z0 = ch_top + usba_z_off;
split_f = tn_z0 + btn1_v;                      // front wall / cover joint
inner_z = max(tn_z1, usba_z0 + usba_h) + head_gap;
out_z   = inner_z + top_th;

function ux(u) = tn_x0 + u;
function vz(v) = tn_z0 + v;
function ch_x0() = out_x - wall - ch_cl_usb - ch_len;   // USB stack against +X wall

// The middle cover screw sits in the clear band between the jumper bay and the
// CH9350, on the case centreline.
scr_mid_y = jump_y + 4.7;
// The front pair stands between the front wall and the Tang, in the stretch
// between the HDMI body and the light path of the LEDs, clear of the display
// connector behind it.
scr_front_y = wall_front + 3.2;

// Louvre band placement: centred on the case, clear of the S2 button.
louvre_w  = louvre_tiles * louvre_pitch;
louvre_bx = (out_x - louvre_w)/2;

tn_vc = tn_z0 + tn_wid/2;                      // board's vertical centre
ch_cy = ch_y0 + ch_wid/2;
db9_y = (bay_y0 + bay_y1)/2;

// Shell screws: two in front of the Tang, one mid-case, two in the rear bay,
// clear of the DB9 bodies.
scr_pts = [[17.2,        scr_front_y],
           [35.5,        scr_front_y],
           [out_x/2,     scr_mid_y],
           [out_x*0.37,  bay_y0 + 6.8],
           [out_x*0.63,  bay_y0 + 6.8]];

// =============================================================================
//  HELPERS
// =============================================================================
module rrect(sx, sy, sz, r) {
    hull() for (mx = [r, sx-r], my = [r, sy-r])
        translate([mx, my, 0]) cylinder(h = sz, r = r);
}

module front_wedge_cut() {
    if (front_wedge > 0) {
        s = front_wedge * sqrt(2);
        translate([out_x/2, 0, out_z]) rotate([45, 0, 0])
            cube([out_x - 2*wedge_inset, s, s], center = true);
    }
}

// Outer solid of the whole closed case; each shell is a Z slice of this.
module shell_solid() {
    c = base_cham;
    difference() {
        union() {
            translate([0, 0, c]) rrect(out_x, out_y, out_z - c, fillet);
            if (c > 0) hull() {              // 45 degrees, so it needs no support
                translate([c, c, 0]) rrect(out_x - 2*c, out_y - 2*c, 0.01, fillet - c);
                translate([0, 0, c]) rrect(out_x, out_y, 0.01, fillet);
            }
        }
        front_wedge_cut();
    }
}

// Interior cavity (front wall is thicker than the rest).
module cavity() {
    translate([wall, wall_front, floor_th])
        cube([inner_x, out_y - wall_front - wall, out_z]);
}

module slab(z0, z1) { translate([-2, -2, z0]) cube([out_x+4, out_y+4, z1-z0]); }

// Stepped parting line: the front wall stays with the tray up to split_f, along
// with the short returns between it and the HDMI / USB-C openings (thin prongs if
// they hung from the cover).
module front_step(g = 0) {
    h = split_f - split_z + 1;
    translate([-2, -2, split_z - 1]) cube([out_x + 4, wall_front + 2 + g, h]);
    translate([-2, -2, split_z - 1])
        cube([wall + 2 + g, tn_y0 - hdmi_stand - hdmi_cl + 2 + g, h]);
    translate([out_x - wall - g, -2, split_z - 1])
        cube([wall + 2 + g, tn_y0 - usbc_stand - usbc_cl + 2 + g, h]);
}
module tray_zone()  { slab(-1, split_z); front_step(); }
module cover_zone() {
    difference() { slab(split_z, out_z + 1); front_step(split_gap); }
}

// The grafted band: tiles of wt808's comb, flipped and laid along our
// front-top corner. rotate([180,0,0]) turns their outer top face (z=0, material
// above) into ours (material below out_z) and swings their rear edge round to
// our front edge.
module louvre_band() {
    multmatrix([[1,0,louvre_shear,-louvre_shear*out_z],[0,1,0,0],[0,0,1,0]])
    translate([louvre_bx, 0, out_z])
        rotate([180, 0, 0])
            translate([-tile_x0, -tile_ymax, 0])
                for (i = [0 : louvre_tiles - 1])
                    translate([i * louvre_pitch, 0, 0])
                        import("ref/louvre_tile.stl", convexity = 8);
}

// The hole the band drops into. Held back 0.1 mm on every buried face so the
// cover's own material overlaps the graft instead of merely touching it.
module louvre_pocket() {
    multmatrix([[1,0,louvre_shear,-louvre_shear*out_z],[0,1,0,0],[0,0,1,0]])
    translate([louvre_bx + 0.1, -2, out_z - tile_height + 0.1])
        cube([louvre_w - 0.2, 2 + tile_depth - 0.1, tile_height + 2]);
}

// Upright slits around the cover's rear flanks (kept behind the port cluster).
module side_vents() {
    z0 = split_z + side_vent_z;
    y0 = ch_cy + usba_w/2 + 2.4;                   // clear of the USB-A opening
    y1 = out_y - fillet - 4;
    n  = floor((y1 - y0) / side_vent_pitch);
    for (i = [0 : n]) {
        yy = y0 + i*side_vent_pitch;
        translate([-1, yy, z0])            cube([wall + 2, side_vent_w, side_vent_h]);
        translate([out_x - wall - 1, yy, z0]) cube([wall + 2, side_vent_w, side_vent_h]);
    }
    nx = floor((out_x - 2*(fillet + 5)) / side_vent_pitch);
    for (i = [0 : nx])
        translate([fillet + 5 + i*side_vent_pitch, out_y - wall - 1, z0])
            cube([side_vent_w, wall + 2, side_vent_h]);
}

// Atari "Fuji" mark (stylised: centre bar + two flaring prongs on a base).
module fuji_2d() {
    d = 11; H = 15; Ri = d; Ro = d + H; off = 15; hw = 6.0; cw = 3.0;
    intersection() {
        union() {
            translate([-cw/2, 0]) square([cw, H]);
            for (s = [-1, 1]) {
                ac = 90 + s*off;
                intersection() {
                    difference() {
                        translate([0, -d]) circle(Ro);
                        translate([0, -d]) circle(Ri);
                    }
                    polygon([[0, -d],
                             [Ro*1.5*cos(ac - hw), -d + Ro*1.5*sin(ac - hw)],
                             [Ro*1.5*cos(ac + hw), -d + Ro*1.5*sin(ac + hw)]]);
                }
            }
            translate([0, 1.1]) square([2*Ro*cos(90 - off - hw) + 1, 2.2], center = true);
        }
        translate([-Ro*1.5, 0]) square([Ro*3, H*1.3]);
    }
}

// Fuji debossed into the FRONT panel (stands upright in the XZ plane).
module front_fuji_cut() {
    if (logo_enable)
        translate([logo_cx, logo_depth, logo_cz]) rotate([90, 0, 0])
            linear_extrude(logo_depth + 0.2)
                resize([logo_w, logo_h], auto = true) fuji_2d();
}

// Lines only, no sunken panel: the cover prints on this face, and a panel would
// be a wide bridge. The bars leave no loose islands on the first layer.
module brand_cut() {
    by = (tile_depth + out_y)/2;  // centred in the plain area behind the louvre
    translate([out_x/2, by, out_z - brand_depth]) linear_extrude(brand_depth + 1) {
        difference() {
            offset(r = 1.2) square([brand_w - 2.4, brand_h - 2.4], center = true);
            offset(r = 1.2 - brand_line)
                square([brand_w - 2.4, brand_h - 2.4], center = true);
            for (x = [-brand_w/4, brand_w/4])
                translate([x, 0]) square([stencil, brand_h + 2], center = true);
        }
        brand_2d();
    }
}

// Letter, advance width (Liberation Sans Bold, in em), stencil bar:
// 0 none, 1 lower half, 2 full height
brand_glyphs = [["A", .722, 1], ["T", .611, 0], ["A", .722, 1], ["R", .722, 1],
                ["I", .278, 0], [" ", .278, 0], ["8", .556, 2], ["0", .556, 2],
                ["0", .556, 2]];
function brand_x(i) = i == 0 ? 0 : brand_x(i - 1) + brand_glyphs[i - 1][1];

module brand_2d() {
    em = brand_size*1.39;  n = len(brand_glyphs);
    for (i = [0 : n - 1]) {
        g = brand_glyphs[i];
        translate([(brand_x(i) + g[1]/2 - brand_x(n)/2)*em, -brand_size/2]) difference() {
            text(g[0], size = brand_size, font = "Liberation Sans:style=Bold", halign = "center");
            if (g[2] > 0)
                translate([-stencil/2, -1])
                    square([stencil, g[2] == 1 ? brand_size*0.62 + 1 : brand_size + 2]);
        }
    }
}

// D-sub DB9 cutout built along +X (depth d), centred on local Y=0, Z=0.
module db9_shape(d) {
    hull() {
        translate([0, -db9_apt_w/2,  -db9_apt_h/2])    cube([d, db9_apt_w, 1]);
        translate([0, -db9_apt_w2/2, db9_apt_h/2 - 1]) cube([d, db9_apt_w2, 1]);
    }
    for (s = [-1, 1])
        translate([0, s*db9_screw_pitch/2, 0]) rotate([0, 90, 0])
            cylinder(h = d, d = db9_screw_d);
}

// =============================================================================
//  PORT CUTOUTS
//  One module, subtracted from BOTH shells. Each shell keeps only the part in
//  its own Z range, so every opening straddling `split_z` is halved - which is
//  exactly what lets the boards drop in from above.
// =============================================================================
module port_cuts() {
    // ---- Tang HDMI : -X wall ----
    hz = tn_vc;
    translate([-1, tn_y0 - hdmi_stand - hdmi_cl, hz - hdmi_w/2 - hdmi_cl])
        cube([wall + 2, hdmi_stand + 2*hdmi_cl, hdmi_w + 2*hdmi_cl]);
    translate([-1, tn_y0 - hdmi_stand/2 - hdmi_plug_d/2, hz - hdmi_plug_v/2])
        cube([wall - port_lip + 1, hdmi_plug_d, hdmi_plug_v]);

    // ---- Tang USB-C + microSD : +X wall, merged into one opening so no
    //      fragile sliver of wall is left between them ----
    translate([out_x - wall - 1, tn_y0 - usbc_stand - usbc_cl, tn_vc - usbc_w/2 - 0.6])
        cube([wall + 2, usbc_stand + usbc_cl + tn_th + 0.5, usbc_w + 1.2]);
    translate([out_x - wall + port_lip, tn_y0 - usbc_stand/2 - usbc_plug_d/2,
               tn_vc - usbc_plug_v/2])
        cube([wall, usbc_plug_d, usbc_plug_v]);
    if (sd_enable)
        translate([out_x - wall - 1, tn_y0 + 0.4, tn_vc + sd_v_off - sd_v/2])
            cube([wall + 2, tn_th + sd_stand + 0.6, sd_v]);

    // ---- CH9350 stacked dual USB-A : +X wall ----
    translate([out_x - wall - 1, ch_cy - usba_w/2, usba_z0])
        cube([wall + 2, usba_w, usba_h]);

    // ---- Tang status LEDs : window across the tray / cover joint ----
    if (led_enable)
        translate([ux(led_u) - led_cl, -1, vz(led_v) - led_cl])
            cube([led_u_len + 2*led_cl, wall_front + 2, led_v_wid + 2*led_cl]);

    // ---- S1 / S2 : plunger holes ----
    if (btn_enable)
        for (v = [btn1_v, btn2_v])
            translate([ux(btn_u), wall_front + 0.5, vz(v)]) rotate([90, 0, 0])
                cylinder(h = wall_front + 2, d = btn_hole_d);

    // ---- DB9 joystick ports : both side walls, rear bay ----
    if (db9_enable) {
        translate([-1, db9_y, db9_z]) db9_shape(wall + 2);
        translate([out_x - wall - 1, db9_y, db9_z]) db9_shape(wall + 2);
    }
}

// =============================================================================
//  INTERNAL FURNITURE  (added AFTER the cavity is cut, or it gets erased)
// =============================================================================
// One guide rib, extruded along +X. `y` is the face towards the PCB and `dir`
// points away from it; the mouth is tapered at the top.
module guide_rib(len, y, dir, h, tap) {
    rotate([90, 0, 90]) linear_extrude(len)
        polygon([[y + dir*guide_t, 0], [y, 0], [y, h - tap],
                 [y + dir*tap, h], [y + dir*guide_t, h]]);
}

// Guides at both ends, standing on the plane z = 0. `base` is where the board
// edge sits, `hr` the height of the rear rib at the USB-C end.
module corner_guides(base, hr) {
    b = 0.5;                                       // buried in the wall
    lf = b + clear + guide_f_in;
    lh = b + clear + guide_b_hdmi;
    lu = b + clear + guide_b_usb;
    translate([wall - b, 0, 0]) {
        guide_rib(lf, tn_y0 - guide_f, -1, base + guide_f_h, guide_f_tap);
        guide_rib(lh, tn_y1 + guide_b, 1, base + guide_b_h, guide_b_tap);
    }
    translate([out_x - wall + b - lu, 0, 0])
        guide_rib(lu, tn_y1 + guide_b, 1, base + hr, guide_b_tap);
}

module tang_guides() {
    translate([0, 0, floor_th - 0.5]) corner_guides(rest_h + 0.5, guide_b_h_lo);
    // rests, under the PCB only: the header strip hangs lower
    for (x = [ux(tn_r), out_x/2 - 4, ux(tn_len - tn_r - rest_len)])
        translate([x, tn_y0 - 0.5, floor_th - 0.5])
            cube([x == out_x/2 - 4 ? 8 : rest_len, tn_th + 0.1, rest_h + 0.5]);
}

// CH9350 seat: a ledge under each corner, side ribs with a crushable ridge, and
// two end stops whose sloped lips hold the board down. That end goes in first,
// tilted, then the USB end is lowered. The +X end is located by the case wall.
module ch9350_seat() {
    x0 = ch_x0();  c = 5;  t = 1.6;  cl = ch_cl_side;
    z0 = floor_th - 0.5;
    hl = ch_z0 - z0;                 // ledge
    hr = hl + ch_th + 1.4;           // rib
    for (s = [0, 1]) translate([0, ch_cy, 0]) mirror([0, s, 0])
        translate([0, -ch_wid/2, 0]) {
            for (x = [x0, x0 + ch_len - c]) {
                translate([x, -cl - t, z0]) cube([c, 1.5 + cl + t, hl]);
                translate([x, -cl - t, z0]) cube([c, t, hr]);
                // crush ridge, stopping short of the top so the board finds its way in
                translate([x + c/2, -cl, z0]) linear_extrude(hr - 1.2)
                    polygon([[-0.6, -0.1], [0, ch_ridge], [0.6, -0.1]]);
            }
            // end stop with its lip: 45 degrees underneath, so no support
            translate([0, -cl - t, 0]) rotate([90, 0, 0]) mirror([0, 0, 1])
                linear_extrude(cl + t + ch_lip_w) {
                    xf = x0 - ch_cl_end;  o = ch_cl_end + ch_lip;
                    polygon([[xf - t, z0], [xf, z0], [xf, ch_top], [xf + o, ch_top + o],
                             [xf + o, ch_top + o + 0.8], [xf - t, ch_top + o + 0.8]]);
                }
        }
}

// Pads on the cover that hold down the USB end of the CH9350.
module ch9350_pads() {
    z = ch_top + ch_pad_gap;
    for (v = [ch_hole_v, ch_wid - ch_hole_v])
        translate([ch_x0() + ch_len - ch_hole_u, ch_y0 + v, z])
            cylinder(h = inner_z - z + 0.6, r = ch_pad_r);
}

// =============================================================================
//  BOTTOM TRAY
// =============================================================================
module bottom() {
    union() {
        difference() {
            intersection() { shell_solid(); tray_zone(); }
            cavity();
            port_cuts();
            front_fuji_cut();
            screw_holes();
            if (floor_vent_enable) {
                for (i = [0 : 2])   // intake directly under the Tang's bay
                    translate([out_x*0.25, tn_y1 + 3.5 + i*4.4, -1])
                        cube([out_x*0.5, 2.2, floor_th + 2]);
                for (i = [0 : 3])   // behind the rear screw bosses
                    translate([out_x*0.2, bay_y0 + 12.8 + i*4.4, -1])
                        cube([out_x*0.6, 2.2, floor_th + 2]);
            }
        }
        // furniture, added after the cavity so it survives
        difference() {
            union() {
                tang_guides();
                ch9350_seat();
                if (screw_enable)
                    intersection() {
                        for (p = scr_pts) translate([p[0], p[1], floor_th - 0.5])
                            cylinder(h = boss_z - floor_th + 0.5, r = screw_boss_r);
                        // the front pair is cut flat, clear of the Tang's solder
                        for (y = [[1, tn_y0 - 2.0], [tn_y1 + 1, out_y - 1]])
                            translate([1, y[0], 0]) cube([out_x - 2, y[1] - y[0], 10]);
                    }
            }
            port_cuts();
            screw_holes();
        }
    }
}

// Counterbore from below, then the clearance hole through the seat. The first
// two 0.2 mm layers of the seat close in as straight bridges, so it prints
// without support.
module screw_holes() {
    if (screw_enable) for (p = scr_pts) translate([p[0], p[1], 0]) {
        c = screw_clear_d;
        translate([0, 0, -1]) cylinder(h = screw_head_h + 1, d = screw_head_d);
        intersection() {
            translate([0, 0, -1]) cylinder(h = 10, d = screw_head_d);
            translate([-screw_head_d, -c/2, 0]) cube([2*screw_head_d, c, screw_head_h + 0.2]);
        }
        translate([-c/2, -c/2, 0]) cube([c, c, screw_head_h + 0.4]);
        cylinder(h = split_z, d = c);
    }
}

// =============================================================================
//  TOP COVER
// =============================================================================
module top() {
    union() {
        difference() {
            intersection() { shell_solid(); cover_zone(); }
            // hollow the cover interior, leaving the top plate
            translate([wall, wall_front, split_z - 1])
                cube([inner_x, out_y - wall_front - wall, inner_z - split_z + 1]);
            port_cuts();
            if (vent_enable) louvre_pocket();
            if (side_vent_enable) side_vents();
            if (brand_enable) brand_cut();
        }
        // The transplanted louvre band, dropped into its pocket.
        if (vent_enable) louvre_band();
        // Everything below is added AFTER the hollow so it survives, and each
        // piece overlaps solid cover material so the result stays manifold.
        difference() {
            union() { lip_bars(); cover_guides(); posts(); ch9350_pads(); }
            port_cuts();
            if (screw_enable)
                for (p = scr_pts)
                    translate([p[0], p[1], floor_th - 1])
                        cylinder(h = boss_z + screw_bite - floor_th + 1, d = screw_pilot_d);
        }
    }
}

// Alignment lips on the FRONT and REAR walls only: the Tang needs the room at
// the sides, which are located by the port openings and the screws instead.
module lip_bars() {
    x0 = wall + 5;
    // front: between the HDMI body and the LED window
    xf = ux(12);
    translate([xf, wall_front, split_f]) lip_bar(ux(led_u) - led_cl - 1.5 - xf);
    // rear: between the two DB9 sockets
    xr = db9_enable ? wall + db9_body_depth + 1 : x0;
    translate([out_x - xr, out_y - wall, split_z]) rotate([0, 0, 180])
        lip_bar(out_x - 2*xr);
}

// One lip against a wall whose inner face is y = 0. It grows out of the cover's
// wall at 45 degrees, so it prints without support.
module lip_bar(len) {
    y1 = lip_cl;  y2 = lip_cl + lip_t;
    rotate([90, 0, 90]) linear_extrude(len)
        polygon([[-0.6, 0], [y1, 0], [y1, -lip_h], [y2, -lip_h],
                 [y2, 0.6], [0, 0.6 + y2], [-0.6, 0.6 + y2]]);
}

// The tray's corner guides, upside down, for the Tang's upper corners.
module cover_guides() {
    translate([0, 0, inner_z + 0.5]) mirror([0, 0, 1])
        corner_guides(inner_z + 0.5 - tn_z1 - top_play, guide_b_h);
}

// Screw posts reaching down to just above the tray's screw bosses. The front pair
// is flat towards the Tang's display connector, the middle one towards the
// Dupont plugs, whose wires need the room to bend.
module posts() {
    z = boss_z + screw_gap;
    if (screw_enable) difference() {
        for (p = scr_pts)
            translate([p[0], p[1], z]) cylinder(h = inner_z - z + 0.6, r = post_r);
        translate([0, scr_front_y + post_flat, z - 1])
            cube([out_x, tn_y0 - scr_front_y, inner_z - z + 1]);
        translate([0, scr_mid_y - post_flat - 5, z - 1])
            cube([out_x, 5, inner_z - z + 1]);
    }
}

// =============================================================================
//  BUTTON PLUNGERS  (printed standing on the front face)
// =============================================================================
btn_back = tn_y0 - btn_sw_h - btn_gap - wall_front;   // panel -> switch

module plunger(extra = 0, notches = 0) {
    // the cone seats on the hole's inner rim, btn_proud out of the panel
    f = wall_front + btn_proud + (btn_flange - btn_hole_d)/2;
    tip = wall_front + btn_proud + btn_back + extra;
    difference() {
        union() {
            cylinder(h = f + 0.01, d = btn_d);
            // 45-degree underside, so the flange needs no support
            translate([0, 0, f - (btn_flange - btn_d)/2])
                cylinder(h = (btn_flange - btn_d)/2, d1 = btn_d, d2 = btn_flange);
            translate([0, 0, f]) cylinder(h = btn_flange_t, d = btn_flange);
            translate([0, 0, f]) cylinder(h = tip - f, d = btn_stem_d);
        }
        // length mark, in the end that meets the switch
        for (i = [0 : 1 : notches - 1])
            translate([-3, (i - (notches - 1)/2)*1.2 - 0.25, tip - 0.4])
                cube([6, 0.5, 1]);
    }
}

module buttons() {
    for (i = [0 : len(btn_lengths) - 1], j = [0, 1])
        translate([i*11, j*11, 0]) plunger(btn_lengths[i], i + 1);
}

// =============================================================================
//  FIT-CHECK  (the front end of BOTH shells: guides, every Tang opening, LED
//  window and button holes, for a fraction of the plastic)
// =============================================================================
module fitcheck() {
    d = tn_y1 + 8;
    intersection() { bottom(); translate([-2, -2, -1]) cube([out_x + 4, d + 2, out_z]); }
    translate([0, 2*d + 8, out_z]) rotate([180, 0, 0])
        intersection() { top(); translate([-2, -2, -1]) cube([out_x + 4, d + 2, out_z + 2]); }
}

// =============================================================================
//  PREVIEWS
// =============================================================================
// Boards with their real protrusions. `up` stretches every box upwards (or
// downwards if negative), which gives the volume swept during assembly.
module gbox(x, y, z, sx, sy, sz, up) {
    translate([x, y, z + min(up, 0)]) cube([sx, sy, sz + abs(up)]);
}

module tang_ghost(up = 0) {
    color([0.10, 0.55, 0.20]) hull()
        for (u = [tn_r, tn_len - tn_r], v = [tn_r, tn_wid - tn_r], z = [0, up])
            translate([ux(u), tn_y1, vz(v) + z]) rotate([90, 0, 0])
                cylinder(h = tn_th, r = tn_r);
    color([0.75, 0.75, 0.78]) {
        gbox(tn_x0 - hdmi_over, tn_y0 - hdmi_stand, tn_vc - hdmi_w/2,
             11.9, hdmi_stand, hdmi_w, up);
        gbox(tn_x0 + tn_len + usbc_over - 7.6, tn_y0 - usbc_stand, tn_vc - usbc_w/2,
             7.6, usbc_stand, usbc_w, up);
        // microSD cage, and a card sticking out of it
        gbox(tn_x0 + tn_len - 12.65, tn_y1, tn_vc + sd_v_off - 6.35, 12.05, 0.9, 12.7, up);
        gbox(tn_x0 + tn_len - 5, tn_y1 + 0.1, tn_vc + sd_v_off - 5.5, 7.5, 0.8, 11, up);
    }
    color([0.9, 0.9, 0.85]) {
        for (v = [btn1_v, btn2_v]) {
            gbox(ux(btn_u) - 2.3, tn_y0 - 1.9, vz(v) - 1.6, 4.6, 1.9, 3.2, up);
            gbox(ux(btn_u) - 1, tn_y0 - btn_sw_h, vz(v) - 0.6, 2, btn_sw_h, 1.2, up);
        }
        gbox(ux(fpc_u), tn_y0 - fpc_h, vz(fpc_v), fpc_len, fpc_h, fpc_wid, up);
    }
    color([0.9, 0.2, 0.2])
        gbox(ux(led_u), tn_y0 - 0.65, vz(led_v), led_u_len, 0.65, led_v_wid, up);
    for (v = [hdr_edge, tn_wid - hdr_edge]) {
        color([0.12, 0.12, 0.12])                         // strip + Dupont plugs
            gbox(ux(hdr_u0), tn_y1, vz(v) - hdr_w/2, hdr_len, jumper_len, hdr_w, up);
        color([0.8, 0.8, 0.8])                            // header solder
            gbox(ux(hdr_u0) + 0.4, tn_y0 - 1.4, vz(v) - 0.9, hdr_len - 0.8, 1.4, 1.8, up);
    }
}

module ch_ghost(up = 0) {
    color([0.20, 0.20, 0.75]) gbox(ch_x0(), ch_y0, ch_z0, ch_len, ch_wid, ch_th, up);
    color([0.75, 0.75, 0.78])
        gbox(ch_x0() + ch_len - 9.2, ch_cy - 7.25, ch_top, 9.2 + ch_usb_out, 14.5, 16, up);
    color([0.8, 0.15, 0.15])                              // DIP switches
        gbox(ch_x0() + ch_len - 40, ch_cy - 7.6, ch_top, 11.3, 15.2, 6, up);
    color([0.12, 0.12, 0.12])                             // pin header + plugs
        gbox(ch_x0() + ch_len - 43.7, ch_cy - 6.35, ch_top, 2.6, 12.7, 17, up);
}

module db9_ghost(up = 0) {
    if (db9_enable) color([0.3, 0.3, 0.3]) for (sx = [0, 1]) {
        // flange and body, behind the wall
        gbox(sx ? out_x - wall - db9_body_depth - 0.02 : wall + 0.02,
             db9_y - 15.4, db9_z - 6.25, db9_body_depth, 30.8, 12.5, up);
        // D shell, through the wall
        translate([sx ? out_x - wall - 1 : -4, db9_y, db9_z]) {
            hull() {
                translate([0, -14.9/2, 2.95]) cube([wall + 5, 14.9, 1]);
                translate([0, -16.3/2, -3.95]) cube([wall + 5, 16.3, 1]);
            }
            translate([0, -16.3/2, -3.95 + min(up, 0)]) cube([wall + 5, 16.3, 1 + abs(up)]);
        }
    }
}

module plungers_ghost() {
    if (btn_enable) color([0.85, 0.35, 0.15]) for (v = [btn1_v, btn2_v])
        translate([ux(btn_u), -btn_proud, vz(v)]) rotate([-90, 0, 0]) plunger();
}

module boards_ghost() { tang_ghost(); ch_ghost(); db9_ghost(); plungers_ghost(); }

// Interference checks: all must come out EMPTY. The ghosts are nudged slightly
// so that surfaces which merely rest on each other do not count.
module check_drop() {
    intersection() {
        bottom();
        translate([0, 0, 0.02]) tang_ghost(40);
    }
}
// The CH9350 being tucked in: under the lips at an angle, then lowered. The
// ridges are meant to be crushed a little, so the board is taken 0.1 narrower.
module check_tuck() {
    intersection() {
        bottom();
        for (p = [[16, 1.5, 4], [16, 1.5, 1.6], [14, 0.45, 0.02], [10, 0.3, 0.02],
                  [6, 0.2, 0.02], [3, 0.1, 0.02], [0, 0, 0.02]])
            translate([ch_x0() + p[1], 0, ch_z0 + p[2]]) rotate([0, -p[0], 0])
                translate([-ch_x0(), 0, -ch_z0]) ch_ghost();
    }
}
// The DB9 sockets being pushed out through the side walls from inside.
module check_db9() {
    intersection() {
        bottom();
        for (d = [0 : 1.5 : 9]) {
            intersection() { translate([ d, 0, 0]) db9_ghost(); cube([out_x/2, 200, 60]); }
            intersection() { translate([-d, 0, 0]) db9_ghost();
                             translate([out_x/2, 0, 0]) cube([out_x, 200, 60]); }
        }
    }
}
module check_cover() {
    intersection() { top(); union() { tang_ghost(-40); ch_ghost(-40); db9_ghost(-40); } }
    intersection() { translate([0, 0, 0.02]) top(); bottom(); }
}
module check_closed() {
    intersection() {
        union() { bottom(); top(); }
        union() {
            translate([0, 0, 0.02]) { tang_ghost(); ch_ghost(); db9_ghost(); }
            translate([0, 0.1, 0]) plungers_ghost();
        }
    }
}

module assembly() {
    color("DarkSlateGray") bottom();
    boards_ghost();
    if (show_top)
        color([0.72, 0.72, 0.72, 0.55]) translate([0, 0, 18]) top();
}

module section() {
    cut_x = out_x*0.55;   // keep the -X half; look at the front-to-back stack
    difference() {
        union() {
            color("DarkSlateGray") bottom();
            color([0.75, 0.75, 0.75]) top();
            boards_ghost();
        }
        translate([cut_x, -60, -1]) cube([out_x, out_y + 120, out_z + 2]);
    }
}

// -----------------------------------------------------------------------------
if      (part == "bottom")   bottom();
else if (part == "top")      translate([0, out_y, out_z]) rotate([180, 0, 0]) top();
else if (part == "fitcheck") fitcheck();
else if (part == "buttons")  buttons();
else if (part == "check_drop")   check_drop();
else if (part == "check_tuck")   check_tuck();
else if (part == "check_db9")    check_db9();
else if (part == "check_cover")  check_cover();
else if (part == "check_closed") check_closed();
else if (part == "section")  section();
else if (part == "closed") { color("DarkSlateGray") bottom();
                             color([0.75,0.75,0.75]) top(); }
else                         assembly();
