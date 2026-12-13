# Optimize Waveform Workout firmware

Act as the lead STM32 application engineer for Waveform Workout Rev 1. Implement and verify a focused firmware optimization on the current branch. Work with the coordinator and any assigned reviewers in the shared checkout. Read AGENTS.md and use the token-saving skill. Preserve other contributors' work. The coordinator owns the prompt, independent build comparisons, integration tests, commits and pushes. You own the playback implementation, its host tests and any related firmware documentation. Do not access hardware or change dependencies.

## Establish the baseline

Read firmware/README.md, the pinned Zephyr configuration, the actual paths through main.c, outputs.c and lesson.c, and the existing tests. Identify where the STM32L072CBT6 spends time with playback stopped, what runs in interrupt context, and what consumes scarce SRAM. Rank candidates by user impact, evidence and regression risk. Prioritize shortening the interruption when a preset changes. Also check the XY drift refill path. Coordinate any independent work on other subsystems with the lead before editing them.

## Implement the best supported changes

Use the 24 MHz Cortex-M0+ target, 128 KiB flash and 20 KiB SRAM as constraints. Favor simple integer calculations, reusing existing DMA storage and doing invariant work once per preset. Look for redundant divisions, repeated phases and duplicated channel calculations. Avoid large tables, heap allocations, extra wakeups and gratuitous rewrites. Do not trade accuracy or features for speed. Keep timing, timer setup, DMA widths and ownership, analog settling, the filter diagnostic, trigger patterns, sleep behavior, EEPROM compatibility and user interfaces intact.

Preserve exact DAC codes, channel orientation, sample rates, phase-zero priming and the circular sequence starting at phase one. Preserve drift continuity at every half-buffer boundary. Check bounds, integer rounding and overflow. Keep only improvements supported by evidence.

## Prove the result

Run the strict C11 host suite before and after. Extend it to exercise the production code, including every affected shape, amplitude, frequency and XY offset, buffer boundaries, wrapping, and relevant reference voltages. Compare against the baseline with an independent oracle. If changing drift, compare a full beat in uneven chunks. Quantify work saved with a reproducible before/after metric on the target code or a justified operation count. Distinguish estimates and simulation from bench measurements. Coordinate Zephyr USB, RTT, filter and Renode checks with the lead. Renode replaces the output driver, so verify real playback logic separately.

Report changed files, measured gains and costs, test commands and outcomes, and remaining bench checks. Leave changes in the working tree for the coordinator to verify, commit and push.
