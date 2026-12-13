# Waveform-Workout

![Angled top view of the Waveform-Workout r1 circuit board](images/waveform-workout-r1.png)

An open-source tool to test oscilloscopes for basic operation.

## Status

Rev 1 is being tested.

See [oscilloscope screenshots for all six modes](https://github.com/baldengineer/Waveform-Workout/wiki/Oscilloscope-Screenshots).

## Bench bring-up

The [Rev 1 bring-up guide](docs/bringup.md) gives the Keithley 2450 hookup, eight-channel probe map, first-power checks and one-command functional test. From the project root, run `py -3.12 -m scripts.bringup simulate` to rehearse the sequence offline.

## Firmware

[Build and flash the trainer](firmware/README.md). The first boot starts both outputs with a 1 kHz sine at 1.00 Vpp centered on +0.75 V. Later boots restore the last selection from EEPROM. Use MODE and VALUE or the USB shell to select waveform, DC, XY and trigger exercises. An optional SSD1306 OLED on J6 shows the active mode and value.

## Design files

- [Schematic PDF](kicad/Waveform%20Workout%20Schematic.pdf)
- [PCB PDF](kicad/Waveform%20Workout%20PCB.pdf)
- [Open the project in KiCanvas](https://kicanvas.org/?repo=https%3A%2F%2Fgithub.com%2Fbaldengineer%2FWaveform-Workout%2Ftree%2Fmain%2Fkicad)
