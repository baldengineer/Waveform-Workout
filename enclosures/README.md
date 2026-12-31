# Waveform Workout Rev 1 enclosure

![Assembled enclosure with the command sticker land, indicator row and finger buttons](assembled.png)

The enclosure is designed for the 81.77 × 37.50 mm Rev 1 PCB with its back-mounted Keystone 1290-79 holder and 9 V PP3. The tray supports the board edges. The connector frame captures the PCB and lifts off for battery changes. With the lid fitted, the BNC, USB-C, STEMMA QT, power selector, and output B and ground clip points remain accessible.

For a flat top with the original button and LED holes, use the [one-piece lid with an integrated short spacer](flat-lid/README.md). It fits the full-height 9 V tray when J3 is the tallest component.

**If the USB end of the PCB gets pinched, [print only the revised PP3 connector frame (spacer)](PP3%20connector%20frame.3mf).** Reuse the 9 V tray, lid, plungers, light guides and screws. Print the frame as supplied, with the PCB recess facing up.

- [Editable PP3 assembly with the revised frame](Waveform%20Workout%20R1.sc)
- [Original six-part print plate](Waveform%20Workout%20R1%20-%20print%20plate.3mf). For a new PP3 build, omit the original connector frame from this plate and use the revised frame above.

## PP3 spacer fit

On the first print, the PCB edge met the spacer at the BNC end while the USB end was still caught between the spacer and tray. The original recess allowed just 0.53 mm total clearance along the board. The revised spacer adds **0.65 mm at each end** and moves the retaining ledge beside D10 back 0.4 mm. The USB-C opening and tray supports are unchanged.

| Dimension | Original spacer | Revised PP3 spacer |
| --- | ---: | ---: |
| PCB recess length × width | 82.30 × 38.00 mm | 83.60 × 38.50 mm |
| Bare PCB clearance per end, centered | 0.27 mm | 0.92 mm |
| Recess depth above the tray | 1.80 mm | 2.00 mm |

With power disconnected, dry-fit the board in the upside-down spacer first. Both short edges should drop into the recess. Then seat the board flat on the tray ledges and lower the spacer over it. Check the seam on both sides of USB-C before installing the lid. If the seam stays open, lift the spacer and check both PCB edges. Avoid forcing the board toward the BNC. Its square shoulder has only 0.23 mm of clearance to the tray wall in the centered model. Leave the screws out until the seam closes by hand.

The [flush Adafruit 128×64 OLED lid](oled/README.md) fits both the PP3 and USB-only enclosures. Print the replacement lid and offset RESET plunger. Reuse the frame, MODE and VALUE plungers, and eleven light guides.

## USB-only version

![USB-only enclosure with the original control lid on the shallow tray](usb-only/assembled.png)

For a USB-powered build, omit the PP3 cell and Keystone BT1 holder and set the power selector to USB. The shallow tray takes the original lid, connector frame, three plungers, light guides and four M2.5 × 20 mm screws. If you already printed the PP3 enclosure, print just the USB tray and transfer the other parts. Use the print settings and tap dimensions below.

The USB-only enclosure measures **86.8 × 51.6 × 32.8 mm** over the raised buttons, 9.8 mm shorter than the PP3 enclosure. The rear BNC has 1.36 mm of modeled clearance above the floor. All 156 solids in the populated PCB export with BT1 omitted clear the enclosure. The USB-only files retain the original frame. Physical fit is untested.

- [USB tray only](usb-only/USB%20tray.3mf)
- [Complete USB-only print plate](usb-only/Waveform%20Workout%20R1%20-%20USB%20print%20plate.3mf)
- [Editable USB-only SolidCraft assembly](usb-only/Waveform%20Workout%20R1%20-%20USB.sc)

For a USB-powered board with J5 and JP1 removed, the [low-profile tray kit](low-profile/README.md) brings the height down to 29.2 mm over the buttons and reuses the flush OLED lid.

## Print and hardware

Use a 0.4 mm nozzle and 0.20 mm layers. Four perimeters are a starting point for the screw pillars. The 3MF places all six pieces on the bed in a 144 × 109 mm footprint. The tray prints floor-down, the connector frame lid-side down, and the lid sticker-side up. The plungers stand on their switch-contact ends. Add a small brim to the three plungers if bed adhesion is marginal.

The assembled PP3 version measures 86.8 × 51.6 × 42.6 mm over the raised buttons. Allow additional space for the BNC and screw heads on both versions. The raised sticker land is 48 × 14 mm with rounded corners. A 46 × 12 mm sticker leaves a 1 mm border for the light and button legend.

| Supply | Quantity | Fit |
| --- | --- | --- |
| M2.5 × 20 mm pan-head machine screws | 4 | Tap the tray's four 2.05 mm pilot holes M2.5 × 0.45 to at least 6 mm of usable thread. The pilots are 8 mm deep. |
| 2.00 mm clear filament | 9 pieces | Start at 11.4 mm long for the D1–D9 settings row. |
| 2.00 mm clear filament | 2 pieces | Start at 11.2 mm long for USB power (D10) and the diagnostic LED (D12). |

## Fit and assembly

1. Square and polish both ends of each light guide. From inside the lid, insert each piece into its 2.20 mm socket until it reaches the shoulder beneath the 1.60 mm light exit. Dry-fit the lid. The lengths above leave about 0.5 mm of air over the modeled LEDs. Trim to suit the assembled board, then secure each guide with a small dab of clear adhesive at the lid end. Keep the optical faces clean.
2. With USB and the battery disconnected, lower the PCB onto the tray ledges, holder down, with the BNC barrel in the open saddle. Fit the connector frame over the board. Check that the PCB sits flat and the frame seats against the tray without pressure on a component.
3. Insert the three plungers from inside the lid. MODE has one dimple, VALUE has two, and RESET has a shorter, recessed head. A strip of removable tape across the outer face can hold them during assembly. Fit the lid and tighten the four screws by hand. Remove the tape and check that each button moves freely, clicks, and releases.
4. For a battery change, disconnect USB, remove the screws, lift off the lid and frame, and lift the PCB by its edges. The BNC lifts straight out of its saddle. Keep the loose plungers with the lid.

## Fit checks

SolidCraft produced six closed bodies. The guide and plunger axes match the Rev 1 placement export. A solid-intersection check against the 173 solids in the populated KiCad STEP export found no overlap above 0.001 mm³. A 53 × 31 × 21.5 mm clearance envelope beneath the PCB also cleared all six printed parts. Each of the six exported print meshes is watertight.

The revised PP3 assembly cleared the populated board in CAD when centered and when shifted 0.8 mm toward USB. Center the board for button and light-guide alignment. The replacement mesh sliced as one manifold part in PrusaSlicer. Physical fit of the revision is untested.

On the first print, check that the buttons release with the lid screwed down, that adjacent indicators remain distinguishable, and that your USB overmold, BNC coupler, and output B probe clip fit together. The SolidCraft parameters `socketDia` and `runningGap` adjust the light-guide and plunger fits for your printer.
