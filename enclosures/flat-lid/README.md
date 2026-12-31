# Flat one-piece lid for the full-height 9 V tray

![Flat top with the original button, light-guide, screw, power switch and probe openings](top.png)

This lid replaces both the connector frame and control lid on the [full-height 9 V tray](../README.md). Use it when the **Samtec J3 debug header is the tallest component**. The shorter lid requires the tall J5 and JP1 headers to be absent. Keep the battery holder and existing tray.

- [Print the lid and three short plungers](Flat%20lid%20and%20short%20plungers.3mf)
- [Print just the lid](Flat%20lid%20only.3mf)
- [Edit the SolidCraft assembly](Waveform%20Workout%20R1%20-%20flat%20lid.sc)

The lid measures **86.8 × 51.6 × 12.4 mm**, including the 8.4 mm spacer and 4 mm roof. The assembled case is 38.8 mm high at the flat surface and 40.2 mm over the buttons, excluding screw heads. The PCB recess is 83.6 × 38.5 × 2.0 mm. It leaves 0.92 mm at each end of a centered Rev 1 board.

![Underside showing the integrated spacer, connector openings and widened PCB recess](underside.png)

## Printing and assembly

1. Print with the flat outside face on the bed as supplied. With a 0.4 mm nozzle, start with 0.20 mm layers and four walls. Add a small brim to the plungers if needed.
2. Use the short plungers. MODE and VALUE from the low-profile kit fit. Use the **straight RESET** included here in place of the OLED kit's offset RESET. Full-height plungers are 2.4 mm too long.
3. For 2 mm clear filament light guides, start at **9.0 mm** for D1–D9 and **8.8 mm** for D10 and D12. The guides insert from inside the lid. Dry-fit before gluing.
4. Disconnect power and seat the PCB on the tray ledges. Install the plungers from inside the lid. MODE has one dimple, VALUE has two, and RESET sits just below the surface. Hold them with removable tape across the outside while lowering the lid.
5. Check that the seam closes by hand, especially at the USB end. Use **four M2.5 × 18 mm** pan-head screws. They engage about 5.6 mm in the tapped tray. The original 20 mm screws would reach 7.6 mm into the 8 mm blind pilots and may bottom out. Remove the tape and verify that all three buttons release.

## Fit checks

The tray, lid and three plungers cleared all 171 modeled board solids with J5 and JP1 omitted. Each of the ten J3 pins has 0.83 mm of overhead clearance. The eleven light guides clear their LEDs by 0.50–0.56 mm. All four screw passages and three button bores were checked through the combined body. PrusaSlicer identified each print mesh as one manifold part. Physical fit is untested.
