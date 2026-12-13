*** Settings ***
Library    Collections
Documentation    Waveform Workout Rev 1 front panel, EEPROM, J6, and USB power monitoring.

*** Keywords ***
Create Trainer
    [Arguments]    ${panel_address}=${EMPTY}
    Execute Command    mach create
    Execute Command    machine LoadPlatformDescription @platforms/cpus/stm32l072.repl
    IF    '${panel_address}' != ''
        Execute Command    machine LoadPlatformDescriptionFromString "panel: Mocks.DummyI2CSlave @ i2c1 ${panel_address}"
        Create Log Tester    1
        Execute Command    logLevel -1 sysbus.i2c1.panel
    END
    Execute Command    sysbus LoadELF "${ELF}"
    Create Terminal Tester    sysbus.usart1    defaultPauseEmulation=True

Create Trainer With Pixels
    Create Trainer    0x3D
    Execute Command    include "${CURDIR}/PixelCapture.cs"
    Execute Command    machine LoadPlatformDescriptionFromString "pixels: Mocks.PixelCapture @ spi2"

Boot Trainer
    [Arguments]    ${expected}    ${vbus_pin}=true
    # PA15 is the active-low VBUS detector. High represents no cable.
    Execute Command    sysbus.gpioPortA OnGPIO 15 ${vbus_pin}
    Execute Command    sysbus.gpioPortB OnGPIO 12 true
    Execute Command    sysbus.gpioPortB OnGPIO 14 true
    Start Emulation
    Wait For Line On Uart    Playback request: ${expected}
    Execute Command    emulation RunFor "0.3"

Reset Trainer
    [Arguments]    ${expected}
    Execute Command    pause
    Execute Command    machine Reset
    Execute Command    sysbus LoadELF "${ELF}"
    Boot Trainer    ${expected}

Press Key
    [Arguments]    ${pin}    ${expected}
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} false
    Wait For Line On Uart    Playback request: ${expected}
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} true
    Execute Command    emulation RunFor "0.1"

Tap Key
    [Arguments]    ${pin}
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} false
    Execute Command    emulation RunFor "0.16"
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} true
    Execute Command    emulation RunFor "0.16"

Check J6 Power
    [Arguments]    ${powered}
    # STM32 GPIOB ODR bit 5 is active low.
    ${odr}=    Execute Command    sysbus ReadDoubleWord 0x50000414
    ${on}=    Evaluate    (int($odr.strip(), 0) & 0x20) == 0
    Should Be Equal    ${on}    ${powered}

Check D12
    [Arguments]    ${lit}
    # STM32 GPIOA ODR bit 2 is active high.
    ${odr}=    Execute Command    sysbus ReadDoubleWord 0x50000014
    ${on}=    Evaluate    (int($odr.strip(), 0) & 4) != 0
    Should Be Equal    ${on}    ${lit}

Check Heartbeat Command
    [Arguments]    ${command}    ${expected}
    Write Line To Uart    ${command}
    Wait For Line On Uart    ^heartbeat ${expected}$    treatAsRegex=true

Set Test Input
    [Arguments]    ${symbol}    ${value}
    Execute Command    sysbus WriteDoubleWord `sysbus GetSymbolAddress "${symbol}"` ${value}

Check Test Counter
    [Arguments]    ${symbol}    ${expected}
    ${value}=    Execute Command    sysbus ReadDoubleWord `sysbus GetSymbolAddress "${symbol}"`
    Should Be Equal As Integers    ${value}    ${expected}    ${symbol}

Check USB After Two Polls
    [Arguments]    ${enabled}    ${enable_calls}    ${disable_calls}
    Execute Command    emulation RunFor "0.22"
    Check Test Counter    test_stack_enabled    ${enabled}
    Check Test Counter    test_enable_calls    ${enable_calls}
    Check Test Counter    test_disable_calls    ${disable_calls}

Bounce Key During Shell Edit
    [Arguments]    ${pin}
    Create Trainer
    Boot Trainer    shape sine
    Tap Key    ${pin}
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} false
    Execute Command    emulation RunFor "0.002"
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} true
    Execute Command    emulation RunFor "0.002"
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} false
    Write Line To Uart    trainer settings set amp 500mVpp
    Wait For Line On Uart    Saved amp 500mVpp
    # Only the shell save has committed during the 30 ms key debounce.
    ${commit}=    Execute Command    sysbus ReadByte 0x0808001C
    Should Be Equal As Integers    ${commit}    0
    Execute Command    emulation RunFor "0.2"
    # Bounce on release too. Neither the held key nor release is another press.
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} true
    Execute Command    emulation RunFor "0.002"
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} false
    Execute Command    emulation RunFor "0.002"
    Execute Command    sysbus.gpioPortB OnGPIO ${pin} true
    Execute Command    emulation RunFor "0.15"
    # Both slots still have their original sequence numbers after exactly two saves.
    FOR    ${address}    ${seq}    IN    0x08080001    1    0x08080011    2
        ${actual}=    Execute Command    sysbus ReadByte ${address}
        Should Be Equal As Integers    ${actual}    ${seq}
    END

Check Pixel Frame
    [Arguments]    ${count}    @{green_pixels}    ${blue}=${None}
    ${received}=    Execute Command    sysbus.spi2.pixels LastFrame
    # GRB: green level 4 encodes as 44 44 46 44; red and blue are zero.
    ${pixels}=    Evaluate    ['44' * 12] * 9
    FOR    ${index}    IN    @{green_pixels}
        Set List Value    ${pixels}    ${index}    444446444444444444444444
    END
    IF    $blue is not None
        Set List Value    ${pixels}    ${blue}    444444444444444444444644
    END
    ${expected}=    Evaluate    ''.join($pixels)
    Should Be Equal    ${received.strip()}    ${expected}
    ${actual}=    Execute Command    sysbus.spi2.pixels FrameCount
    Should Be Equal As Integers    ${actual}    ${count}

Check Rainbow Command
    [Arguments]    ${command}    ${expected}
    Write Line To Uart    ${command}
    Wait For Line On Uart    ^rainbow ${expected}$    treatAsRegex=true

Read Rainbow Frame
    ${frame}=    Execute Command    sysbus.spi2.pixels LastFrame
    # Each GRB pixel has 24 encoded bits. Every pixel should be lit with its own hue.
    Should Match Regexp    ${frame.strip()}    ^[46]{216}$
    ${pixels}=    Evaluate    re.findall('(.{8})(.{8})(.{8})', $frame.strip())    modules=re
    Should Be True    ('44444444',) * 3 not in $pixels
    List Should Not Contain Duplicates    ${pixels}
    # The 4/6 encoding preserves channel order. Each primary should lead somewhere.
    ${dominant}=    Evaluate    {p.index(max(p)) for p in $pixels}
    Length Should Be    ${dominant}    3
    RETURN    ${pixels}

Observe CPU Sleep
    [Arguments]    ${wake_handler}    ${work_handler}
    Create Log Tester    1
    Execute Command    sysbus.cpu AddHookAtWfiStateChange 'self.InfoLog("trainer sleep" if isInWfi else "trainer wake")'
    # Trace the ELF handlers to distinguish GPIO from SysTick on Cortex-M.
    FOR    ${symbol}    IN    ${wake_handler}    ${work_handler}
        Execute Command    sysbus.cpu AddHook `sysbus GetSymbolAddress "${symbol}"` 'self.InfoLog("trainer handler ${symbol}")'
    END
    Wait For Log Entry    trainer sleep    pauseEmulation=True
    ${scr}=    Execute Command    sysbus ReadDoubleWord 0xE000ED10
    Should Be True    (int($scr.strip(), 0) & 4) == 0    Expected ordinary Sleep (SLEEPDEEP clear).

*** Test Cases ***
VALUE Press Advances Once And Survives Reset
    Create Trainer
    Boot Trainer    shape sine
    Tap Key    12
    Press Key    12    shape square
    Reset Trainer    shape square
    Write Line To Uart    trainer settings show
    Wait For Line On Uart    shape square

XY VALUE Cycles Through Green Phases And Three Saved Blue Drift Rates
    Create Trainer With Pixels
    Boot Trainer    shape sine
    Write Line To Uart    trainer settings set mode xy
    Wait For Line On Uart    Saved mode xy
    Write Line To Uart    led_timeout off
    Wait For Line On Uart    Saved led_timeout off
    # XY is pixel 4. VAL 1, 2 and 3 are wired to pixels 2, 1 and 0.
    Check Pixel Frame    2    4    2
    Press Key    12    xy 90deg
    Check Pixel Frame    3    4    1
    Press Key    12    xy 180deg
    Check Pixel Frame    4    4    0
    FOR    ${rate}    ${nominal}    ${pixel}    IN
    ...    0.1    0.084    2
    ...    0.3    0.251    1
    ...    0.5    0.502    0
        Press Key    12    xy drift${rate}
        Write Line To Uart    drift
        Wait For Line On Uart    drift ${rate}00 Hz (nominal ${nominal} Hz, preset)
        Reset Trainer    xy drift${rate}
        Check Pixel Frame    2    4    blue=${pixel}
        Write Line To Uart    drift
        Wait For Line On Uart    drift ${rate}00 Hz (nominal ${nominal} Hz, preset)
        # The next VALUE press must discard this override and advance one position.
        Write Line To Uart    drift 0.25
        Wait For Line On Uart    drift 0.250 Hz (nominal 0.250 Hz, temporary)
    END
    Press Key    12    xy 0deg
    Check Pixel Frame    4    4    2
    Reset Trainer    xy 0deg

Temporary Beat Frequency Only Restarts XY Drift Playback
    Create Trainer
    Boot Trainer    shape sine
    ${quarter}=    Set Variable    drift 0.250 Hz (nominal 0.250 Hz, temporary)
    Write Line To Uart    drift 0.25
    Wait For Line On Uart    ${quarter}
    Write Line To Uart    drift preset
    Wait For Line On Uart    drift 0.100 Hz (nominal 0.084 Hz, preset)
    Check Test Counter    test_playback_requests    1
    Write Line To Uart    xy drift0.3
    Wait For Line On Uart    Saved xy drift0.3
    Write Line To Uart    mode xy
    Wait For Line On Uart    Saved mode xy
    Check Test Counter    test_playback_requests    2
    ${before}=    Execute Command    sysbus ReadBytes 0x08080000 32
    # The matching temporary beat and preset use the same clocks and keep phase.
    Write Line To Uart    drift 0.3
    Wait For Line On Uart    drift 0.300 Hz (nominal 0.251 Hz, temporary)
    Write Line To Uart    drift preset
    Wait For Line On Uart    drift 0.300 Hz (nominal 0.251 Hz, preset)
    Check Test Counter    test_playback_requests    2
    Write Line To Uart    drift 0.25
    Wait For Line On Uart    ${quarter}
    FOR    ${invalid}    IN    0.049    20.001    1.2345    1Hz
        Write Line To Uart    drift ${invalid}
        Wait For Line On Uart    Use drift
    END
    Write Line To Uart    drift
    Wait For Line On Uart    ${quarter}
    Check Test Counter    test_playback_requests    3
    # A nearby request maps to the same timer and table, preserving phase.
    Write Line To Uart    drift 0.251
    Wait For Line On Uart    drift 0.251 Hz (nominal 0.250 Hz, temporary)
    Check Test Counter    test_playback_requests    3
    Write Line To Uart    drift preset
    Wait For Line On Uart    drift 0.300 Hz (nominal 0.251 Hz, preset)
    Check Test Counter    test_playback_requests    4
    Write Line To Uart    drift 0.25
    Wait For Line On Uart    ${quarter}
    ${after}=    Execute Command    sysbus ReadBytes 0x08080000 32
    Should Be Equal    ${after}    ${before}
    Reset Trainer    xy drift0.3
    Write Line To Uart    drift
    Wait For Line On Uart    drift 0.300 Hz (nominal 0.251 Hz, preset)
    Write Line To Uart    drift 0.25
    Wait For Line On Uart    ${quarter}
    Write Line To Uart    mode shape
    Wait For Line On Uart    Saved mode shape
    Write Line To Uart    mode xy
    Wait For Line On Uart    Saved mode xy
    Write Line To Uart    drift
    Wait For Line On Uart    ${quarter}
    Write Line To Uart    trainer settings set xy drift
    Wait For Line On Uart    Saved xy drift0.1
    Write Line To Uart    drift
    Wait For Line On Uart    drift 0.100 Hz (nominal 0.084 Hz, preset)

Uncommitted Newest Preset Falls Back To Previous Save
    Create Trainer
    Boot Trainer    shape sine
    Tap Key    14
    Press Key    12    shape square
    Press Key    12    shape triangle
    # Slot 1 contains the second save. Simulate losing its commit marker.
    Execute Command    sysbus WriteByte 0x0808001C 0
    Reset Trainer    shape square

Bad Checksum Falls Back Even With A Valid Commit Marker
    Create Trainer
    Boot Trainer    shape sine
    Tap Key    12
    Press Key    12    shape square
    Press Key    12    shape triangle
    # Change a valid shape index without updating the CRC.
    Execute Command    sysbus WriteByte 0x08080013 0
    Reset Trainer    shape square

Legacy Preset Upgrades And Sequence Wraps
    Create Trainer
    # Version 1, sequence 255, square wave; CRC-8/CCITT is 0x59.
    Execute Command    sysbus WriteDoubleWord 0x08080000 0x0100FF01
    Execute Command    sysbus WriteDoubleWord 0x08080004 0x00000102
    Execute Command    sysbus WriteDoubleWord 0x08080008 0x00005900
    Execute Command    sysbus WriteByte 0x0808000C 0xA5
    Boot Trainer    shape square
    Tap Key    12
    Write Line To Uart    trainer settings show
    Wait For Line On Uart    oled_addr 0x3D
    Wait For Line On Uart    led_timeout 2
    Wait For Line On Uart    board_id 0
    Press Key    12    shape triangle
    ${header}=    Execute Command    sysbus ReadWord 0x08080010
    Should Be Equal As Integers    ${header}    0x0004
    Reset Trainer    shape triangle

Version Two Preset Keeps OLED Address And Gains Checksummed LED Timeout
    Create Trainer
    # Version 2, sequence 1, square wave, OLED 0x3C, CRC-8/CCITT 0xF2.
    Execute Command    sysbus WriteDoubleWord 0x08080000 0x01000102
    Execute Command    sysbus WriteDoubleWord 0x08080004 0x00000102
    Execute Command    sysbus WriteDoubleWord 0x08080008 0x00F23C00
    Execute Command    sysbus WriteByte 0x0808000C 0xA5
    Boot Trainer    shape square
    Write Line To Uart    led_timeout
    Wait For Line On Uart    led_timeout 2
    Write Line To Uart    led_timeout 255
    Wait For Line On Uart    Saved led_timeout 255
    FOR    ${invalid}    IN    -1    256    2s    0x10
        Write Line To Uart    led_timeout ${invalid}
        Wait For Line On Uart    Use led_timeout
    END
    Reset Trainer    shape square
    Write Line To Uart    show
    Wait For Line On Uart    oled_addr 0x3C
    Wait For Line On Uart    led_timeout 255
    Wait For Line On Uart    board_id 0
    # Corrupt only the timeout in slot 1. Boot should fall back to slot 0.
    Execute Command    sysbus WriteByte 0x0808001A 0
    Reset Trainer    shape square
    Write Line To Uart    led_timeout
    Wait For Line On Uart    led_timeout 2

Version Three Preset Keeps Panel Settings And Gains Checksummed Board ID
    Create Trainer
    # Version 3, sequence 1, square wave, OLED 0x3C, timeout 7, CRC-8/CCITT 0xDA.
    Execute Command    sysbus WriteDoubleWord 0x08080000 0x01000103
    Execute Command    sysbus WriteDoubleWord 0x08080004 0x00000102
    Execute Command    sysbus WriteDoubleWord 0x08080008 0xDA073C00
    Execute Command    sysbus WriteByte 0x0808000C 0xA5
    Boot Trainer    shape square
    Write Line To Uart    board_id
    Wait For Line On Uart    board_id 0
    Write Line To Uart    trainer settings set board_id 255
    Wait For Line On Uart    Saved board_id 255
    Reset Trainer    shape square
    Write Line To Uart    show
    Wait For Line On Uart    oled_addr 0x3C
    Wait For Line On Uart    led_timeout 7
    Wait For Line On Uart    board_id 255
    # Change only the ID in slot 1. Its CRC should force fallback to version 3.
    Execute Command    sysbus WriteByte 0x08080019 254
    Reset Trainer    shape square
    Write Line To Uart    board_id
    Wait For Line On Uart    board_id 0

Board ID Survives Button Edits And Can Be Cleared
    Create Trainer
    Boot Trainer    shape sine
    Write Line To Uart    board_id
    Wait For Line On Uart    board_id 0
    FOR    ${command}    IN    board_id 1    trainer settings set board_id 1
        Write Line To Uart    ${command}
        Wait For Line On Uart    Saved board_id 1
    END
    FOR    ${invalid}    IN    -1    +1    256    1x    0x10
        Write Line To Uart    board_id ${invalid}
        Wait For Line On Uart    Use board_id
    END
    # Repeated and invalid IDs must leave the second slot untouched.
    ${header}=    Execute Command    sysbus ReadWord 0x08080010
    Should Be Equal As Integers    ${header}    0
    Check Test Counter    test_playback_requests    1
    Tap Key    12
    Press Key    12    shape square
    Reset Trainer    shape square
    Write Line To Uart    trainer settings show
    Wait For Line On Uart    board_id 1
    Write Line To Uart    board_id 0
    Wait For Line On Uart    Saved board_id 0
    Reset Trainer    shape square
    Write Line To Uart    board_id
    Wait For Line On Uart    board_id 0

Version Reports The Running Build And Current Board ID Without Editing The Preset
    Create Trainer
    Boot Trainer    shape sine
    ${before}=    Execute Command    sysbus ReadBytes 0x08080000 32
    Write Line To Uart    app version
    Wait For Line On Uart    ^0[.]1[.]0$    treatAsRegex=true
    Write Line To Uart    app build-version
    ${build}=    Wait For Line On Uart    ^(?:([0-9]+)-g([0-9a-f]{8})(-dirty)?|unknown)$    treatAsRegex=true
    IF    '${build.Line}' == 'unknown'
        ${expected}=    Set Variable    Build unknown
    ELSE
        ${suffix}=    Set Variable If    '-dirty' in '${build.Line}'    ${SPACE}-dirty    ${EMPTY}
        ${expected}=    Set Variable    Build ${build.Groups[0]} (${build.Groups[1]})${suffix}
    END
    FOR    ${id}    IN    0    42
        IF    ${id} != 0
            Write Line To Uart    board_id ${id}
            Wait For Line On Uart    Saved board_id ${id}
            ${before}=    Execute Command    sysbus ReadBytes 0x08080000 32
        END
        Write Line To Uart    version
        Wait For Line On Uart    Waveform Workout v0.1.0
        ${summary}=    Wait For Line On Uart    Build
        Should Be Equal    ${summary.Line}    ${expected}
        Wait For Line On Uart    Console UART
        Wait For Line On Uart    Board ID ${id}
        Wait For Line On Uart    Zephyr 4.5.0
        ${after}=    Execute Command    sysbus ReadBytes 0x08080000 32
        Should Be Equal    ${after}    ${before}
        Check Test Counter    test_playback_requests    1
    END

MODE Selects Amplitude And Shell Edits Persist
    Create Trainer
    Boot Trainer    shape sine
    Tap Key    14
    Execute Command    sysbus.gpioPortB OnGPIO 14 false
    Execute Command    emulation RunFor "0.1"
    Execute Command    sysbus.gpioPortB OnGPIO 14 true
    Execute Command    emulation RunFor "0.1"
    Write Line To Uart    trainer settings show
    Wait For Line On Uart    mode amp
    Write Line To Uart    trainer settings set amp 500mVpp
    Wait For Line On Uart    Saved amp 500mVpp
    Reset Trainer    amp 500mVpp

Native Shell Shortcuts Share The Saved Trainer Preset
    Create Trainer
    Boot Trainer    shape sine
    Write Line To Uart    freq
    Wait For Line On Uart    freq 1kHz
    FOR    ${field}    ${input}    ${expected}    IN
    ...    mode     xy         xy
    ...    shape    triangle   triangle
    ...    amp      500mvpp    500mVpp
    ...    freq     10khz      10kHz
    ...    dc       500mv      500mV
    ...    xy       drift      drift0.1
    ...    trig     missing    missing
        Write Line To Uart    ${field} ${input}
        Wait For Line On Uart    Saved ${field} ${expected}
        Write Line To Uart    ${field}
        Wait For Line On Uart    ${field} ${expected}
    END
    Write Line To Uart    oled_addr 0x3c
    Wait For Line On Uart    Saved oled_addr 0x3C for next boot
    Write Line To Uart    oled_addr
    Wait For Line On Uart    oled_addr 0x3C
    Write Line To Uart    freq 123Hz
    Wait For Line On Uart    Valid values for freq
    Reset Trainer    xy drift0.1
    Write Line To Uart    trainer settings show
    Wait For Line On Uart    mode xy
    Wait For Line On Uart    oled_addr 0x3C
    Wait For Line On Uart    freq 10kHz
    Write Line To Uart    trainer settings set shape square
    Wait For Line On Uart    Saved shape square
    Write Line To Uart    show
    Wait For Line On Uart    mode xy
    Wait For Line On Uart    shape square
    Wait For Line On Uart    trig missing

Numeric Frequency Reports Timer Rounding Without Writing EEPROM
    Create Trainer
    Boot Trainer    shape sine
    ${before}=    Execute Command    sysbus ReadBytes 0x08080000 32
    FOR    ${hz}    ${nominal}    IN
    ...    1         1.000
    ...    10000     10000.000
    ...    1234      1234.060
    ...    65536     65533.981
    ...    123456    123443.983
    ...    250000    250000.000
        Write Line To Uart    freq ${hz}
        Wait For Line On Uart    freq_hz ${hz} (nominal ${nominal} Hz, temporary)
    END
    FOR    ${invalid}    IN    0    250001    250kHz    -1    +1    1.5    0x10    4294967297
        Write Line To Uart    freq ${invalid}
        Wait For Line On Uart    Valid values for freq
    END
    Write Line To Uart    freq
    Wait For Line On Uart    freq_hz 250000 (nominal 250000.000 Hz, temporary)
    Write Line To Uart    trainer settings show
    Wait For Line On Uart    freq 1kHz
    Wait For Line On Uart    freq_hz 250000 (nominal 250000.000 Hz, temporary)
    Check Test Counter    test_playback_requests    7
    Write Line To Uart    freq preset
    Wait For Line On Uart    ^freq 1kHz$    treatAsRegex=true
    Check Test Counter    test_playback_requests    8
    ${after}=    Execute Command    sysbus ReadBytes 0x08080000 32
    Should Be Equal    ${after}    ${before}

Frequency Overrides Survive Waveform Edits Until Preset Selection Or Reset
    Create Trainer With Pixels
    Boot Trainer    shape sine
    Write Line To Uart    mode xy
    Wait For Line On Uart    Saved mode xy
    Write Line To Uart    freq 4321
    Wait For Line On Uart    freq_hz 4321
    Check Test Counter    test_playback_requests    2
    Write Line To Uart    mode shape
    Wait For Line On Uart    Saved mode shape
    Write Line To Uart    shape square
    Wait For Line On Uart    Saved shape square
    Write Line To Uart    amp 500mVpp
    Wait For Line On Uart    Saved amp 500mVpp
    Write Line To Uart    freq
    Wait For Line On Uart    freq_hz 4321
    # Explicitly reselecting the saved preset also clears the override.
    Write Line To Uart    trainer settings set freq 1kHz
    Wait For Line On Uart    Saved freq 1kHz
    Check Test Counter    test_playback_requests    6
    Write Line To Uart    freq
    Wait For Line On Uart    ^freq 1kHz$    treatAsRegex=true
    Write Line To Uart    mode freq
    Wait For Line On Uart    Saved mode freq
    Write Line To Uart    freq 4321
    Wait For Line On Uart    freq_hz 4321
    Tap Key    12
    # The FREQ row stays green and the center value LED is blue.
    ${frame}=    Execute Command    sysbus.spi2.pixels LastFrame
    Should Be Equal    ${frame.strip()[24:48]}    444444444444444444444644
    Should Be Equal    ${frame.strip()[144:168]}    444446444444444444444444
    Press Key    12    freq 10kHz
    Write Line To Uart    freq
    Wait For Line On Uart    ^freq 10kHz$    treatAsRegex=true
    Write Line To Uart    freq 4321
    Wait For Line On Uart    freq_hz 4321
    Reset Trainer    freq 10kHz
    Write Line To Uart    freq
    Wait For Line On Uart    ^freq 10kHz$    treatAsRegex=true

Missing OLED Releases J6 And Allows Panel Edits
    Create Trainer
    Boot Trainer    shape sine
    Check J6 Power    ${False}
    Write Line To Uart    i2c_scan
    Wait For Line On Uart    0 device(s) found on J6
    Check J6 Power    ${False}
    Tap Key    12
    Check J6 Power    ${False}
    Press Key    12    shape square

Default OLED Address Appears On J6
    Create Trainer    0x3D
    Boot Trainer    shape sine
    Check J6 Power    ${False}
    Tap Key    12
    Check J6 Power    ${True}
    Wait For Log Entry    i2c1.panel: Received 2 bytes: [0x0, 0xAF]
    Write Line To Uart    i2c_scan
    Wait For Line On Uart    0x3D
    Wait For Line On Uart    1 device(s) found on J6
    Check J6 Power    ${True}

OLED Redraws Only On Visible Changes Or Wake
    Create Trainer    0x3D
    Boot Trainer    shape sine
    # Each framebuffer write begins with the SSD1306 addressing and column commands.
    ${frame}=    Set Variable    i2c1.panel: Received 9 bytes: [0x0, 0x20, 0x0, 0x21, 0x0, 0x7F, 0x22, 0x0, 0x7]
    Tap Key    12
    Wait For Log Entry    ${frame}    timeout=0
    Write Line To Uart    amp 200mVpp
    Wait For Line On Uart    Saved amp 200mVpp
    Should Not Be In Log    ${frame}    timeout=0
    # SHAPE sine and AMP 200mVpp both use value index zero.
    Tap Key    14
    Wait For Log Entry    ${frame}    timeout=0
    Should Not Be In Log    ${frame}    timeout=0
    Tap Key    12
    Wait For Log Entry    ${frame}    timeout=0
    Execute Command    emulation RunFor "2.1"
    Check J6 Power    ${False}
    Should Not Be In Log    ${frame}    timeout=0
    Tap Key    12
    Wait For Log Entry    ${frame}    timeout=0
    # FREQ must cache all 32 bits. These two requests have the same low 16 bits.
    Write Line To Uart    mode freq
    Wait For Line On Uart    Saved mode freq
    Wait For Log Entry    ${frame}    timeout=0
    Write Line To Uart    freq 250000
    Wait For Line On Uart    freq_hz 250000
    Wait For Log Entry    ${frame}    timeout=0
    Write Line To Uart    freq 250000
    Wait For Line On Uart    freq_hz 250000
    Should Not Be In Log    ${frame}    timeout=0
    Write Line To Uart    freq 53392
    Wait For Line On Uart    freq_hz 53392
    Wait For Log Entry    ${frame}    timeout=0

Saved Alternate OLED Address Selects Display On Next Boot
    Create Trainer    0x3C
    Boot Trainer    shape sine
    Check J6 Power    ${False}
    Write Line To Uart    trainer settings set oled_addr 0x3C
    Wait For Line On Uart    Saved oled_addr 0x3C for next boot
    Reset Trainer    shape sine
    Check J6 Power    ${False}
    Tap Key    14
    Check J6 Power    ${True}
    Wait For Log Entry    i2c1.panel: Received 2 bytes: [0x0, 0xAF]
    Write Line To Uart    i2c_scan
    Wait For Line On Uart    0x3C
    Wait For Line On Uart    1 device(s) found on J6

USB Attach And Detach Respect Both Millivolt Boundaries
    Create Trainer
    Boot Trainer    shape sine
    Set Test Input    test_vdd_mv    3099
    Execute Command    sysbus.gpioPortA OnGPIO 15 false
    Check USB After Two Polls    0    0    0
    Set Test Input    test_vdd_mv    3100
    Check USB After Two Polls    1    1    0
    Set Test Input    test_vdd_mv    3000
    Check USB After Two Polls    1    1    0
    Set Test Input    test_vdd_mv    2999
    Check USB After Two Polls    0    1    1
    Set Test Input    test_vdd_mv    3099
    Check USB After Two Polls    0    1    1
    Set Test Input    test_vdd_mv    3100
    Check USB After Two Polls    1    2    1

Repeated Cable Reconnects Preserve Standalone Playback
    Create Trainer
    Boot Trainer    shape sine    vbus_pin=false
    Check USB After Two Polls    1    1    0
    FOR    ${cycle}    IN RANGE    1    4
        Execute Command    sysbus.gpioPortA OnGPIO 15 true
        Check USB After Two Polls    0    ${cycle}    ${cycle}
        IF    ${cycle} == 1
            Tap Key    12
            Press Key    12    shape square
        END
        Set Test Input    test_vdd_mv    3050
        Execute Command    sysbus.gpioPortA OnGPIO 15 false
        Check USB After Two Polls    0    ${cycle}    ${cycle}
        Set Test Input    test_vdd_mv    3447
        Check USB After Two Polls    1    ${cycle + 1}    ${cycle}
    END
    Check Test Counter    test_playback_requests    2
    Check Test Counter    test_idle_requests    0
    Write Line To Uart    trainer settings show
    Wait For Line On Uart    shape square

Failed Supply Read Detaches And Recovery Reattaches
    Create Trainer
    Boot Trainer    shape sine    vbus_pin=false
    Check USB After Two Polls    1    1    0
    FOR    ${fault}    IN RANGE    1    3
        Set Test Input    test_sensor_fault    ${fault}
        Check USB After Two Polls    0    ${fault}    ${fault}
        Set Test Input    test_sensor_fault    0
        Check USB After Two Polls    1    ${fault + 1}    ${fault}
    END

Failed Stack Transitions Are Retried
    Create Trainer
    Boot Trainer    shape sine
    Set Test Input    test_fail_next_transition    1
    Execute Command    sysbus.gpioPortA OnGPIO 15 false
    Check USB After Two Polls    1    2    0
    Set Test Input    test_fail_next_transition    1
    Execute Command    sysbus.gpioPortA OnGPIO 15 true
    Check USB After Two Polls    0    2    2

Bouncing VALUE And Shell Edit Both Persist
    Bounce Key During Shell Edit    12
    Check Test Counter    test_playback_requests    3
    Reset Trainer    shape square
    Write Line To Uart    trainer settings show
    Wait For Line On Uart    amp 500mVpp

Bouncing MODE And Shell Edit Both Persist
    Bounce Key During Shell Edit    14
    Check Test Counter    test_playback_requests    2
    Reset Trainer    amp 500mVpp

Panel Edit Restarts Two Second Indicator Timeout
    Create Trainer With Pixels
    Boot Trainer    shape sine
    Check Pixel Frame    1
    Check J6 Power    ${False}
    Write Line To Uart    trainer settings set amp 500mVpp
    Wait For Line On Uart    Saved amp 500mVpp
    Check Pixel Frame    1
    Check J6 Power    ${False}
    Tap Key    12
    Check Pixel Frame    2    7    2
    Check J6 Power    ${True}
    Execute Command    emulation RunFor "1.1"
    Press Key    12    shape square
    Check Pixel Frame    3    7    1
    ${lit}=    Execute Command    sysbus.spi2.pixels FrameTimeMs
    Execute Command    emulation RunFor "1.4"
    Write Line To Uart    trainer settings set oled_addr 0x3D
    Wait For Line On Uart    Saved oled_addr 0x3D for next boot
    Execute Command    emulation RunFor "0.3"
    Check Pixel Frame    4    7    1
    Check J6 Power    ${True}
    Execute Command    emulation RunFor "0.2"
    Check Pixel Frame    5
    Check J6 Power    ${False}
    ${dark}=    Execute Command    sysbus.spi2.pixels FrameTimeMs
    ${elapsed}=    Evaluate    int($dark.strip(), 0) - int($lit.strip(), 0)
    Should Be True    1980 <= ${elapsed} <= 2020    Indicator timeout was ${elapsed} ms.
    Tap Key    14
    Check J6 Power    ${True}
    Check Pixel Frame    6    7    1
    # Select the third SHAPE value: VAL 3 is the first pixel on the wire.
    Press Key    12    shape triangle
    Check Pixel Frame    7    7    0
    Wait For Log Entry    i2c1.panel: Received 2 bytes: [0x0, 0xAF]
    Wait For Log Entry    i2c1.panel: Received 2 bytes: [0x0, 0xAF]
    Check Test Counter    test_playback_requests    4
    Check Test Counter    test_idle_requests    0

Longer LED Timeout Restarts On Press Without Keeping OLED Awake
    Create Trainer With Pixels
    Boot Trainer    shape sine
    Write Line To Uart    led_timeout 4
    Wait For Line On Uart    Saved led_timeout 4
    Check Pixel Frame    1
    Tap Key    12
    Execute Command    emulation RunFor "2.1"
    Check J6 Power    ${False}
    Check Pixel Frame    2    7    2
    Tap Key    12
    Check J6 Power    ${True}
    Execute Command    emulation RunFor "3.6"
    Check J6 Power    ${False}
    Check Pixel Frame    3    7    1
    Execute Command    emulation RunFor "0.2"
    Check Pixel Frame    4
    # Shortening a running countdown leaves the OLED on its own two-second timer.
    Tap Key    14
    Check Pixel Frame    5    7    1
    Write Line To Uart    led_timeout 1
    Wait For Line On Uart    Saved led_timeout 1
    Execute Command    emulation RunFor "0.8"
    Check Pixel Frame    6    7    1
    Execute Command    emulation RunFor "0.3"
    Check Pixel Frame    7
    Check J6 Power    ${True}
    Check Test Counter    test_playback_requests    2

Disabled LED Timeout Survives USB Removal And Battery Boot
    Create Trainer With Pixels
    Boot Trainer    shape sine    vbus_pin=false
    Write Line To Uart    led_timeout off
    Wait For Line On Uart    Saved led_timeout off
    Check Pixel Frame    2    7    2
    Check J6 Power    ${False}
    Execute Command    emulation RunFor "2.2"
    Check Pixel Frame    2    7    2
    Execute Command    sysbus.gpioPortA OnGPIO 15 true
    Check USB After Two Polls    0    1    1
    Execute Command    emulation RunFor "2.2"
    Check Pixel Frame    2    7    2
    Check Test Counter    test_playback_requests    1
    Reset Trainer    shape sine
    Write Line To Uart    led_timeout
    Wait For Line On Uart    led_timeout off
    Check Pixel Frame    2    7    2
    Check J6 Power    ${False}
    Tap Key    12
    Check J6 Power    ${True}
    Execute Command    emulation RunFor "2.2"
    Check J6 Power    ${False}
    Check Pixel Frame    3    7    1
    Write Line To Uart    trainer settings set led_timeout 1
    Wait For Line On Uart    Saved led_timeout 1
    Check Pixel Frame    4    7    1
    Execute Command    emulation RunFor "1.1"
    Check Pixel Frame    5
    Write Line To Uart    led_timeout 0
    Wait For Line On Uart    Saved led_timeout off
    Check Pixel Frame    6    7    1
    Check Test Counter    test_playback_requests    2

Rainbow Command Cycles All Nine Pixels Until Stopped Or Reset
    Create Trainer With Pixels
    Boot Trainer    shape sine
    ${before}=    Execute Command    sysbus ReadBytes 0x08080000 32
    Check Rainbow Command    rainbow    off
    Check Rainbow Command    rainbow on    on
    ${first}=    Read Rainbow Frame
    # In GRB order, SHAPE starts red, DC green and VAL 1 blue. Peak level is 12.
    ${dark}=    Set Variable    44444444
    ${peak}=    Set Variable    44446644
    Should Be True    $first[7] == ($dark, $peak, $dark)
    Should Be True    $first[5] == ($peak, $dark, $dark)
    Should Be True    $first[2] == ($dark, $dark, $peak)
    Execute Command    emulation RunFor "0.4"
    ${second}=    Read Rainbow Frame
    FOR    ${i}    IN RANGE    9
        Should Not Be Equal    ${first}[${i}]    ${second}[${i}]
    END
    Check J6 Power    ${False}
    Write Line To Uart    rainbow invalid
    Wait For Line On Uart    Use rainbow
    Check Rainbow Command    rainbow    on
    Check Rainbow Command    rainbow off    off
    ${stopped}=    Execute Command    sysbus.spi2.pixels FrameCount
    Execute Command    emulation RunFor "0.3"
    Check Pixel Frame    ${stopped}
    Check Rainbow Command    rainbow toggle    on
    ${after}=    Execute Command    sysbus ReadBytes 0x08080000 32
    Should Be Equal    ${after}    ${before}
    Check Test Counter    test_playback_requests    1
    Reset Trainer    shape sine
    Check Rainbow Command    rainbow    off
    Check Pixel Frame    1

Holding MODE For Three Seconds Toggles Rainbow Once Without Changing The Row
    Create Trainer With Pixels
    Boot Trainer    shape sine
    Execute Command    sysbus.gpioPortB OnGPIO 14 false
    Execute Command    emulation RunFor "2.9"
    Check Rainbow Command    rainbow    off
    Check J6 Power    ${False}
    Execute Command    emulation RunFor "0.25"
    Read Rainbow Frame
    Execute Command    emulation RunFor "3.1"
    Execute Command    sysbus.gpioPortB OnGPIO 14 true
    Execute Command    emulation RunFor "0.1"
    Check Rainbow Command    rainbow    on
    Read Rainbow Frame
    Check J6 Power    ${False}
    ${commit}=    Execute Command    sysbus ReadByte 0x0808000C
    Should Be Equal As Integers    ${commit}    0
    # A second hold with always-on indicators must restore the original selection.
    Write Line To Uart    led_timeout off
    Wait For Line On Uart    Saved led_timeout off
    ${before}=    Execute Command    sysbus ReadBytes 0x08080000 32
    Execute Command    sysbus.gpioPortB OnGPIO 14 false
    Execute Command    emulation RunFor "3.2"
    Check Rainbow Command    rainbow    off
    ${stopped}=    Execute Command    sysbus.spi2.pixels FrameCount
    Execute Command    sysbus.gpioPortB OnGPIO 14 true
    Execute Command    emulation RunFor "0.1"
    Check Pixel Frame    ${stopped}    7    2
    ${after}=    Execute Command    sysbus ReadBytes 0x08080000 32
    Should Be Equal    ${after}    ${before}
    Check Test Counter    test_playback_requests    1

Battery Heartbeat Leaves The Panel Asleep
    Create Trainer    0x3D
    Boot Trainer    shape sine
    Execute Command    sysbus.cpu AddHook `sysbus GetSymbolAddress "check_power"` 'self.InfoLog("unexpected USB poll")'
    Execute Command    emulation RunFor "4.5"
    Should Not Be In Log    unexpected USB poll    timeout=0
    Execute Command    sysbus.cpu AddHook `sysbus GetSymbolAddress "heartbeat"` 'self.InfoLog("D12 timer")'
    Wait For Log Entry    D12 timer    pauseEmulation=True
    Execute Command    emulation RunFor "0.005"
    Check D12    ${True}
    Execute Command    emulation RunFor "0.020"
    Check D12    ${False}
    Check J6 Power    ${False}
    Check Test Counter    test_playback_requests    1

Heartbeat Command Stops A Pulse Until Reenabled Or Reset
    Create Trainer    0x3D
    Boot Trainer    shape sine
    ${before}=    Execute Command    sysbus ReadBytes 0x08080000 32
    Check Heartbeat Command    heartbeat    on
    Execute Command    sysbus.cpu AddHook `sysbus GetSymbolAddress "heartbeat"` 'self.InfoLog("D12 timer")'
    Wait For Log Entry    D12 timer    timeout=6    pauseEmulation=True
    Execute Command    emulation RunFor "0.002"
    Check D12    ${True}
    Check Heartbeat Command    heartbeat off    off
    Check D12    ${False}
    Write Line To Uart    heartbeat invalid
    Wait For Line On Uart    Use heartbeat
    Check Heartbeat Command    heartbeat    off
    Execute Command    emulation RunFor "5.1"
    Should Not Be In Log    D12 timer    timeout=0
    Check D12    ${False}
    Check Heartbeat Command    heartbeat on    on
    Wait For Log Entry    D12 timer    timeout=6    pauseEmulation=True
    Execute Command    emulation RunFor "0.005"
    Check D12    ${True}
    Execute Command    emulation RunFor "0.020"
    Check D12    ${False}
    Check Heartbeat Command    heartbeat off    off
    Check J6 Power    ${False}
    Check Test Counter    test_playback_requests    1
    ${after}=    Execute Command    sysbus ReadBytes 0x08080000 32
    Should Be Equal    ${after}    ${before}
    Reset Trainer    shape sine
    Check Heartbeat Command    heartbeat    on

Heartbeat Command Preserves The Steady Fault Light
    Create Trainer    0x3D
    Boot Trainer    shape sine
    Check Heartbeat Command    heartbeat off    off
    Set Test Input    test_playback_fault    1
    Write Line To Uart    shape square
    Wait For Line On Uart    Update failed
    Check D12    ${True}
    Execute Command    sysbus.cpu AddHook `sysbus GetSymbolAddress "heartbeat"` 'self.InfoLog("D12 timer")'
    FOR    ${command}    IN    heartbeat    heartbeat off    heartbeat on
        Write Line To Uart    ${command}
        Wait For Line On Uart    heartbeat off (D12 held on by fault)
        Check D12    ${True}
    END
    Execute Command    emulation RunFor "5.1"
    Should Not Be In Log    D12 timer    timeout=0
    Check D12    ${True}
    Check Test Counter    test_playback_requests    2

Holding A Wake Press Through Timeout Leaves The Preset Alone
    Create Trainer    0x3D
    Boot Trainer    shape sine
    Execute Command    sysbus.gpioPortB OnGPIO 14 false
    Execute Command    emulation RunFor "0.4"
    Check J6 Power    ${True}
    Execute Command    emulation RunFor "1.8"
    Check J6 Power    ${False}
    Execute Command    sysbus.gpioPortB OnGPIO 14 true
    Execute Command    emulation RunFor "0.1"
    Check J6 Power    ${False}
    Tap Key    12
    Check J6 Power    ${True}
    Check Test Counter    test_playback_requests    1
    ${commit}=    Execute Command    sysbus ReadByte 0x0808000C
    Should Be Equal As Integers    ${commit}    0
    Press Key    12    shape square

VALUE Interrupt Wakes The Idle CPU
    Create Trainer
    Boot Trainer    shape sine
    Observe CPU Sleep    gpio_keys_interrupt    on_key
    Execute Command    sysbus.gpioPortB OnGPIO 12 false
    Wait For Log Entry    trainer wake
    Wait For Log Entry    trainer handler gpio_keys_interrupt    pauseEmulation=True
    Wait For Log Entry    trainer handler on_key    pauseEmulation=True
    Execute Command    sysbus.gpioPortB OnGPIO 12 true
    Wait For Log Entry    trainer sleep    pauseEmulation=True
    Check Test Counter    test_playback_requests    1
    ${commit}=    Execute Command    sysbus ReadByte 0x0808000C
    Should Be Equal As Integers    ${commit}    0

VBUS Edge Wakes The Idle CPU For USB
    Create Trainer
    Boot Trainer    shape sine
    Observe CPU Sleep    vbus_changed    check_power
    Execute Command    sysbus.gpioPortA OnGPIO 15 false
    Wait For Log Entry    trainer wake
    Wait For Log Entry    trainer handler vbus_changed    pauseEmulation=True
    Wait For Log Entry    trainer handler check_power    pauseEmulation=True
    Execute Command    pause
    Check USB After Two Polls    1    1    0
    Check Test Counter    test_playback_requests    1
    Check Test Counter    test_idle_requests    0
