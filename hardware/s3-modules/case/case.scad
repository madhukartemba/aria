// Case for the board with the S3-PRO and modules. Two parts: the top (lid and walls, printed on its lid) and the base.
// x to the right as seen from the front, y to the back (y = 0 is the board's front edge), z up from the lower rim. All in mm.
//   ./build.sh          makes the files to print, the pictures and the collision check
include <parts.scad>

part = "all";                 // top, base, dust_plug, test, all, open, check, board

/* [Measure your parts, then change these] */
headroom = 17.5;              // from the board to the inside of the lid: the highest part plus at least 0.5
display = [38, 12];           // board of the 0.91" display
touch = [35, 29];             // the TTP224 board
touch_spot = [17.7, 41];        // its middle: above the S3-PRO, which is low
usb_opening = [26, 8.4];      // one opening for both USB-C ports, wide enough for the plugs' grips
light_window = true;          // hole in the lid above the light sensor, with a tube down to it
light_rod = 5.2;              // for a clear rod of 5 mm, which brings more light down to the sensor
led_hole = 3.2;               // in front of the white LED; a clear 3 mm rod or a drop of clear glue may fill it
optical_width = 6.2;          // opening for the optical plug: smaller holds it tighter
boss_hole = 2.7;              // the M3 screws cut their thread into these

/* [Case] */
lid = 2.4;
wall = 2;
wall_back = 1.5;              // thin, so that the jacks' nuts get a grip
gap = 0.3;                    // around the board
front_room = 10.8;            // for the display and its wires, and for sliding the board in
base_t = 2.5;
under = 3;                    // for the soldered pins below the board: cut them to 2
slide = 4.8;                  // the board goes in this much further to the front, then slides back
eps = 0.01;

board_z = base_t + under;     // underside of the board
top_z = board_z + 1.6;        // its top
ceiling = top_z + headroom;
height = ceiling + lid;
x0 = -gap - wall;   x1 = board_w + gap + wall;
y0 = -front_room - wall;  y1 = board_h + gap + wall_back;
middle = (x0 + x1) / 2;
front_screws = [[4, -6.5], [board_w - 4, -6.5]];
window = [25.6, 8.2];          // the display's window as seen from outside, with its bevel
display_x = x0 + (x1 - led_x - led_hole / 2) + window[0] / 2 + 0.15;     // window and LED hole are equally far from the case's ends
display_z = top_z + led_z - 0.8;   // its window is level with the white LED
feet = [[12.5, -2], [board_w - 12.5, -2], [18, 79.5], [board_w - 18, 79.5]];
// posts of the base that carry the board, and what comes down from the lid onto the board above some of them
pillars = [[70, 11], [4.5, 12], [33, 14]];
posts = concat(pillars, [[16, 45], [16, 84], [48, 20], [48, 45], [82, 50], [96, 30], [96, 71], [63, 72], [94.5, 3.5], [54, 3.3]]);

module rounded(ax, ay, bx, by, r) {                       // rectangle; r: front, back
    hull() for (x = [0, 1]) {
        translate([x ? bx - r[0] : ax + r[0], ay + r[0]]) circle(r[0], $fn = 64);
        translate([x ? bx - r[1] : ax + r[1], by - r[1]]) circle(r[1], $fn = 64);
    }
}
module inside(d = 0) rounded(-gap + d, -front_room + d, board_w + gap - d, board_h + gap - d, [4, 2]);
module slot(w, h, r) { hull() for (x = [-1, 1], z = [-1, 1]) translate([x * (w / 2 - r), z * (h / 2 - r)]) circle(r, $fn = 32); }
// a shape in the x-z plane, from y = a to y = b
module along_y(a, b) translate([0, b, 0]) rotate([90, 0, 0]) linear_extrude(b - a) children();

module board() {
    color([.05, .3, .18]) translate([0, 0, -1.6]) linear_extrude(1.6) difference() {
        rounded(0, 0, board_w, board_h, [corner_front, corner_back]);
        for (h = holes) translate(h) circle(d = 3.2, $fn = 32);
    }
    parts();
}
module pin_ends() for (p = pins) translate([p[0], p[1], -1.6 - 2]) cylinder(d = 2, h = 2, $fn = 12);

module shell() {
    difference() {
        hull() {                                          // bevelled round the lid and a little at the rim
            translate([0, 0, 0.5]) linear_extrude(height - 1.5) rounded(x0, y0, x1, y1, [5, 5]);
            linear_extrude(height) rounded(x0 + 0.9, y0 + 0.9, x1 - 0.9, y1 - 0.9, [4.1, 4.1]);
        }
        translate([0, 0, -eps]) linear_extrude(ceiling + eps) inside();
    }
}

module optical_block() {
    // The plug's nose goes 8.3 deep, its round tip a little further, and ends just before the LED. The LED's rim stops at the front of the block.
    translate([optical_x - 5, y1 - 13.9, top_z + 0.5]) cube([10, 13.9 - wall_back + 0.1, ceiling - top_z]);
}
module optical_cuts() {
    z = top_z + optical_z; h = optical_width / 2;
    along_y(y1 - 8.3, y1 + 1) translate([optical_x, z]) polygon([[-h, h], [h, h], [h, -h + 1.25], [h - 1.25, -h], [-h + 1.25, -h], [-h, -h + 1.25]]);
    along_y(y1 - 5.4, y1 + 1) translate([optical_x, z]) slot(optical_width + 1.48, 1.65, 0.8);           // the plug's two ears
    along_y(y1 - 3.7, y1 - 2.5) translate([optical_x, z]) square([optical_width + 0.7, 2.8], center = true);   // its bumps click in here
    along_y(y1 - 9.6, y1 - 8) translate([optical_x, z]) circle(d = 4.4, $fn = 32);
    along_y(y1 - 14, y1 - 9) translate([optical_x, z]) circle(d = 3.3, $fn = 32);                        // the LED
    along_y(y1 - 14.1, y1 - 13.3) translate([optical_x, z]) circle(d = 4.0, $fn = 32);                      // helps it find the way in
}

module display_rails() for (s = [-1, 1]) translate([display_x + s * (display[0] / 2 + 0.6), 0, 0]) translate([-2, -front_room - 0.1, 3]) cube([4, 3.4, ceiling - 3 + 0.1]);
module display_cuts() {
    w = display[0] + 0.7; top = display_z + display[1] / 2 + 0.2;
    translate([display_x - w / 2, y0 + 1.2, -1]) cube([w, 2.75, top + 1]);                                // open below: the display slides up into it
    translate([display_x - 0.2 + 0.05, 0, display_z + 0.8]) {                                           // window: the lit area is a little above the middle
        along_y(y0 - 1, y0 + 2) slot(24.4, 7, 1.6);
        hull() { along_y(y0 - eps, y0 + eps) slot(window[0], window[1], 2.2); along_y(y0 + 0.6, y0 + 0.61) slot(24.4, 7, 1.6); }
    }
}

module lettering(k) {                                      // ARIA in thin lines, as on the display
    module line(p) for (i = [0 : len(p) - 2]) hull() { translate(p[i]) circle(0.07 * k, $fn = 16); translate(p[i + 1]) circle(0.07 * k, $fn = 16); }
    line([[-2.18, -.5] * k, [-1.72, .5] * k, [-1.26, -.5] * k]);
    line(concat([[-.64, -.5] * k, [-.64, .5] * k, [-.27, .5] * k], [for (a = [80 : -10 : -90]) [-.27 + .29 * cos(a), .21 + .29 * sin(a)] * k], [[-.64, -.08] * k]));
    line([[-.28, -.08] * k, [.04, -.5] * k]);
    line([[.64, -.5] * k, [.64, .5] * k]);
    line([[1.26, -.5] * k, [1.72, .5] * k, [2.18, -.5] * k]);
}

module hang(p, d, z) translate([p[0], p[1], z]) cylinder(d = d, h = ceiling - z + 0.1, $fn = 40);

module top_part() {
    difference() {
        union() {
            shell();
            optical_block();
            display_rails();
            translate([led_x - 3.4, -front_room - 0.1, top_z + led_z - 1.5]) cube([6.8, 5.1, ceiling - top_z - led_z + 1.6]);      // hood for the white LED
            for (p = holes) hang(p, 6.4, top_z);
            for (p = front_screws) {                       // corner pillars, joined to the side walls
                hang(p, 6.4, top_z + 0.3);
                translate([p[0] < middle ? -gap - 0.1 : p[0], p[1] - 3.2, top_z + 0.3]) cube([4.4, 6.4, headroom - 0.2]);
            }
            for (p = pillars) hang(p, 4, top_z + 0.1);
            translate([-gap - 0.1, 2, top_z + 0.1]) cube([2.3, 10, headroom]);                             // holds down the edge beside the ESP32
            // thin walls that stand between the modules, on the board: they carry the lid
            translate([32.15, touch_spot[1] + touch[1] / 2 + 0.5, top_z + 0.1]) cube([1.2, 12, headroom]);
            translate([62.15, 30, top_z + 0.1]) cube([1.2, 36, headroom]);
            if (light_window) hang(light, light_rod + 2.4, top_z + light_z + 1);
        }
        for (p = concat(holes, front_screws)) translate([p[0], p[1], 0]) cylinder(d = boss_hole, h = top_z + 11, $fn = 24);
        optical_cuts();
        display_cuts();
        for (p = front_screws) translate([p[0], p[1], -eps]) cylinder(d = 7.2, h = top_z + 0.3, $fn = 40);      // the base's posts stand here, beside the display's rail
        for (x = jacks_x) along_y(y1 - 5, y1 + 1) translate([x, top_z + jack_z]) circle(d = 7, $fn = 40);
        along_y(y1 - 5, y1 + 1) translate([usb_x, top_z + usb_z]) slot(usb_opening[0], usb_opening[1], 2.5);
        // the S3-PRO's edge may reach a little further than measured (not in the round corner, where the wall would get a slit)
        translate([2.2, board_h, top_z + 1.5]) cube([usb_x + 16 - 2.2, gap + 0.6, 12]);
        // flat spot for the touch board, which is stuck under the lid; the lid is 1.6 thick there
        translate([touch_spot[0] - touch[0] / 2 - 0.3, touch_spot[1] - touch[1] / 2 - 0.3, ceiling - eps]) cube([touch[0] + 0.6, touch[1] + 0.6, 0.8]);
        translate([led_x, 0, top_z + led_z]) {
            along_y(y0 - 1, -front_room + 1) circle(d = led_hole, $fn = 32);
            along_y(-front_room, -front_room + 6) { circle(d = 4.4, $fn = 32); translate([-2.2, -5]) square([4.4, 5]); }      // open below: the board comes in from there
        }
        if (light_window) translate([light[0], light[1], 0]) {             // a narrower end keeps the rod from falling through
            translate([0, 0, top_z + light_z + 2]) cylinder(d = light_rod, h = 40, $fn = 40);
            cylinder(d = light_rod - 1.2, h = 40, $fn = 40);
        }
        translate([middle, -4, height - 0.4]) linear_extrude(1) lettering(8);
    }
}

module base_part() {
    difference() {
        union() {
            linear_extrude(base_t) inside(0.25);
            for (p = holes) translate([p[0], p[1], 0]) cylinder(d = 6.2, h = board_z, $fn = 40);
            for (p = front_screws) translate([p[0], p[1], 0]) cylinder(d = 6.4, h = top_z + 0.2, $fn = 40);
            for (p = posts) translate([p[0], p[1], 0]) cylinder(d = 3.6, h = board_z, $fn = 24);
            translate([display_x - 14, y0 + 2.75, 0]) cube([28, 1.5, display_z - display[1] / 2 - 0.1]);      // the display stands on this
        }
        for (p = concat(holes, front_screws)) translate([p[0], p[1], -eps]) {
            cylinder(d = 3.4, h = top_z + 1, $fn = 24);
            cylinder(d = 6.6, h = 0.3, $fn = 40);
            translate([0, 0, 0.29]) cylinder(d1 = 6.6, d2 = 3.4, h = 1.7, $fn = 40);
        }
        for (p = feet) translate([p[0], p[1], -eps]) cylinder(d = 8.4, h = 0.4, $fn = 40);
    }
}

module dust_plug() {                                       // lies on its head for printing
    h = optical_width / 2 - 0.1;
    linear_extrude(1.2) slot(9.4, 8.4, 1.5);
    linear_extrude(7.5) polygon([[-h, h], [h, h], [h, -h + 1.35], [h - 1.35, -h], [-h + 1.35, -h], [-h, -h + 1.35]]);
}

module display_shape() color([.05, .06, .09]) {
    translate([display_x - display[0] / 2, y0 + 2.65, display_z - display[1] / 2]) cube([display[0], 1.1, display[1]]);
    translate([display_x + 0.2 - 15, y0 + 1.2, display_z - 5.75]) cube([30, 1.45, 11.5]);
}
module touch_shape() color([.1, .2, .6]) translate([touch_spot[0] - touch[0] / 2, touch_spot[1] - touch[1] / 2, ceiling + 0.8 - 1.6]) cube([touch[0], touch[1], 1.55]);

module inner() { translate([0, 0, top_z]) board(); display_shape(); touch_shape(); }

s = 0; down = 0;                                           // for the collision check: the board moved to the front and down
if (part == "top") translate([0, 0, height]) rotate([180, 0, 0]) top_part();
if (part == "base") base_part();
if (part == "dust_plug") dust_plug();
if (part == "test") translate([0, 0, height]) rotate([180, 0, 0]) intersection() {    // the sockets' corner of the top, to try the fit first
    top_part();
    translate([-5, y1 - 15, 0]) cube([110, 30, 60]);
}
if (part == "all") { color([.3, .31, .33]) { top_part(); base_part(); } translate([0, 0, top_z]) board(); display_shape(); }
if (part == "open") { translate([0, 0, 34]) { color([.3, .31, .33]) top_part(); touch_shape(); } inner_low(); color([.3, .31, .33]) translate([0, 0, -14]) base_part(); }
module inner_low() { translate([0, 0, top_z]) board(); display_shape(); }
if (part == "inside") { color([.3, .31, .33]) rotate([180, 0, 0]) translate([0, -70, 0]) top_part(); }
if (part == "board") inner();
if (part == "check_top") intersection() { top_part(); translate([0, -s, top_z - down]) board(); }
if (part == "check_base") intersection() { base_part(); translate([0, 0, top_z]) { translate([0, 0, 0.02]) board(); pin_ends(); } }
if (part == "check_parts") intersection() { top_part(); translate([0, 0, -0.02]) base_part(); }
if (part == "check_display") intersection() { union() { top_part(); base_part(); translate([0, -s, top_z]) board(); } union() { display_shape(); touch_shape(); } }
echo(gap_left = display_x - 0.15 - window[0] / 2 - x0, gap_right = x1 - led_x - led_hole / 2, display_x = display_x);
