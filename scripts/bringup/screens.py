"""Rev 1 room-temperature bench screens. Times in seconds and levels in tip volts."""

import math
from statistics import fmean, median

from .trainer import DRIFT_A_HZ, DRIFT_BEATS


CHANNELS = ("TP11_SW_OUT", "TP1_I_SOURCE", "TP2_I_LOAD", "TP7_VDD",
            "J2_OUT_A", "TP3_OUT_B", "TP23_BUF_A", "TP24_B_SEL")


class ScreenFailure(RuntimeError):
    pass


def require(condition, message):
    if not condition:
        raise ScreenFailure(message)


def window(name, value, low, high):
    require(low <= value <= high, f"{name}: {value:.6g} outside [{low:.6g}, {high:.6g}]")
    return value


def validate_record(traces):
    require(set(traces) == set(range(1, 9)), "Missing scope channel")
    first = traces[1]
    for ch, trace in traces.items():
        require(math.isfinite(trace.t0_s) and math.isfinite(trace.dt_s) and trace.dt_s > 0,
                f"CH{ch} invalid timebase")
        require(math.isclose(trace.dt_s, first.dt_s, rel_tol=1e-7) and
                abs(trace.t0_s-first.t0_s) <= .05*first.dt_s and
                len(trace.volts) == len(first.volts) >= 100, f"CH{ch} record misaligned or short")
        require(all(math.isfinite(v) for v in trace.volts), f"CH{ch} nonfinite sample")


def off_screen(traces):
    for ch in range(1, 9):
        peak = max(map(abs, traces[ch].volts))
        window(CHANNELS[ch-1] + ' off peak (V)', peak, 0, 0.20)


def startup_screen(traces):
    vdd = traces[4].volts
    require(max(vdd) < 3.60, f"TP7 reached {max(vdd):.3f} V at startup")
    require(vdd[0] < 0.25 and max(vdd) >= 3.35, "Capture missed cold VDD rise")


def rails(traces):
    vdd = traces[4].volts
    require(max(vdd) < 3.60, f"TP7 reached {max(vdd):.3f} V")
    for ch, low, high in ((1, 4.85, 5.15), (2, 3.95, 5.15), (3, 3.95, 5.15), (4, 3.35, 3.55)):
        values = traces[ch].volts
        window(f"{CHANNELS[ch-1]} minimum (V)", min(values), low, high)
        window(f"{CHANNELS[ch-1]} maximum (V)", max(values), low, high)
    before, after, load = (fmean(traces[ch].volts) for ch in (1, 2, 3))
    window("fuse + D11 drop (V)", before-after, -0.05, 1.05)
    window("fitted JP1 drop (V)", after-load, -0.075, 0.075)


def selector(traces, analog):
    vdd = fmean(traces[4].volts)
    limits = (0.9*vdd, vdd+0.10) if analog else (-0.10, 0.1*vdd)
    for extreme in (min, max):
        window("B_SEL (V)", extreme(traces[8].volts), *limits)


def reset_screen(traces):
    selector(traces, False)
    for ch in (5, 6):
        window(CHANNELS[ch-1] + ' held-reset peak (V)', max(map(abs, traces[ch].volts)), 0, 0.2)


def dc_screen(traces, target):
    selector(traces, True)
    for ch in (5, 6, 7):
        for extreme in (min, max):
            window(f"CH{ch} DC (V)", extreme(traces[ch].volts), target-0.025, target+0.025)


def rising(values, dt, center, swing):
    edges = []
    armed = False
    for i in range(1, len(values)):
        prev, v = values[i-1:i+1]
        if prev < center - 0.20*swing:
            armed = True
        if armed and prev <= center < v:
            edges.append((i-1 + (center-prev)/(v-prev))*dt)
            armed = False
    return edges


def waveform(traces, hz, vpp=1.0, shape="sine", phase=0):
    selector(traces, True)
    result = {}
    angles = {}
    for ch in (5, 6, 7):
        trace = traces[ch]
        values, dt = trace.volts, trace.dt_s
        require(dt*hz <= 1/40, f"CH{ch} needs at least 40 samples per cycle")
        peak_to_peak = window(f"CH{ch} Vpp", max(values)-min(values), vpp*0.95, vpp*1.05)
        midpoint = (max(values)+min(values))/2
        edges = rising(values, dt, midpoint+0.10*vpp, vpp)
        require(len(edges) >= 4, f"CH{ch} needs four rising crossings")
        periods = [b-a for a,b in zip(edges, edges[1:])]
        for period in periods:
            window(f"CH{ch} individual period (s)", period, 0.95/hz, 1.05/hz)
        mean_period = fmean(periods)
        window(f"CH{ch} mean period (s)", mean_period, 0.98/hz, 1.02/hz)
        # All three channels use A's complete cycles and common frequency. The
        # fundamental phase uses the whole record, including DAC sample holds.
        if ch == 5:
            start, end = math.ceil(edges[0]/dt), math.ceil(edges[-1]/dt)
            reference_period = mean_period
        mean_v = window(f"CH{ch} mean (V)", fmean(values[start:end]), 0.725, 0.775)
        omega = 2*math.pi/reference_period
        in_phase = sum((values[i]-mean_v)*math.sin(omega*i*dt) for i in range(start, end))
        quadrature = sum((values[i]-mean_v)*math.cos(omega*i*dt) for i in range(start, end))
        angle = math.atan2(quadrature, in_phase)
        angles[ch] = math.degrees(angle)
        errors = []
        for i in range(start, end):
            p = (i*dt/reference_period + angle/(2*math.pi)) % 1
            if shape == "square":
                if min(p, abs(p-0.5), 1-p) < 0.02:
                    continue  # allow finite edge slew
                level = 1 if p < 0.5 else -1
            elif shape == "triangle":
                level = 1 - 4*abs((p+0.25) % 1 - 0.5)
            else:
                level = math.sin(2*math.pi*p)
            errors.append((values[i] - (0.75 + vpp*level/2))**2)
        rms = window(f"CH{ch} {shape} template RMS error (V)", math.sqrt(fmean(errors)), 0, 0.08*vpp)
        result[f"CH{ch}"] = {"hz": 1/mean_period, "vpp": peak_to_peak, "mean_v": mean_v,
                            "template_error_v_rms": rms}
    for ch, target in ((6, phase), (7, 0)):
        angle = angles[ch]-angles[5]
        error = (angle-target+180) % 360-180
        window(f"CH{ch} lead vs A error (degrees)", error, -5, 5)
        result[f"CH{ch}"]["lead_deg"] = target+error
    return result


def pulses(trace, threshold):
    result = []
    start = None
    for i in range(1, len(trace.volts)):
        a, b = trace.volts[i-1], trace.volts[i]
        if (a <= threshold < b) or (a > threshold >= b):
            t = (i-1 + (threshold-a)/(b-a))*trace.dt_s
            if b > a:
                start = t
            elif start is not None:
                result.append((start, t-start))
                start = None
    return result


def trigger_widths(traces):
    selector(traces, False)
    vdd = fmean(traces[4].volts)
    for ch in (5, 6):
        values = traces[ch].volts
        window(f"CH{ch} logic low (V)", min(values), -0.15, 0.1*vdd)
        window(f"CH{ch} logic high (V)", max(values), 0.9*vdd, vdd+0.15)
    require(traces[5].dt_s <= 0.5e-6, "Insufficient resolution for pulse widths")
    a, b = (pulses(traces[ch], vdd/2) for ch in (5, 6))
    require(len(a) >= 7 and len(b) >= 2, "Too few complete A or B pulses")
    targets = (10, 40, 80)
    widths = [w*1e6 for t,w in a]
    offset = min(range(3), key=lambda i: abs(targets[i]-widths[0]))
    for i, width in enumerate(widths):
        target = targets[(offset+i)%3]
        window("A width (us)", width, target*.9, target*1.1)
    for series, period in ((a, 100e-6), (b, 300e-6)):
        for x,y in zip(series, series[1:]):
            window("trigger period (s)", y[0]-x[0], period*.98, period*1.02)
    narrow = [t for t,w in a if 9e-6 <= w <= 11e-6]
    for t,w in b:
        window("B mark width (us)", w*1e6, 9, 11)
        window("B alignment to narrow A (us)", min(abs(t-start) for start in narrow)*1e6, 0, 2)
    return {"first_A_widths_us": widths[:6], "median_B_width_us": median(w for _,w in b)*1e6}


def marker_screen(traces, missing):
    selector(traces, False)
    threshold = fmean(traces[4].volts)/2
    require(traces[5].dt_s <= 0.1e-6, 'Need at least 10 MS/s to resolve a 2 us pulse')
    a, b = (pulses(traces[ch], threshold) for ch in (5, 6))
    require(len(b) == 1, 'Expected one complete B marker')
    mark, width = b[0]
    window('B marker (us)', width*1e6, 9, 11)
    events = {offset: [w*1e6 for t,w in a if abs((t-mark)*1e6-offset) <= 2]
              for offset in (-100, 0, 100)}
    for offset in (-100, 100):
        require(len(events[offset]) == 1, f'Expected A pulse at marker {offset:+} us')
        window('normal A pulse (us)', events[offset][0], 45, 55)
    result = {'B_width_us': width*1e6}
    if missing:
        # Check the entire 100 us marked slot to catch a displaced or narrow extra pulse.
        trace = traces[5]
        blank = [v for i,v in enumerate(trace.volts) if -2e-6 <= i*trace.dt_s-mark <= 95e-6]
        require(blank and max(blank) < .1*2*threshold, 'Unexpected A activity in missing slot')
    else:
        require(len(events[0]) == 1, 'Expected one A pulse aligned with the B marker')
        result['rare_A_width_us'] = window('rare A pulse (us)', events[0][0], 1.8, 2.2)
    return result


def marker_interval(traces):
    selector(traces, False)
    trace = traces[6]
    require(trace.dt_s <= 4e-6, 'B-marker timing needs at least 250 kS/s')
    markers = pulses(trace, fmean(traces[4].volts)/2)
    require(len(markers) >= 2, 'Expected consecutive B markers in the long record')
    intervals = [window('B marker interval (s)', b[0]-a[0], .098, .102)
                 for a, b in zip(markers, markers[1:])]
    return {'B_marker_periods_s': intervals}


def drift_screen(traces):
    selector(traces, True)
    expected_beat = DRIFT_BEATS['drift0.5']  # Blue VAL 3 gives the most drift in 200 ms.
    frequencies = {}
    for ch, expected in ((5, DRIFT_A_HZ), (6, DRIFT_A_HZ + expected_beat), (7, DRIFT_A_HZ)):
        t = traces[ch]
        window(f'CH{ch} drift Vpp', max(t.volts)-min(t.volts), .95, 1.05)
        window(f'CH{ch} drift mean (V)', fmean(t.volts), .725, .775)
        require(t.dt_s <= 50e-6, 'Insufficient sampling rate for drift')
        edges = rising(t.volts, t.dt_s, .75, 1.)
        require(len(edges) >= 150, 'Need at least 150 cycles for the beat measurement')
        # Fit all crossings to reduce the effect of timing quantization on the beat.
        center = (len(edges)-1)/2
        slope = sum((i-center)*t for i,t in enumerate(edges)) / sum(
            (i-center)**2 for i in range(len(edges)))
        frequency = 1/slope
        frequencies[ch] = window(f'CH{ch} drift (Hz)', frequency, .98*expected, 1.02*expected)
    beat = window('B minus A (Hz)', frequencies[6]-frequencies[5], expected_beat-.08, expected_beat+.08)
    return {'A_hz': frequencies[5], 'B_hz': frequencies[6], 'B_minus_A_hz': beat}
