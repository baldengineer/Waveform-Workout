# Waveform Workout Rev 1 bench bring-up

Wire the eight channels once. On the first board, run `first-power` with RESET held and the host and debugger disconnected. After it passes and powers down, release RESET, attach USB and, for a blank board, the ST-LINK. Run `go` for the remainder. A previously rail-qualified board starts directly at `go`. Each command ends with the 2450 output off.

For a literal single button from an unpowered, untested assembly, a fixture would need to hold and release NRST and electrically isolate J1 and the debugger's powered signal lines until the rail gate passes. The manual break supplies those functions with the present equipment.

## Wire the fixture

1. Remove the PP3 from `BT1`. With all cables out, inspect the assembly, diode and IC orientation, bridges, and the hand-fitted rear BNC. Verify `J5-2`, the BNC shell, and the GND loops have continuity. Check `TP7` to GND in both polarities after the capacitors settle. Investigate a persistent near-short before applying power.
2. Select **BAT** on `SW1`. Verify continuity `TP9 → TP11` and isolation `TP5 → TP11`. With `JP1` removed, measure `TP1 → TP2`. The assembly BOM includes `R4 = 10 Ω` and the sourcing notes call for DNP. Either population works here. Investigate a hard short with the cap out, record the result, then **fit the JP1 shorting cap**.
3. Set the Keithley 2450 output **OFF**. Wire front **FORCE HI → J5 pin 1** (square pad, `BAT+`) and **FORCE LO → J5 pin 2** (`GND`). Leave SENSE disconnected. The runner uses local two-wire sensing, **`5.00 V` and `20 mA` compliance** on the battery input. Leave `J6` empty for first power.
4. Use DC coupling and `1 MΩ` on every scope input. Set the seven passive probes physically to `10×`, compensate them, and remove any `50 Ω` feedthrough. Use a direct BNC cable for CH5. Attach ground leads only to board GND. All eight channels share this reference.

| Channel | Probe tip | Suggested ground | What the trace tells you |
|---|---|---|---|
| CH1 | `TP11` SW OUT | `TP12` | The BAT switch delivered the `5 V` input |
| CH2 | `TP1` I SOURCE | `TP12` | Protected input after `F1` and `D11` |
| CH3 | `TP2` I LOAD | `TP8` | LDO input after `JP1`, within `75 mV` of TP1 |
| CH4 | `TP7` VDD | `TP8` | `3.447 V` nominal. This channel triggers the cold-start capture |
| CH5 | `J2` center, output A | J2 shell | Actual A output after the switch and series resistor |
| CH6 | `TP3` clip hole, output B | `TP4` | Actual B output and the marker in trigger mode |
| CH7 | `TP23` BUF_A | `TP4` | A analog buffer output upstream of the switch |
| CH8 | `TP24` B_SEL | `TP8` | High selects DAC B. Low selects digital B |

For first power, leave `J1`, `J3` and `J6` disconnected. Hold `SW4` RESET through the run, or use a temporary **passive short** from `J3-10` NRST to `J3-9` GND. Remove the short with power off. Pay attention to the `1.27 mm` header numbering. [Rev 1 schematic](../kicad/Waveform%20Workout%20Schematic.pdf) · [Assembly notes](../kicad/LCSC%20BOM.csv)

## Set up the PC once

This bench uses a **Tektronix MSO58B** and a **Keithley 2450**. Enter the MSO58B’s VISA address in `scope` and the 2450’s address in `smu`. The runner identifies the scope using `*IDN?` and configures all eight channels. Save any acquisition you want to keep before running. Set the 2450 to its native **SCPI** command set. The runner opens its output relay in the off state. [Tektronix scope programmer manual](https://download.tek.com/manual/4-5-6_MSO_Programmer_077130526.pdf) · [Keithley 2450 reference manual](https://download.tek.com/manual/2450-901-01E_Sept_2019_Ref.pdf)

From the repository root in PowerShell, use Python 3.10+ with PyVISA, pyserial, and a working VISA backend (such as NI-VISA or TekVISA). On the development PC, `py -3.12` has both Python packages. On a fresh bench PC, install them with `py -3.12 -m pip install -r scripts/bringup/requirements.txt`.

```powershell
Copy-Item scripts/bringup/bench.example.json scripts/bringup/bench.json
py -3.12 -m scripts.bringup discover
py -3.12 -m scripts.bringup simulate
```

Set `board` to your board or lot ID and `smu` and `scope` to the instruments' VISA addresses in `bench.json`. A LAN address typically looks like `TCPIP0::192.0.2.10::inst0::INSTR`. Copy the instrument's own reported address for USB. `discover` lists visible resources without sending instrument commands. LAN resources can require an explicit address. The optional `visa_backend` key selects the PyVISA backend.

The runner discovers a unique `Waveform Workout` USB device when its product name is available. If Windows displays a generic USB serial device, set `port` (for example `COM7`) or `trainer_serial` to the trainer's own identity. It checks the `trainer:~$` prompt and the complete settings response before editing. Close PuTTY or any other terminal holding that port. Use a single ST-LINK or set `probe_serial` in `bench.json` when flashing.

## First article

```powershell
py -3.12 -m scripts.bringup first-power scripts/bringup/bench.json
```

The runner checks that all probe points are below `0.20 V` in magnitude with the source off. It arms a CH4 rising-edge capture before enabling the 2450. It checks the VDD rise, then checks the settled power chain and confirms that both outputs and B_SEL are low in reset. It turns the source off and checks discharge. This step works on a blank MCU.

Investigate the **first failed node**. If CH1 is missing, check BAT selection and the J5 polarity. If CH1 is good and CH2 is low, inspect F1 and D11. If CH2 is good and CH3 is low, check the JP1 cap. If CH3 is at least `3.95 V` and CH4 is out of range, check U7, its `178 kΩ / 100 kΩ` divider and the load. Keep power off for a compliance trip, heating, or an unstable rail. The `3.35–3.55 V` settled window and `3.60 V` startup stop are first-article screens at room temperature. The current cap comes from the Rev 1 first-power procedure. It stays at `20 mA` throughout this profile. [U7 regulator data](https://www.ti.com/lit/ds/symlink/tps7a24.pdf) · [STM32 operating supply range](https://www.st.com/resource/en/datasheet/stm32l072cb.pdf)

## Connect USB and hit go

With output off, release RESET and connect a **normal USB data cable with VBUS** from the host to `J1`. Keep `SW1 = BAT`. Host VBUS powers the USB indicator and detector. The 2450 supplies the selected input and measures the `J5` branch. D10 can stay lit with the SMU off. The firmware uses VBUS detection to attach CDC, so a VBUS-blocking cable prevents this test.

For a programmed board run:

```powershell
py -3.12 -m scripts.bringup go scripts/bringup/bench.json
```

For a blank board, also attach a keyed, target-voltage-sensing ST-LINK to `J3` with **target power disabled**. `J3-1` is VTref, `2` SWDIO, `4` SWCLK, `10` NRST and `3/5/9` GND. Use a current normal trainer build from the pinned Zephyr workspace. Supply its build directory with `--flash-build`. The runner checks the board configuration, HEX address range, target family and flash size, then programs and verifies the application before opening USB. The SMU and eight-channel harness stay connected. [Build instructions](../firmware/README.md)

```powershell
py -3.12 -m scripts.bringup go scripts/bringup/bench.json --flash-build firmware/build/bringup-589ae83
```

The example uses the locally prepared `589ae83` image. Its HEX SHA-256 is `4a4cd2cfba35f1dcbf668aa8d4be24cfffc9906f1f63ea6d0a6d9a9660ef7f08`. Build output is Git-ignored. On another PC, substitute the path to your build.

For a qualified, low-current accessory already fitted to `J6`, append `--qt-address 0x3D` (or its actual 7-bit address). This powers the QT bus temporarily and requires the expected address to acknowledge within the same `20 mA` source budget. Leave the option out for the unloaded board.

| Automatic check | Passing observation |
|---|---|
| Cold start and power | The source is in regulation. TP1/TP2 have headroom and TP7 settles in range. Each saved powered exercise also checks all four supply traces. |
| Analog A/B and BUF_A | Sine at `100 Hz`, `1 kHz`, `10 kHz`, each amplitude preset, and `1 kHz` square and triangle. Check Vpp `±5%`, mean `0.75 V ±25 mV`, mean period `±2%`, individual periods `±5%`, waveform shape and relative fundamental phase. |
| DC | A, B and BUF_A at `0.25`, `0.50` and `1.00 V`, each within `±25 mV`. B_SEL stays high. |
| XY | B leads A by `0°`, `90°` or `180°` within `±5°`. The drift check selects blue VAL 3 (`xy drift0.5`). A and BUF_A should be within `±2%` of `1,002.004 Hz` and B within `±2%` of `1,002.506 Hz`. B must exceed A by `0.502 ±0.080 Hz`. |
| Digital trigger | B_SEL goes low. A cycles through `10/40/80 µs` and B marks the narrow pulse. A real B edge triggers a close-up of the `2 µs` rare pulse or missing pulse and its neighbors. A second, longer recording checks the `100 ms ±2 ms` marker repetition in each mode. |
| EEPROM and USB | Before edits, save all settings. Power-cycle with XY at `90°`, check the physical phase before sending USB commands, reopen CDC, compare the complete saved preset, then restore the original settings and verify readback. |
| End of run | 2450 confirms output off and the scope checks that the probe points discharge with USB and optional debugger still attached. |

## Results and remaining bench work

Each invocation creates `report/bringup/BENCH-<UTC>/` or `SIM-<UTC>/`. `report.json` records instrument identities, board label, source settings, timed current/voltage readings, stage results and signal levels. Each completed acquisition has a compressed CSV with seconds and all eight channels in volts. A flash run also records the image hash and programmer log. `PASS` applies to the selected profile. A failing run exits nonzero and retains the available evidence.

The 2450 enforces its current limit in hardware. The PC polls during scope, USB and flash operations and requests output off on a detected fault. The scope evaluates captured VDD excursions after acquisition and transfer. Its trigger and the PC are sampled checks. Keep the 2450 OUTPUT control within reach on first power and use it if communication is lost or anything heats up.

On a fault the runner prioritizes power-off. After correcting the fault, use `original_settings` in that run's report to recover the previous preset if `settings_restored` is false. Each entry maps to `trainer settings set <field> <value>` in the USB shell. Set `mode` last. An initially blank EEPROM ends with the factory values stored as a valid preset. Probe gain, offset and noise matter for the `±25 mV` and low-amplitude screens. Use the traces to resolve a borderline result before changing limits.

| Additional coverage | What it takes |
|---|---|
| MODE/VALUE action, RGB order/color, OLED image, RESET travel, BNC fit and both USB plug orientations | Physical actuation and observation. A switch fixture and camera could automate repeat-board checks. D12's normal heartbeat is `20 ms` every `5 s`. |
| A and B selectors independently, B analog buffer, LED data timing, NRST, QT rail/discharge and I²C electrical levels | A second probe assignment and independent stimulus. The user interface switches the two output routes together. |
| Battery-only idle current, USB-only supply, `6 V` depleted PP3 and `9 V` nominal PP3, USB attach thresholds | Disconnect host/debugger for battery-only readings. Change supply routing or use isolated relays. Higher supply settings need their own profile and thermal/current limits. |
| `250 kHz` filter gain, images and THD | Flash the separate filter diagnostic. Capture `≥1,000` cycles at `≥50 MS/s` with characterized loading. Restore the trainer afterward. [Filter image](../firmware/README.md#filter-diagnostic-and-board-samples) |

The hookup follows the Rev 1 hardware at `0b94bae`. The production IPC pad nets and working PCB agree on these eight channels. The exercise values follow the trainer implementation at `589ae83`. First-board readings establish the reference for later boards. [Firmware waveform definitions](../firmware/app/src/lesson.c)
