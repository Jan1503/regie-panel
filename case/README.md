# Case for the P4 panel: wall, table, hand (3 mm wood)

![The panel in its wooden case on the table](img/front.jpg)

Frame 256 × 164 mm, 45 mm from the wall to the front edge. Parts overview: `p4-sheets.png`, assembly: `p4-exploded.png`.

**Three ways to use it, without tools:**
- Wall: hang it into the wall plate (put it on, slide it 8 mm down)
- Table: lift it 8 mm, take it off, fold the two feet on the ribs back to their stop. It stands on the lower edge of the
  frame and the feet, tilted by 18° (`p4-table.png`)
- Hand: leave the feet folded in (`p4-back.png`)

| | |
|---|---|
| ![The panel on the wall, playing music](../docs/img/wall.jpg) | ![The panel on the wall, seen from the side](img/wall-side.jpg) |
| *On the wall: no screws or cables in sight* | *From the side: 45 mm from the wall to the front edge (room names blurred)* |
| ![Back with the feet folded out, the P4 box, speaker and battery compartment](img/back-table.jpg) | ![The P4 box on the back plate with its USB-C cable and the ribbon cable channel](img/box.jpg) |
| *On the table: feet folded out, P4 box, speaker* | *The P4 box, USB-C at the top, DSI cable to the right* |
| ![The box before the P4 goes in: finger joints and vent slots](img/box-parts.jpg) | ![The wall plate screwed on over the cable outlet](img/wall-plate.jpg) |
| *The box before the P4 goes in* | *The wall plate: the frame hooks in and slides 8 mm down* |

The yellow DSI ribbon in the photos is twisted by half a turn. The cable that came with the kit only reaches the
display's DSI connector that way in this layout. It works, but it looks odd; a better-suited cable is on order, and
this note will say which one once it fits.

What the panel shows: [screenshots](../README.md#screens).

All plates are drawn as seen from the front: what lies on top when cutting faces the room later.
All measures are at the top of `p4_case.py`; after a change run `python p4_case.py`.

The display measures come from the Waveshare drawing (239 × 147 mm, R2, 10.8 mm with the threaded standoffs).

**Orientation:** the display goes into the frame with its connectors on the **left** as seen from the front (on the
right from behind), the DSI connector at the top, the 5 V plug at the bottom. Then DSI sits almost level with the LCD
socket on the P4. Only this way do the four screw holes fit. If the picture is upside down: on the panel under
MORE → Screen "Turn 180°".

## Measures
Measured: wood 3 mm, P4 with the PoE module together under 20 mm, ribbon cable 100 mm (a good 80 mm are needed),
speaker 30 × 20 mm. Assumed: 5 mm standoffs under the P4 (`FOOT`).

## Check on paper first
Print `p4-paper.pdf` at 100 % ("Actual size") on A4 and measure the 100 mm line. Then:
- Put the display on the page with the frame: the glass must fit into the inner cut-out with 0.15 mm of air all round.
  Only the front frame is this tight, the three behind it have 0.5 mm of air. If the glass jams, sand the inside a little.
- The front frame comes in three widths, always the same outside (255.6 × 163.6 mm). The glass of my display was
  smaller than in the Waveshare drawing; only the tightest one fitted. So measure the glass and pick the matching one:

  | File | Cut-out | compared with frame 1 |
  |---|---|---|
  | `p4-1.svg` (frame 1) | 239.3 × 147.3 mm | – |
  | `front-0.25.svg` | 238.8 × 146.8 mm | 0.25 mm tighter all round |
  | `front-0.50.svg` | 238.3 × 146.3 mm | 0.5 mm tighter all round (fitted mine) |
- Cut out the back plate (drawn from the front) and hold it to the back of the display: the four threads, DSI and 5 V
  must be free.
- Put the P4 (WIFI6-DB, 52 × 50 mm, holes 47.1 × 45.1 mm) on the outline "P4 board" and on the box floor: four holes,
  LAN, USB-A, USB-C. Hold the box walls to the sockets: USB-C, microSD, LAN, USB-A.

Measure the wood with calipers in several places. Below 2.9 or above 3.1 mm, change `T` and generate again, or the
fingers sit too loose or do not go together.

## Screws
- Box on the frame: 4 × M3 × 10 with nuts (not longer than 12, the display lies behind)
- Feet: 2 × M3 × 16 cheese head (head at most 5.6 mm), 2 thin washers each and a lock nut
- Battery cover: 4 × M3 × 12 with nuts. **Not longer**, or they press towards the display
- P4 in the box: 4 standoffs 5 mm, screws to suit the board
- Display: 4 × M2.5 × 8, with about 1.2 mm of washers under each (12 mm pocket, 10.8 mm display). Check the thread depth
  first: the screw must not go further than about 4 mm into the standoff
- Wall: 4 screws 4 mm with wall plugs

## LightBurn
As for the Phosphor case: import the SVG, "Cut inner shapes first", set the kerf offset with `fit-test.svg`.

## Assembly
1. Align frames 2, 3, 4 and the back plate with 3 mm dowels in the corner holes and glue them, frame 1 (without holes)
   at the front.
2. Glue the `dock` to the back plate, centred at the back (holes over the hexagons). Then press 4 M3 nuts into the
   hexagons from the front and secure them with a drop of glue.
3. Glue the ribs together in pairs: inside (towards the box) the one with the large hole, outside the one with the small
   hole. Glue them into the slots of the back plate, hooks pointing down.
   Feet: glue them together in pairs. Put the screw through the rib from the inside, the head sinks into the large hole.
   Outside: washer, foot, washer, nut. The bevelled corner is at the top and points to the display; it is the stop.
   Tighten the nut so that the folded foot holds by itself. This comes before the battery; later the head on the right
   is covered. Put some rubber or heat-shrink tube on the tips of the feet.
   Battery compartment (only if wanted): glue four posts from A, B, C, D each (A on the back plate, B with the hexagon
   and nut). With the cover as a template, glue them to the back plate: on the right between box and rib, seen from the
   front.
4. First fit the box dry around the P4 and check that every connector sits in front of its hole. Then glue it: four
   walls, the floor, then slide the `collar` over the long tenons. The tenons then stand out 3 mm and lock into the
   `dock`.
5. Screw the P4 into the box: underside of the board to the floor, USB-C at the top, LAN at the bottom.
6. Put the display in from the front, screw it on from behind, set it flush with washers. Stick the small speaker at the
   top next to the USB-C plug (`p4-back.png`). The lower display screws are reachable with the feet folded out.
7. Plug the ribbon cable into the P4 first, thread the other end through the channel into the window. Put the box on
   and secure it with 4 screws. Only then plug the cable through the window into the DSI connector, and the 5 V plug.
   To take it off, the other way round: first unplug at the display, then unscrew the box.
8. Glue the wall plate from A, B and C (A with the short slots faces the room, placed as in `p4-sheets.png`) and screw
   it on level. Put the frame on and slide it 8 mm down. The hooks stand out 8 mm: 3 mm go through A, the rest grips
   behind it into the pocket of B and C, 1 mm of air is left to the wall (`p4-hook.png`).

## On the table
A LAN plug has too little room for the cable under the frame, so use the battery or USB-C (at the top of the box).

## Battery (optional)
The compartment is 57 mm wide, 84 mm long and 12 mm high. It fits the usual 5000 mAh cells **with a protection
circuit**: 955465, 955565, 105575 and 105080 (the numbers are thickness × width × length: 9.5 × 54 × 65 mm and so on).

The cover is 20 mm longer than the compartment at the top. The HW-775 is stuck there, and the USB-C socket board
(14 × 20 mm) is screwed on with two M2.5, socket towards the P4 box. On its own to cut again: `cover.svg`.

<img src="img/battery.jpg" alt="Battery cover with the HW-775, the USB-C socket board and a 5000 mAh cell" width="320">

Charger with a 5 V converter, stuck on above the compartment next to the USB-C plug (room 56 × 40 mm, 20 mm high):
- **HW-775 to solder** (tested in this case: battery and HW-775 work fine; IP5306, 25 × 16 mm, 5 V up to 2.4 A, charges with up to 2.1 A). Pads according to
  github.com/ccadic/HW775, parts on top, pads on the right, from top to bottom: OUT 5 V, GND, BAT+, GND, GND, VIN.
  Compare with the print on your own board! VIN and GND to a USB-C socket board with two 5.1 kΩ resistors (CC1, CC2),
  BAT+ and GND to the battery, OUT and GND to a USB-C plug with a cable for the P4. Wires at least 0.5 mm² (AWG 20),
  everything short.
  Tip (not built here): also run D+ and D- from the socket board straight to the plug's cable. Then the P4 can be
  flashed from a computer through the case's USB-C while it charges, without opening the case.
  Tested: the panel restarts once when USB-C is unplugged, not when it is plugged in. After half an hour of charging,
  check how warm the board gets.
- DFRobot DFR0446: 35 × 30 mm, 5 V up to 2.3 A. Battery to JST-PH, USB-A output over a short cable to the P4's USB-C.
  It charges over Micro-USB. With an adapter from a Micro-USB plug to a USB-C socket that is USB-C too; it needs
  5.1 kΩ resistors, or pure USB-C power supplies do not charge
- AmpRipper 4000: 55 × 39.6 × 8.6 mm, 5.2 V up to 4 A, USB-C. It charges with 3 A, which is too much for many 5000 mAh
  cells: check the cell's datasheet first and swap the resistor to suit

Nothing is replugged in use: module, battery and P4 stay connected, from outside there is only the one USB-C socket. With
a power supply there (5 V, 3 A) the module powers the panel and charges the battery at the same time. Without one the
power comes from the battery. With the HW-775 the panel restarts once when the power supply is unplugged; plugging it in
does not interrupt it.
Without a battery leave the compartment empty and plug USB-C straight into the P4.

Switching off and on: a cable with a switch to the P4, or a switch (at least 4 A) in the battery's plus line. Only the
second one disconnects the battery completely; it has to be on for charging.
- **With a plug on the battery (DFR0446 and similar): before connecting for the first time, measure plus and minus on it**:
  the pinout is not standardised. With the HW-775 the wires are soldered straight to BAT+ and GND.
- Before the P4, measure the output voltage: 5.0 to 5.25 V. Compare the module's charge current with the cell's datasheet
  (the DFR0446 charges with up to 2.5 A, some 5000 mAh cells allow only 1 to 2.5 A).
- USB-C and PoE may be plugged in at the same time. According to the schematic a transistor sits between USB-C and VCC_5V
  as protection against reverse current (Q2 AO3401 with U13 MMDT3906DW); the PoE module goes straight to VCC_5V. On the
  wall, switch off anyway, or the battery may drain.
- Never feed the module's 5 V input from the P4, or the battery charges in a circle.
- For flashing over USB-C, unplug the battery cable.
- Lay the cell in loosely with thin foam, do not clamp it, never drill through it. If it swells: stop using it.
- The battery connector on the P4 is only for the clock.

## Antenna
Stick the adhesive antenna on the outside of the box's side wall, never on or right next to the display's metal. The
cable goes through the wider vent slot in the side wall.
