# Low-profile USB tray for the flush OLED lid

**Already printed the original low-profile kit?** [Reprint just the lower tray](Low-profile%20lower%20tray.3mf). Reuse the connector frame, all three plungers, the flush OLED lid, light guides and screws.

![Five raised guides highlighted in orange around the recessed PCB seat. The BNC saddle is on the left.](tray-preview.png)

The PCBA drops into a **1.6 mm deep recess**. Three curved guides locate the rounded corners and two straight guides support the long edge near the power switch. The orange highlights show the guides, all printed as part of the tray. The open corner next to the BNC leaves room for a probe clip on output B.

Use this variant with **J5** (SMU battery input), **JP1** (current-measurement link header), and the **BT1** battery holder omitted. Keep the J3 SWD header, rear BNC and USB-C connector. JP1 normally completes the regulator input path. With the header removed, maintain that path with a low-profile wire link across its pads for normal operation, or the intended R4 measurement shunt for a shunt-equipped build.

- [Print the complete low-profile kit](Low-profile%20tray%20kit.3mf) — recessed lower tray, connector frame and three shortened plungers.
- [Editable SolidCraft assembly](Waveform%20Workout%20R1%20-%20low-profile.sc).

## What changes

The PCB rests on shelves **15.4 mm above the outside bottom**, level with the screw posts. The guides reach 17.0 mm and nest inside the original connector frame. A 0.4 mm chamfer helps the board enter the recess. The nominal gap is 0.25 mm per side along the long edges and around the three guided corners. The board can move slightly and lifts straight out until the frame captures it.

The two-pin headers reach 10.14 mm above the underside of the trainer PCB. With both removed, the next highest pins belong to J3 at 7.57 mm. The connector frame is 8.4 mm tall, leaving 0.83 mm above those pins. The BNC floor recess retains a 1.6 mm printed floor. The closest BNC-to-tray clearance is 0.83 mm at the end wall with the PCB centered.

With the [existing flush OLED lid](../oled/README.md), the assembled enclosure measures **86.8 × 51.6 × 29.2 mm** over MODE and VALUE. The shorter frame saves 2.4 mm and the revised lower tray saves another 1.2 mm compared with the original USB-only version.

## Assembly

1. Print the tray floor-down with a 0.4 mm nozzle, 0.20 mm layers and four perimeters. The tray needs no supports. For the full kit, the frame prints lid-side down and the offset RESET finger pad faces the bed. Use a brim on the small plungers and local support under the RESET flange as needed.
2. Tap the four tray pilots M2.5 × 0.45 to at least 6 mm of usable thread. Use **four M2.5 × 18 mm** pan-head case screws. They engage approximately 5.6 mm of the 8 mm pilots.
3. Disconnect power. Place the tray with the BNC saddle on the left. Hold the PCBA with the BNC underneath, USB-C on the right and the nine LEDs toward you. Lower it straight down between the guides with the barrel in the saddle. The board should rest flat on the shelves with its top surface nearly flush with the guides. The screw posts sit outside the PCB.

   ![PCBA seated before the frame goes on, with the BNC on the left and the LED row toward the front](board-seated.png)

4. Turn the connector frame over from its print orientation. With the shallow steps facing down and the USB-C opening on the right, lower it over the board. If it catches, lift it and center the PCB between the guides, especially if it has shifted toward the open probe corner. The frame should meet the tray rim without screw pressure.
5. Reuse the flush OLED lid, display and mounting hardware. Fit the low-profile plungers with the offset RESET foot toward the center of the lid.
6. Keep any light guides already fitted to a low-profile kit. When converting from the taller USB-only enclosure, shorten its guides by **2.4 mm**. For new guides, start with **9.0 mm** for the nine settings LEDs and **8.8 mm** for D10 and D12. Dry-fit the lid and check for about 0.5 mm above the LED packages before securing the guides. Tighten the four screws by hand and check that each button releases.

## Fit checks

The six printed enclosure parts cleared all 154 solids in the centered KiCad board export with BT1, J5 and JP1 omitted. The new guides clear the connector frame by at least 0.35 mm. The frame and plunger meshes are unchanged. Both 3MF files contain the same watertight tray and sliced successfully in PrusaSlicer. Physical fit is untested.

In SolidCraft, `seatDepth` sets the guide height above the shelves, `edgeGap` sets nominal board clearance and `leadIn` sets the entry chamfer. Keep `trayHeight` at 15.4 mm to preserve the original PCB and frame heights.
