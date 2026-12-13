# Waveform Workout Rev 1 firmware

Zephyr target `waveform_workout` uses the STM32L072CBT6 with 128 KiB of flash and 20 KiB of SRAM. The west manifest pins Zephyr 4.5.0. Run the following commands from the `firmware` directory in a configured Zephyr environment.

## Build and flash

For a fresh checkout, initialize the workspace once and fetch its dependencies.

```sh
west init -l manifest
west update
```

In a space-free checkout, build the trainer and program it through J3 with an ST-LINK. Power the board through SW1 and JP1.

```sh
west build -b waveform_workout -d build/trainer app
west flash -d build/trainer
```

For a Windows project path with spaces, keep the board files in the project and put the Zephyr workspace and build output in a space-free directory. In PowerShell, start in this project's `firmware` directory. The example uses `C:\src\ww-zephyr` for the dependencies.

```powershell
$boardRoot = (Get-Location).Path
$workspace = 'C:\src\ww-zephyr'
New-Item -ItemType Directory -Force "$workspace\manifest" | Out-Null
Copy-Item manifest\west.yml "$workspace\manifest\west.yml"
Set-Location $workspace
$env:ZEPHYR_BASE = "$workspace\deps\zephyr"
west init -l manifest
west update
west build -b waveform_workout -d build/trainer "$boardRoot\app"
```

On subsequent builds, run the final command from the same workspace with `$boardRoot` pointing to the project's `firmware` directory.

Flash from that workspace with `west flash -d build/trainer`. OpenOCD is the default runner. The target also provides `stm32cubeprogrammer` and `jlink` runners. The board has no wired UART console.

## Command-line shell over J-Link RTT

Power the board separately, connect the J-Link to J3 and close any application using the probe. If you already have the RTT firmware, skip the build and flash steps. Otherwise, from the same Zephyr workspace as above, select the [RTT configuration](app/rtt.conf) in place of the default USB shell configuration.

```powershell
west build -b waveform_workout -d build/trainer-rtt app -- "-DCONF_FILE=rtt.conf"
west flash -d build/trainer-rtt -r jlink
```

From the project root, run the following command in PowerShell with Python 3.9 or newer and SEGGER J-Link Commander installed.

```powershell
py scripts\rtt.py
```

At the `trainer:~$` prompt, enter `show` for the full preset. Enter a [setting](#saved-settings) by itself to read it, or add a value to change it. The shortcuts cover `mode`, `shape`, `amp`, `freq`, `dc`, `xy`, `trig` and `oled_addr`. The launcher passes [`board_id`](#board-id), [`heartbeat`](#d12-heartbeat), [`led_timeout`](#mode-and-value-leds) and [`rainbow`](#rainbow-animation) directly to the firmware. Type `help` for the choices and `exit` or Ctrl+C to release the probe.

You can also run a single command from PowerShell. This example reads the preset and frequency, then selects a 10 kHz square wave and makes frequency the active row.

```powershell
py scripts\rtt.py show
py scripts\rtt.py freq
py scripts\rtt.py shape square
py scripts\rtt.py freq 10kHz
py scripts\rtt.py mode freq
```

The Python launcher accepts either case for its preset shortcuts and uses the long-form commands for compatibility with older RTT images. Run `py scripts\rtt.py --help` to list those shortcuts without connecting. Use lowercase for commands passed directly to the firmware, such as `py scripts\rtt.py board_id 1`. [Temporary tuning](#temporary-frequency-and-xy-drift) requires a firmware image with the new commands. Try `py scripts\rtt.py freq 1234` or `py scripts\rtt.py drift 0.25` from PowerShell.

The [launcher](../scripts/rtt.py) starts Commander in the background and finds the RTT control block in SRAM. To select a probe, put `--serial <J-Link serial number>` before the command. Input uses local line editing and sends up to 62 printable ASCII characters on Enter. The trainer's tab completion is available only with a character-at-a-time terminal.

### RTT sleep and reconnect

The RTT shell checks for input every 10 ms. After one second without input, the firmware stops that timer and arms EXTI13 on PA13 (SWDIO). The first falling edge disables the interrupt and restarts polling. PA13 stays in its SWD alternate function. Waveform playback continues on the hardware timers and DMA.

An open RTT client or debugger can keep generating SWD traffic even when nobody is typing. To check idle behavior, close all other probe clients and run these commands from the project root in PowerShell.

```powershell
py scripts\rtt.py rtt_status
Start-Sleep -Seconds 5
py scripts\rtt.py rtt_status
```

Expect one more `SWDIO wakes` on the second call and at least four seconds of `last idle`. The latter measures how long the receive timer was stopped before the most recent SWDIO edge. `idle polls` counts receive timer expirations across all stopped intervals since boot. It should stay at zero. Other events, including the D12 heartbeat, can still wake the CPU. A nonzero `EXTI error` means the firmware kept normal polling enabled because it could not arm the interrupt.

## USB serial shell

The trainer and filter diagnostic include Zephyr's interactive shell over native USB CDC ACM. After flashing, power the board through SW1 and JP1 and connect a USB data cable. Open the new serial port in a terminal such as PuTTY, with 115200 baud, 8 data bits, no parity, one stop bit, and hardware flow control off. CDC ACM does not use the baud rate to time USB transfers. Press Enter to display the `trainer:~$` prompt.

Useful commands are:

```text
help
version
kernel version
kernel uptime
kernel thread list
kernel thread stacks
device list
```

Tab completes commands and the arrow keys recall command history. Waveform playback and the front-panel buttons work with USB disconnected while the board remains powered.

To fit the 20 KiB SRAM, the single full-speed CDC interface uses a 512-byte USB request pool and the interrupt stack is 1 KiB; the shell retains its 2 KiB stack. During board bring-up, run `kernel thread stacks` after exercising the shell and USB reconnects to inspect runtime stack usage, and check that waveform playback continues with USB disconnected while independently powered.

Both edges of the active-low VBUS detector wake the CPU. With cable power present, the application checks VDD through VREFINT every 100 ms. On battery, the USB controller, its dedicated 48 MHz clock, and the supply-monitor ADC are idle. A cable insertion triggers a fresh voltage check. USB attaches with cable power present and VDD at or above 3.1 V, and detaches below 3.0 V, on cable removal, or on a failed power reading. This adds hysteresis around the STM32's [3.0 V USB minimum supply](https://www.st.com/resource/en/datasheet/stm32l072kz.pdf). Reconnect the terminal if the serial device disappears and re-enumerates. A USB power-monitor setup error lights D12 and waveform initialization continues.

USB descriptors identify the device as `Waveform Workout`, with its MCU hardware ID as the serial number. `CONFIG_WORKOUT_USB_VID` and `CONFIG_WORKOUT_USB_PID` default to Zephyr's development console IDs (`2fe3:0004`); use assigned IDs before distributing devices outside development. The implementation uses Zephyr's [USB device stack and CDC ACM class](https://docs.zephyrproject.org/latest/services/connectivity/usb/device_next/cdc_acm.html).

## Firmware version

Enter `version` at the trainer's USB or RTT prompt, or run `py scripts\rtt.py version` from the project root. An example response is shown below.

```text
Waveform Workout v0.1.0
Build 23 (d3bf36fe)
Console RTT
Board ID 1
Zephyr 4.5.0
```

The firmware version, build number and Git revision are stored in program flash. The command reads the [board ID](#board-id) from EEPROM without saving a preset. ID `0` means unassigned.

| Zephyr command | Example response | Meaning |
| --- | --- | --- |
| `app version` | `0.1.0` | Application release from [app/VERSION](app/VERSION) |
| `app build-version` | `23-gd3bf36fe` | Firmware commit count and first eight digits of the repository commit hash |
| `kernel version` | `Zephyr version 4.5.0` | Zephyr kernel release |

For a release, update [app/VERSION](app/VERSION) and commit before building. Each build checks Git, including incremental builds. The number counts commits affecting `firmware/`, including its documentation and tests. A hardware-only commit changes the hash and keeps the number. Tracked, uncommitted firmware changes add `-dirty`. A shallow checkout or an archive without Git history reports `unknown` for the build. Use a full clone for numbered images.

## First scope check

Use DC coupling and a 1 MΩ input. Connect CH1 to J2 and CH2 to TP3 with ground at TP4. With fresh EEPROM, both channels should show matching 1 kHz sines from about +0.25 to +1.25 V.

By default, the panel starts dark on both battery and USB power. Press either button once to see the current row and value on the indicators and the optional OLED. That first press leaves playback and EEPROM untouched. While the indicators are lit, tap MODE to select the next row on release or press VALUE to cycle its settings. Hold MODE for three seconds to toggle the [rainbow animation](#rainbow-animation). Both the indicators and the optional OLED default to two seconds after the last debounced press. You can [change the LED timeout](#mode-and-value-leds) independently.

Between events the CPU enters ordinary Sleep while the active waveform timer and DMA continue driving the outputs.

For a quick two-channel check, select XY and set its value to 90 degrees. In XY display with equal scales and centered traces, expect a circle. In normal time display, B leads A by 250 µs. XY uses the saved amplitude. TRIG runs at logic level and uses B to mark the exercise on A.

### D12 heartbeat

By default, the green D12 LED flashes for 20 ms every five seconds. Run `heartbeat off` over USB or RTT to stop the blink and its timer until reset. Enter `heartbeat` to check the setting or `heartbeat on` to resume blinking after five seconds. These commands leave the MODE and VALUE LEDs, waveform and EEPROM unchanged.

An application setup or update fault holds D12 on until reset, even if you disabled the heartbeat. In that case the command reports `heartbeat off (D12 held on by fault)`.

### XY phase and drift presets

In XY mode, press VALUE to cycle through six settings. Green VAL 1, 2 and 3 give fixed phase leads of 0°, 90° and 180°. The next three presses light the same LEDs in blue and select progressively faster drift. After blue VAL 3, VALUE wraps to green VAL 1.

| Blue LED | Shell preset | Requested beat | Nominal B minus A | Time per turn |
| --- | --- | ---: | ---: | ---: |
| VAL 1 | `xy drift0.1` | 0.1 Hz | 0.084 Hz | 11.95 s |
| VAL 2 | `xy drift0.3` | 0.3 Hz | 0.251 Hz | 3.98 s |
| VAL 3 | `xy drift0.5` | 0.5 Hz | 0.502 Hz | 1.99 s |

The trainer saves the selected position. All three blue presets prioritize a smooth trace over exact drift speed. A runs at about 1,002.004 Hz and B runs slightly faster. With equal scales and centered channels in XY display, the trace cycles through lines, ellipses and circles. The OLED labels each blue preset by its requested beat. Enter `drift` to read the nominal beat.

Use these commands to select blue VAL 2. The earlier `xy drift` command and existing single-drift EEPROM records select blue VAL 1. Use `drift 1` to try the earlier one-turn-per-second speed.

```text
trainer settings set xy drift0.3
trainer settings set mode xy
```

## Temporary frequency and XY drift

Use the USB or RTT shell to try new rates without writing EEPROM. Both controls work independently. Each affects its own exercise and leaves the selected row alone. Reset clears both overrides.

| Command | Effect |
| --- | --- |
| `freq 1234` | Request 1,234 Hz on both outputs in SHAPE, AMP and FREQ. Enter a whole number from 1 to 250,000 without a suffix. |
| `freq 250000` | Run the selected shape at the 250 kHz bench-test limit with four samples per cycle. |
| `freq` | Read the temporary frequency or the saved frequency preset. |
| `freq preset` | Return to the saved frequency. A named preset such as `freq 1kHz` clears the override and saves that preset. |
| `drift 0.25` | Request a 0.25 Hz beat in XY drift. Enter 0.05 to 20 Hz with up to three decimal places. |
| `drift` | Read the XY beat frequency, B minus A. |
| `drift preset` | Clear the override and restore the selected blue preset. With a fixed phase selected, the default beat readback is 0.1 Hz. |
| `show` | List the saved settings followed by any temporary overrides. |

To compare XY speeds, enter these commands one at a time while watching the scope in XY mode. The first two select and save the exercise. The rest adjust the speed for this session.

```text
xy drift0.1
mode xy
drift 0.25
drift 0.5
drift 2
drift preset
```

`drift 0.1`, `drift 0.3` and `drift 0.5` use the same waveforms and timing as the [blue presets](#xy-phase-and-drift-presets). For other requests, A runs at 1 kHz. For example, `drift 0.25` gives B about 1,000.250 Hz and one turn in four seconds. For a similar speed with a smoother trace, use `drift 0.3`.

The timer has discrete settings. The shell reports the request and the nominal frequency calculated from the 24 MHz clock. Adjacent requests can produce the same rate. For example, `freq 1234` gives 1,234.060 Hz nominal and `drift 0.5` gives a 0.502 Hz beat. Changing the playback timing briefly restarts the waveform. During temporary tuning the OLED shows the nominal rate on FREQ or the positive offset on XY drift. A blue center value LED marks a temporary frequency on FREQ. Selecting an XY value with VALUE or the shell clears the temporary beat.

To try the ordinary waveforms again, enter `mode shape`, then `freq 1234`. Shape and amplitude edits retain the temporary frequency. Pressing VALUE while awake on FREQ clears it and advances from the saved preset.

### Testing at 250 kHz

Select SHAPE, AMP or FREQ and enter `freq 250000` over USB or RTT. Both outputs now have a nominal 4 µs period. Use `freq` to check the timer result and `freq preset` to restore the saved frequency. The saved choices remain 100 Hz, 1 kHz and 10 kHz.

At 1 MS/s, each DAC has just four updates per cycle. Sine and triangle produce the same sequence of center, peak, center and trough. Square holds each level for two updates. Measure amplitude and distortion at the connector under the intended load. The [filter diagnostic](#filter-diagnostic-and-board-samples) uses its own fixed DAC levels for the reconstruction filter test.

## Saved settings

The trainer restores the active mode, the value of each row, the OLED address, the LED timeout and the board ID from the STM32's internal data EEPROM. Button and shell edits to these presets save immediately. The firmware skips writes for identical current-format records and reads each new record back before confirming a save.

Two versioned, checksummed records occupy the first 32 bytes of EEPROM. An interrupted update leaves the previous record available. The trainer reads versions 1–3 with an unassigned board ID and preserves all previously saved settings. The next save upgrades the record to version 4. Missing fields and boards without a valid record use the factory settings below.

In the trainer firmware, `show` prints the full saved preset. Enter a lowercase field name to read it, or add a value to set it. Short commands accept values in either case. For example, at the Zephyr prompt over USB or RTT, try the following commands.

```text
show
shape square
freq 10khz
mode freq
freq
```

The last command prints `freq 10kHz`. Editing an inactive row preserves the active mode. Only `mode` selects a different row. An `oled_addr` change takes effect on the next boot. The existing `trainer settings show` and `trainer settings set <field> <value>` commands still work with their original spelling and case.

| Field | Accepted values in button order | Factory setting |
| --- | --- | --- |
| `mode` | `shape`, `amp`, `freq`, `dc`, `xy`, `trig` | `shape` |
| `shape` | `sine`, `square`, `triangle` | `sine` |
| `amp` | `200mVpp`, `500mVpp`, `1Vpp` | `1Vpp` |
| `freq` | `100Hz`, `1kHz`, `10kHz` | `1kHz` |
| `dc` | `250mV`, `500mV`, `1V` | `250mV` |
| `xy` | `0deg`, `90deg`, `180deg`, `drift0.1`, `drift0.3`, `drift0.5` | `0deg` |
| `trig` | `rare-pulse`, `pulse-width`, `missing` | `rare-pulse` |
| `oled_addr` (shell only) | `0x3C`, `0x3D` | `0x3D` |
| `led_timeout` (shell only) | `1`–`255` seconds, `off` or `0` for always on | `2` |
| `board_id` (shell only) | Decimal `1`–`255`, or `0` for unassigned | `0` |

To check persistence, run the example commands, press reset, and run `trainer settings show` again. The scope should still show a 10 kHz square wave. Wake the panel, press VALUE in the frequency row, then power-cycle the board to check that the buttons also save the new 100 Hz selection. The separate filter diagnostic ignores trainer settings.

### Board ID

At the Zephyr prompt over USB or RTT, assign board 1 and read it back with these commands.

```text
board_id 1
board_id
```

The shell confirms `Saved board_id 1` and then prints `board_id 1`. The long forms are `trainer settings set board_id 1` and `trainer settings show`. Use `board_id 0` to clear the assignment. The ID survives reset and changes to other settings. It leaves the USB serial number and waveform playback unchanged.

### MODE and VALUE LEDs

Use the Zephyr shell over USB or RTT. The same setting applies on battery and USB and survives power cycles.

| Command | Effect |
| --- | --- |
| `led_timeout` | Read the saved timeout in seconds or `off`. |
| `led_timeout 10` | Keep the LEDs lit for ten seconds after each button press. |
| `led_timeout off` or `led_timeout 0` | Light the current selection immediately and at every boot. The first button press edits the selection. |
| `led_timeout 2` | Restore the factory timeout. |

Changing to a timed setting starts a fresh countdown if the LEDs are lit. Dark LEDs stay dark until the next button press. Holding a button or changing waveform settings in the shell does not restart the countdown. The optional OLED still wakes only on a button press and releases J6 power after two seconds of inactivity.

### Rainbow animation

Hold **MODE for three seconds** to start or stop a moving rainbow across all nine front-panel LEDs, even when the panel is dark. Each hold toggles the animation once. Release MODE before holding it again. The hold leaves the selected row, waveform and saved settings unchanged.

Use `rainbow on`, `rainbow off` or `rainbow toggle` in the USB or RTT shell. Enter `rainbow` alone to read the current state.

The animation runs until you stop it or reset the trainer. The normal indicator and OLED timers keep running. When you stop the animation, the LEDs show the current selection if the indicator timer is still active or `led_timeout` is `off`. Otherwise they go dark.

## Optional SSD1306 OLED

Connect an I²C SSD1306 to J6 before power-up. On each panel wake the default trainer image enables the QT rail, waits for the module to reset, and initializes a **128×64** panel at 7-bit address **0x3D** for the Adafruit 326 enclosure. It displays the current row and value during the two-second button window. An absent or unresponsive module releases the QT rail and the trainer continues. The drawing code in `app/src/oled.c` uses Zephyr's native character framebuffer, which provides fonts, text, points, lines, rectangles and circles. [Zephyr framebuffer API](https://docs.zephyrproject.org/latest/doxygen/html/group__monochrome__character__framebuffer.html) · [Adafruit OLED addressing](https://learn.adafruit.com/monochrome-oled-breakouts?view=all)

The trainer sends a full frame after each wake. While the display is awake, it redraws only when the visible row or value changes. Editing a different row through the shell skips the transfer.

For a 128×32 panel, add the supplied overlay at build time. Use an absolute path to the overlay if building outside the firmware directory.

```sh
west build -b waveform_workout -d build/oled32 app -- -DEXTRA_DTC_OVERLAY_FILE=oled-128x32.overlay
```

The overlay sets the geometry of both SSD1306 address variants. For different glass, set `width`, `height`, `multiplex-ratio` and the COM configuration on both nodes. An OLED-disabled build (`-DCONFIG_WORKOUT_OLED=n` after `--`) and the filter diagnostic leave J6 off during boot.

### Find the panel address on J6

Run `i2c_scan` in the USB shell. It temporarily powers J6, probes the 7-bit addresses `0x08` through `0x77` without sending data bytes, and prints each address that acknowledges. It then releases its power request. An active OLED stays powered. The scanner is also available in OLED-disabled and filter builds.

For a panel that responds at `0x3C`, run:

```text
i2c_scan
trainer settings set oled_addr 0x3C
trainer settings show
```

Press RESET, then either front-panel button to initialize the display at the saved address. Use `trainer settings set oled_addr 0x3D` to restore the default. Match the address to the panel's hardware strap.

## Filter diagnostic and board samples

To run the separate 250 kHz filter test, build the same application with a separate output directory. Substitute the full path to `app` when using an external workspace.

```sh
west build -b waveform_workout -d build/filter app -- -DCONFIG_WORKOUT_FILTER_TEST=y
west flash -d build/filter
```

This image continuously plays the raw codes 1457, 1457, 324, 324 on both DACs at 1 MSample/s. It uses a dedicated 16-byte circular DMA buffer. Measure the connector amplitude and spectrum under the specified load. Flash `build/trainer` again to restore the front-panel exercises.

For a board-only check, build the Zephyr sample `deps/zephyr/samples/basic/blinky` for D12 or `deps/zephyr/samples/drivers/led/led_strip` for the pixel chain. Pass `-DBOARD_ROOT=<absolute path to firmware>` after `--` when building either sample.

## Firmware structure and host check

`app/src/lesson.c` defines the presets, physical pixel order, packed DAC samples and trigger sequences. `usb_console.c` initializes USB CDC ACM and monitors cable power and VDD independently of the trainer loop; Zephyr's serial shell handles terminal input and output. `outputs.c` uses circular DMA for waveform playback. TIM6 clocks both DACs except in XY drift, where TIM7 clocks B. In TRIG, TIM2 starts TIM21 over ITR0. Two internal TIM2 compares load the next A and B pulse widths through DMA halfway through each 100 µs period. The trigger tables store one byte per width. DMA expands each byte into a 16-bit timer compare value, which the timers latch at rollover. SPI2 uses separate DMA channels for the front-panel pixels. [STM32L0x2 reference manual, tables 51 and 95](https://www.st.com/resource/en/reference_manual/rm0376-ultralowpower-stm32l0x2-advanced-armbased-32bit-mcus-stmicroelectronics.pdf)

### DAC update rates

The [STM32L072 datasheet, table 67](https://www.st.com/resource/en/datasheet/stm32l072cb.pdf#page=109) specifies a maximum of 1 MS/s for small DAC steps. Larger transitions take longer to settle. At 1 MS/s the 24 MHz timer counts 24 ticks per update.

| Preset | Samples per cycle | Updates per channel |
| --- | ---: | ---: |
| 100 Hz sine, square or triangle | 1,000 | 100 kS/s |
| 1 kHz sine, square or triangle | 1,000 | 1 MS/s |
| 10 kHz sine, square or triangle | 100 | 1 MS/s |
| 1 kHz XY at 0°, 90° or 180° | 500 | 500 kS/s |
| XY drift, A, all blue presets | 998 | 1 MS/s |
| XY drift, B, blue VAL 1 | 958 | 960 kS/s |
| XY drift, B, blue VAL 2 | 921 | 923.08 kS/s |
| XY drift, B, blue VAL 3 | 855 | 857.14 kS/s |

The 2,000-byte DAC table holds one cycle of 1,000 shared 16-bit codes or 500 independent A/B pairs. For matching waveforms, DMA1 channels 2 and 4 read the same table and write separate DAC registers. A 1 Vpp, 1 kHz triangle advances about 2 mV per microsecond. At 100 Hz, a full cycle at 1 MS/s would require 20,000 bytes just for the shared table.

To shorten the pause during preset changes, the trainer calculates a quarter cycle of sine or triangle levels, rounds positive and negative excursions separately and mirrors the codes. A square wave needs only two codes. Fixed-phase XY uses the same sine for both channels, with B shifted by the selected number of quarter cycles. Each DAC latches phase zero first, then circular DMA plays phases 1 through the end of the cycle and wraps through phase zero.

XY drift uses two circular DMA streams without refill interrupts. For the blue presets, A reads a 998-sample sine from flash, one table per amplitude. TIM6 advances A every 24 ticks. This leaves the entire 2,000-byte RAM buffer available for one sine cycle on B. [TIM7 advances B](https://www.st.com/resource/en/reference_manual/rm0376-ultralowpower-stm32l0x2-advanced-armbased-32bit-mcus-stmicroelectronics.pdf#page=363) every 25, 26 or 28 ticks for blue VAL 1, 2 or 3. This keeps both channels above 850 samples per cycle and reduces the visible steps on B.

For other temporary drift requests, the firmware searches timer dividers and table lengths for the closest beat. A uses 500 samples at 500 kS/s. B can store one to three complete sine cycles in the other half of the RAM buffer, with at least 128 samples per cycle on average.

Temporary `freq` settings through 10 kHz use 32 to 1,000 shared samples in complete quadrants. Above 10 kHz the trainer first tries a single cycle with an even sample count. When that misses the requested rate, it also tries fitting several cycles into the same buffer at 1 MS/s. An odd number of cycles in an even number of samples keeps the average square-wave duty at 50%. Individual edges can shift by a sample. For example, `freq 123456` plays 119 cycles in 964 samples for a nominal 123,443.983 Hz.

From `firmware`, generate the flash tables at the board's 3,447 mV reference and run the host tests for state transitions, LED positions, waveform samples and trigger sequences.

```sh
mkdir -p build
python app/drift_sines.py build/drift_sines.h 3447
cc -std=c11 -Wall -Wextra -Werror -Iapp/src -Ibuild app/src/lesson.c tests/lesson_test.c -lm -o build/lesson-test
./build/lesson-test
```

The [Renode test plan](tests/renode/README.md) covers front-panel debounce, indicator timing, EEPROM recovery, the shell and optional OLED, USB supply thresholds and reconnects, and CPU sleep and wake. It includes Windows build and run commands.

## Application interfaces

| Hardware | Zephyr interface |
| --- | --- |
| Diagnostic LED and keys | `led0` drives D12. `sw0` reads MODE and `sw1` reads VALUE. A logical one means pressed. |
| Nine front-panel pixels | `led-strip` uses SPI2 MOSI on PB15. A 24 MHz internal system clock supplies the 3 MHz SPI bit clock. DMA1 channels 5 and 6 feed SPI2 while leaving channels 2 and 4 available for the DAC. |
| Analog outputs | `dac_a` selects A on PA5, DAC channel 2. Use `dac_b` for B on PA4, DAC channel 1. The `dual` DMA entry (DMA1 channel 2, request 9) writes B or packed A/B pairs. The `output-a` entry (DMA1 channel 4, request 15) writes A in shared-table playback and XY drift. TRIG reuses channel 4 for the marker. |
| Source switches and digital outputs | On `/zephyr,user`, `a-select-gpios` and `b-select-gpios` select analog when asserted. `a-digital-gpios` and `b-digital-gpios` drive the digital paths. For timer output, enable `&pwm_a` (TIM21 CH1) or `&pwm_b` (TIM2 CH2) in an application overlay. |
| STEMMA QT | `zephyr_i2c` is J6. Enable the `qt_vdd` regulator before the first transaction. The bus uses switched external pull-ups. The OLED build powers J6 for discovery and keeps it on while the panel is in use. |
| Native USB | `zephyr_udc0` uses HSI48 with clock recovery from USB frames. The application connects CDC ACM to `zephyr,console` and `zephyr,shell-uart`. `vbus-present-gpios` on `/zephyr,user` and the `volt-sensor0` supply-voltage reading gate USB attachment. |

At boot the trainer sends an all-off frame. With `led_timeout off`, a second frame lights the saved selection. At TP21 (marked **LED DATA**), check that all 216 high pulses in the first frame, including the first one for VAL 3, are about 333 ns wide. The 3 MHz encoding starts and ends each symbol low. A one is about 667 ns high. The nominal 1.00 µs zero-bit low interval is at the fitted LEDs' upper limit. After the last pulse, check that the data line stays low for at least 280 µs to latch the frame.
