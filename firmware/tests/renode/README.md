# Waveform Workout Renode test plan

Run the front panel, settings store, shell, optional OLED, and USB power monitor against Renode's STM32L072 model before Rev 1 hardware arrives. Each case starts with a fresh machine and a dark panel. Button-edit cases tap a key to wake the panel first. Within a case, reset restarts the image with the existing EEPROM contents.

| Case | Stimulus | Acceptance |
| --- | --- | --- |
| VALUE and restart | Boot from empty EEPROM, press and release PB12, then reset. | Playback starts at sine, advances to square once, and restores square. The shell reads square from EEPROM. |
| XY VALUE cycle | Advance through all six positions, reset at each blue position and set a temporary beat before the next press. | Green VAL 1–3 select 0°, 90° and 180°. Blue VAL 1–3 select 0.1, 0.3 and 0.5 Hz with nominal beats of 0.084, 0.251 and 0.502 Hz. The selected rate survives reset. VALUE clears the override and wraps from blue VAL 3 to green VAL 1. |
| XY drift beat | Try `drift 0.3` on blue VAL 2. Set and clear a 0.25 Hz beat in SHAPE and XY drift, try invalid inputs, switch modes and reset. | Matching the selected preset and clearing that override both preserve playback. Changing the beat restarts only XY drift. The override survives mode changes and leaves EEPROM unchanged. Clearing it or resetting restores the selected rate. The legacy `xy drift` command selects `drift0.1`. |
| Incomplete preset | Save square and triangle, then clear the second slot's commit marker. | Reset restores square. This represents the EEPROM contents before the final commit byte is written. |
| Bad checksum | Change the newest record's shape byte while retaining its commit marker. | Reset restores the older square preset. |
| Legacy format and sequence wrap | Seed a version 1 square preset at sequence 255 and press VALUE. | The old preset loads with OLED address 0x3D, a two-second LED timeout and board ID 0. The new slot uses version 4 and sequence 0. Reset selects triangle. |
| Version 2 upgrade and timeout checksum | Load a square preset with OLED address 0x3C, save a 255-second timeout, try invalid inputs, reset, then corrupt the timeout byte. | The new record preserves the address and waveform. Invalid commands leave the saved timeout intact. After corruption the trainer restores the older preset with a two-second timeout. |
| Version 3 upgrade and board ID checksum | Load a square preset with OLED address 0x3C and a seven-second timeout, save board ID 255, reset, then corrupt only the ID byte. | The ID starts at 0. Saving 255 preserves the waveform, address and timeout. After corruption the trainer falls back to the original preset with ID 0. |
| Board ID assignment and clearing | Set ID 1 using both shell forms, try invalid IDs, press VALUE to select square, reset, then clear the ID with `board_id 0` and reset again. | Board ID edits leave playback running. Repeated and invalid IDs leave the second slot untouched. The ID survives a waveform edit and returns to 0 after clearing. |
| Firmware version | Read `app version` and `app build-version`. Run `version` before and after assigning board ID 42. | Both summaries match the application version, build number, Git hash and dirty flag. They report the UART console, Zephyr version and current board ID. Queries preserve both EEPROM slots and leave playback running. |
| MODE and shell | Press and release PB14, read settings, then set amplitude through the shell. | MODE selects amplitude. After reset the playback request specifies 500 mVpp. |
| Native shell shortcuts | Read and set the waveform fields and OLED address, try an invalid frequency, then reset and mix short and long commands. | Both syntaxes read the same saved preset, including XY drift and the alternate OLED address. Invalid input preserves the previous value. |
| Numeric frequency | Try whole-Hz values through 250,000 including 65,536 and 123,456. Try invalid inputs, read the settings and run `freq preset`. | The shell reports 123,443.983 Hz for the multi-cycle request and 250,000.000 Hz at the limit. Invalid requests preserve playback. Clearing the override restores 1 kHz and both EEPROM slots stay unchanged. |
| Frequency override lifetime | Set a temporary frequency during XY, return to the waveform editor, change shape and amplitude, then test preset selection, VALUE and reset. | XY playback continues untouched. Waveform edits retain the temporary frequency. Selecting even the same saved frequency, pressing VALUE on the FREQ row or resetting clears the override. |
| Empty J6 | Boot and run `i2c_scan` with no I²C target, then press VALUE. | The scan reports zero devices, PB5 releases the active-low rail enable, and the panel advances to square. |
| Default OLED | Connect an I²C target at 0x3D. | The target receives the SSD1306 display-on command, the scan finds only 0x3D, and J6 stays enabled. |
| OLED redraws | Wake the panel, edit amplitude while viewing shape, press MODE then VALUE, let J6 power down and wake it again. On FREQ, request 250,000 Hz twice, then 53,392 Hz. | The I²C target sees one frame on each wake and each visible change. Repeating the high rate sends no frame. The change to 53,392 Hz sends a frame even though the low 16 bits match. |
| Alternate OLED | Connect the target at 0x3C, save its address through the shell, then reset. | J6 is off at boot. After reset, the wake press sends display-on to the saved address, and the scan finds only 0x3C. |
| USB supply thresholds | With cable present, drive VDD through 3099, 3100, 3000, 2999, 3099, and 3100 mV. | The stack enables, disables, and enables once each at the expected crossings. It holds its prior state inside the hysteresis band. |
| Cable reconnects | Boot with a cable, unplug and replug three times, and press VALUE during the first disconnect. Reconnect at 3050 mV before restoring nominal VDD. | Each unplug disables USB. Each reconnect waits for adequate VDD. Only boot and the button request playback, and no event requests idle. |
| Failed VDD reading | Inject a failed sample fetch and a failed channel read separately while attached. | Either failure disables USB. A valid reading restores it. |
| Failed USB transition | Return an I/O error on the first enable and first disable request. | The power worker retries both, reaches the requested stack state, and makes no duplicate requests while stable. |
| VALUE bounce during shell edit | Toggle PB12 at 2 ms intervals on press and release. Save 500 mVpp through the shell during the 30 ms debounce window. | Exactly two settings records are written. Reset restores a square wave at 500 mVpp. |
| MODE bounce during shell edit | Repeat on PB14. | Exactly two settings records are written. Reset restores amplitude mode at 500 mVpp. Switching rows adds no playback restart. |
| Default indicator timeout | Capture SPI2 and J6 on boot, wake, a VALUE edit, a shell edit, timeout, and a second wake. | Only a physical press opens or extends the default two-second window. The captured pixels go black and J6 switches off at expiry. The next MODE press restores the same selection and initializes the OLED again. Playback continues. |
| Timed LEDs | Set `led_timeout 4`, press VALUE twice with more than two seconds between presses, then wake the LEDs after expiry and set `led_timeout 1`. | The second press edits the selection and restarts the four-second timer. The one-second setting shortens the active countdown. J6 keeps its own two-second timer. |
| Always-on LEDs | Enter `led_timeout off` on USB, remove the cable, reset on battery, press VALUE, then use the long command to restore a timeout and `led_timeout 0` to disable it again. | The LEDs light immediately, stay lit across unplug, and light at boot. The first press edits the selection. J6 powers down independently and changing the timer does not restart playback. |
| Rainbow command | Read `rainbow`, start the animation, try an invalid argument, stop it, then toggle it on and reset. | SPI2 carries nine distinct, lit pixels with changing colors. Stopping restores the dark panel. J6 stays off, EEPROM and playback stay unchanged, and reset clears the animation. |
| Three-second MODE hold | Hold MODE from dark for over six seconds. Release it, set `led_timeout off`, then hold MODE again for three seconds. | The first hold starts the rainbow once at three seconds while J6 sleeps. The second restores the original indicators before release. Neither hold saves a preset or restarts playback. |
| Battery heartbeat | Observe D12 five seconds after startup with VBUS absent. | D12 pulses briefly, J6 stays off, and the USB power worker stays idle. |
| Heartbeat control | Stop D12 during its pulse, try an invalid value, re-enable, stop again and reset. | D12 turns off immediately and the timer stops. Re-enabling restores the pulse. Reset restores the default. Playback, J6 and EEPROM stay unchanged. |
| Heartbeat fault | Disable the blink and inject a playback error. | D12 stays on and the shell reports the fault through both off and on requests. |
| Held button | Hold MODE from dark for 2.2 seconds, release it, then press VALUE. | The OLED powers down while MODE is held. Release leaves the panel dark, VALUE wakes it, and EEPROM and playback retain their boot state until the next press. |
| Sleep and button wake | Wait for the CPU to enter ordinary Sleep, then assert VALUE on PB12. | Renode observes a wake, the GPIO key handler runs, playback stays on the original sine, EEPROM remains untouched, and the CPU returns to Sleep. |
| Sleep and cable wake | Assert VBUS on PA15 while the CPU is in ordinary Sleep. | The GPIO interrupt schedules the power check, USB enables once, and playback receives no additional requests. |

## Running on Windows

Use the project's Zephyr 4.5.0 workspace, its SDK, and Renode 1.17.1. Activate the Zephyr build environment. Start in a space-free checkout's `firmware` directory or point `$fw` at a space-free junction to the current `firmware` directory. Zephyr splits overlay paths containing spaces. Build from the west workspace that contains the fetched dependencies.

```powershell
$fw = (Get-Location).Path
$build = Join-Path $env:TEMP 'ww-renode-build'
Set-Location C:\src\ww-zephyr
west build -b waveform_workout -d $build "$fw/tests/renode"
```

With Renode's installation directory on PATH, set up the runner once in a separate Python environment.

```powershell
$renodeDir = Split-Path (Get-Command renode.exe).Source
$venv = Join-Path $env:LOCALAPPDATA 'ww-renode-test-venv'
python -m venv $venv
& "$venv/Scripts/python.exe" -m pip install -r "$renodeDir/tests/requirements.txt"
```

Run the suite and open the generated `report.html` in the results directory. Give each run its own directory because Renode 1.17.1 can fail when reopening existing Robot log paths on Windows. The upstream platform fetches its register description on first use.

```powershell
$env:Path = "$venv/Scripts;$env:Path"
$elf = (Resolve-Path "$build/zephyr/zephyr.elf").Path.Replace('\', '/')
$results = Join-Path $env:TEMP ("ww-renode-" + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
& "$renodeDir/renode-test.bat" --variable "ELF:$elf" -r $results "$fw/tests/renode/trainer.robot"
```

## Coverage and bench follow-up

The test image compiles the production event loop, gpio-keys input path, lesson code, EEPROM driver and record format, shell commands, I²C scanner, and OLED code. Test instrumentation reports each playback request on USART1. The test overlay moves the shell to USART1 and uses SPI2 without DMA. The I²C target acknowledges commands. The J6 power assertion reads the GPIO output latch.

USB tests drive the board's active-low PA15 VBUS input and supply millivolts through a test voltage sensor. They run the production VBUS edge handler, cable-powered 100 ms voltage checks, USB initialization, CDC ACM registration, and Zephyr USB stack with a software device controller. They check the stack's enabled flag and count enable/disable calls after each input change. The retry case injects a single error before forwarding subsequent requests to the stack. No USB host participates.

The indicator test attaches a capture peripheral to SPI2, checks every byte of each 108-byte GRB frame, and timestamps the completed frames in emulated time. The sleep tests hook Cortex-M wait-for-interrupt entry and exit, check that the SLEEPDEEP bit is clear, and trace the handlers in the running firmware. Both the board and test builds use tickless SysTick with Zephyr system power management disabled. The firmware currently uses ordinary Sleep and has no STOP or Standby transition.

On the boards, measure TIM6/DMA dual-DAC playback, TIM7 timing on B in XY drift, TIM2/TIM21 pulse alignment, filter response under load, pixel timing, and supply current during idle. Check native USB enumeration and reconnects, visible OLED output, and J6 rail voltage. The EEPROM fault cases exercise recovery from injected record contents. Physical power-loss timing needs a bench test.

All 35 cases passed on Windows with Zephyr 4.5.0 and Renode 1.17.1 on 2026-12-13. With the factory timeout, the captured VALUE frame went dark after 1,999 ms of emulated time.
