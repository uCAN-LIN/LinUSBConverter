"""LIN timing measured on the wire with a Saleae logic analyzer.

The converters cannot report their own bit timing, break length or slot timing:
an instrument on the LIN line can. These tests check the LIN 2.2A limits that
ECUs depend on, with two converters on one bus (as in test_firmware_protocol.py)
and analyzer channel 0 on the LIN line (or on the RXD pin of one transceiver).

Skipped unless ``LUC_SALEAE=1``. Needs Logic 2 and ``pip install logic2-automation``.
Optional: ``LUC_SALEAE_CH`` (channel, default 0), ``LUC_SALEAE_RATE`` (digital
sample rate, default 4000000), ``LUC_SALEAE_APP`` (path of Logic.exe). Check the
analyzer's input range first: original Saleae Logic and most clones take 0-5 V
only, so with a 12 V LIN supply probe RXD instead of the LIN line.
"""
import bisect
import csv
import os
import statistics
import tempfile
import time

import pytest

from test_firmware_protocol import Dongle, assert_acked, pair, payload  # noqa: F401  (pair is a fixture)

BAUDS = {"S1": 19200, "S2": 9600}


# --------------------------------------------------------------------------- #
# Analyzer
# --------------------------------------------------------------------------- #
class Analyzer:
    def __init__(self, automation, manager, device_id):
        self.automation, self.manager, self.device_id = automation, manager, device_id
        self.channel = int(os.environ.get("LUC_SALEAE_CH", "0"))
        self.rate = int(os.environ.get("LUC_SALEAE_RATE", "4000000"))

    def capture(self, seconds):
        """Capture the LIN line -> Wire (digital transitions)."""
        a = self.automation
        cfg = a.LogicDeviceConfiguration(enabled_digital_channels=[self.channel],
                                         digital_sample_rate=self.rate)
        cap = self.manager.start_capture(
            device_id=self.device_id, device_configuration=cfg,
            capture_configuration=a.CaptureConfiguration(
                capture_mode=a.TimedCaptureMode(duration_seconds=seconds)))
        try:
            cap.wait()
            with tempfile.TemporaryDirectory() as d:
                cap.export_raw_data_csv(directory=d, digital_channels=[self.channel])
                with open(os.path.join(d, "digital.csv")) as f:
                    rows = list(csv.reader(f))[1:]
        finally:
            cap.close()
        return Wire([float(r[0]) for r in rows], [int(r[1]) for r in rows])


@pytest.fixture(scope="module")
def analyzer():
    if os.environ.get("LUC_SALEAE") != "1":
        pytest.skip("logic analyzer tests: set LUC_SALEAE=1")
    automation = pytest.importorskip("saleae.automation")
    try:
        manager = automation.Manager.connect(connect_timeout_seconds=3)   # Logic 2 already running
    except Exception:
        app = os.environ.get("LUC_SALEAE_APP", r"C:\Program Files\Logic\Logic.exe")
        manager = automation.Manager.launch(application_path=app if os.path.exists(app) else None)
    try:
        devices = [d for d in manager.get_devices() if not d.is_simulation]
        if not devices:
            pytest.skip("no logic analyzer connected")
        yield Analyzer(automation, manager, devices[0].device_id)
    finally:
        manager.close()


# --------------------------------------------------------------------------- #
# LIN decoding from the digital transitions
# --------------------------------------------------------------------------- #
class Wire:
    def __init__(self, t, v):
        self.t, self.v = t, v

    def level(self, x):
        i = bisect.bisect_right(self.t, x) - 1
        return self.v[i] if i >= 0 else 1

    def falling_after(self, x):
        i = bisect.bisect_left(self.t, x)
        while i < len(self.t) and self.v[i] != 0:
            i += 1
        return self.t[i] if i < len(self.t) else None

    def falling_between(self, a, b):
        i, out = bisect.bisect_left(self.t, a), []
        while i < len(self.t) and self.t[i] < b:
            if self.v[i] == 0:
                out.append(self.t[i])
            i += 1
        return out

    def low_width(self, x):
        """Length of the low phase that starts with the falling edge at ``x``."""
        i = bisect.bisect_left(self.t, x)
        return self.t[i + 1] - self.t[i] if i + 1 < len(self.t) else None

    def byte(self, start, bit):
        """UART byte (LSB first) whose start bit begins at ``start``; None on a framing error."""
        if self.level(start + 9.5 * bit) != 1:
            return None
        return sum(self.level(start + (n + 1.5) * bit) << n for n in range(8))

    def frames(self, bit):
        """Every complete LIN frame: break, sync, PID and the bytes after it."""
        t, v, out = self.t, self.v, []
        breaks = [(t[i], t[i + 1]) for i in range(1, len(t) - 1)      # 0: capture start, may cut a break
                  if v[i] == 0 and t[i + 1] - t[i] >= 11 * bit]
        for n, (b0, b1) in enumerate(breaks):
            nxt = breaks[n + 1][0] if n + 1 < len(breaks) else None
            if nxt is None:
                break                       # last frame may be cut by the capture end
            sync = self.falling_after(b1)
            if sync is None or sync > nxt or self.byte(sync, bit) != 0x55:
                continue
            pid_start = self.falling_after(sync + 9.5 * bit)
            if pid_start is None or pid_start > nxt:
                continue
            pid = self.byte(pid_start, bit)
            if pid is None:
                continue
            data, pos = [], pid_start
            while True:
                s = self.falling_after(pos + 9.5 * bit)
                if s is None or s >= nxt - bit:
                    break
                value = self.byte(s, bit)
                if value is None:
                    break
                data.append((s, value))
                pos = s
            out.append({
                "break": b0, "break_len": b1 - b0, "delimiter": sync - b1,
                "sync": sync, "sync_edges": self.falling_between(sync, sync + 9 * bit),
                "id": pid & 0x3F, "header_end": pid_start + 10 * bit,
                "data": data, "end": (data[-1][0] if data else pid_start) + 10 * bit,
            })
        return out


def span8(edges):
    """Bit time from a 0x55 byte: its first and fifth falling edge are 8 bits apart."""
    return (edges[4] - edges[0]) / 8 if len(edges) >= 5 else None


def run_and_capture(analyzer, m, s, speed, master_rows, slave_rows, seconds=2.0):
    s.cmd(speed)
    s.cmd("L")
    replies = [s.cmd(r) for r in slave_rows]
    m.cmd(speed)
    m.cmd("O")
    replies += [m.cmd(r) for r in master_rows]
    assert_acked(*replies)
    s.start()
    m.start()
    time.sleep(0.3)
    wire = analyzer.capture(seconds)
    for d in (m, s):
        d.cmd("C")
        d.cmd("S1")   # a custom baud rate would outlive the test
        d.drain()
    return wire


# --------------------------------------------------------------------------- #
# Tests
# --------------------------------------------------------------------------- #
@pytest.mark.parametrize("speed", ["S1", "S2"])
def test_header_and_frame_length_within_limits(analyzer, pair, speed):
    """LIN 2.2A: a header may take 1.4 x 34 bit times, a frame 1.4 x (34 + 10 x (N + 1)).
    The firmware sends byte by byte, so gaps between bytes count against this.
    1 and 8 byte frames, published by the master and answered by the slave."""
    m, s = pair
    bit = 1 / BAUDS[speed]
    lengths = {0x01: 1, 0x02: 8, 0x11: 1, 0x12: 8}
    wire = run_and_capture(analyzer, m, s, speed,
                           ["t0011A5", "t0028" + payload(2, 8), "r0111", "r0128"],
                           ["r0011", "r0028", "t01115A", "t0128" + payload(0x12, 8)])
    frames = [f for f in wire.frames(bit) if f["id"] in lengths]
    assert len(frames) >= 4 * 8, f"only {len(frames)} frames decoded"
    for f in frames:
        n = lengths[f["id"]]
        assert len(f["data"]) == n + 1, f"id {f['id']:#x}: {len(f['data'])} bytes decoded, expected {n + 1}"
        header_bits = (f["header_end"] - f["break"]) / bit
        frame_bits = (f["end"] - f["break"]) / bit
        assert header_bits <= 1.4 * 34, f"id {f['id']:#x}: header {header_bits:.1f} bits"
        assert frame_bits <= 1.4 * (34 + 10 * (n + 1)), \
            f"id {f['id']:#x}: frame {frame_bits:.1f} bits, max {1.4 * (34 + 10 * (n + 1)):.1f}"


@pytest.mark.parametrize("speed,baud", [("S1", 19200), ("S2", 9600), ("t0428B1", 10417)])
def test_bit_rate_on_wire(analyzer, pair, speed, baud):
    """Bit time from the master's sync byte and from 0x55 bytes the slave sends.
    LIN 2.2A allows the master 0.5% and a slave that does not resync 1.5%; both
    converters trim their clock to USB, so both are held to 0.5%."""
    m, s = pair
    bit = 1 / baud
    wire = run_and_capture(analyzer, m, s, speed, ["t0011A5", "r0118"], ["r0011", "t011855555555555555AA"])
    frames = wire.frames(bit)
    master = [span8(f["sync_edges"]) for f in frames]
    slave = [span8(wire.falling_between(st, st + 9 * bit))
             for f in frames if f["id"] == 0x11 for st, val in f["data"] if val == 0x55]
    master, slave = [x for x in master if x], [x for x in slave if x]
    assert len(master) >= 20 and len(slave) >= 20, (len(master), len(slave))
    for who, spans in (("master", master), ("slave", slave)):
        err = (statistics.mean(spans) / bit - 1) * 100
        assert abs(err) <= 0.5, f"{who} at {baud}: bit rate off by {err:+.2f}%"


@pytest.mark.parametrize("speed", ["S1", "S2"])
def test_break_and_delimiter_length(analyzer, pair, speed):
    """LIN 2.2A: the break is at least 13 bit times dominant, the break delimiter at
    least 1 bit recessive. Some ECUs ignore a shorter break.

    The transceiver's falling edge is faster than its rising edge, so at the
    analyzer's threshold every low phase looks about 1.4 us short and every high
    phase as much longer (the UART sends exactly 13 bits). That delay is measured
    from the 1-bit low pulses of the sync bytes and added back. Bit times are the
    master's own, from the frame's sync byte (the master clock may be 0.5% off).
    0.05 bit is allowed: that correction comes from 1-bit pulses and fits a long
    break only to about 1 us (measured with 3.13: 12.988-12.999 bits on one
    converter, 13.00 on the other). A firmware fault is a whole bit or more: the
    STM32 sends a 10 or 11 bit break when LIN mode is off."""
    m, s = pair
    bit = 1 / BAUDS[speed]
    wire = run_and_capture(analyzer, m, s, speed, ["t0011A5", "r0112"], ["r0011", "t0112BEEF"])
    frames = wire.frames(bit)
    assert len(frames) >= 10
    lows = [wire.low_width(e) for f in frames for e in f["sync_edges"]]
    edge = bit - statistics.mean(x for x in lows if x)          # low phases this much short
    assert 0 <= edge < 0.1 * bit, f"edge asymmetry {edge * 1e6:.2f} us"
    res = 2 / analyzer.rate
    own = [(f, span8(f["sync_edges"])) for f in frames]
    brk = min((f["break_len"] + edge + res) / b for f, b in own if b)
    delim = min((f["delimiter"] - edge + res) / b for f, b in own if b)
    assert brk >= 13 - 0.05, f"break {brk:.3f} bits (edge delay {edge * 1e6:.2f} us added)"
    assert delim >= 1 - 0.05, f"delimiter {delim:.3f} bits"


@pytest.mark.parametrize("slot_ms", [20, 100])
def test_slot_timing_on_wire(analyzer, pair, slot_ms):
    """Four slots of ``slot_ms`` (8 bytes, two published, two answered): every
    break-to-break time within 0.25 ms of the slot, the mean within 0.1%.
    Before 3.13 the 20 ms slots came out 19 or 20 ms."""
    m, s = pair
    p = f"{slot_ms:02X}"
    w = f"{min(slot_ms - 2, 0x30):02X}"
    master_rows = [f"T0{fid:02X}{p}{w}08" + payload(fid, 8) for fid in (1, 2)] + \
                  [f"R0{fid:02X}{p}{w}08" for fid in (0x11, 0x12)]
    slave_rows = ["r0018", "r0028", "t0118" + payload(0x11, 8), "t0128" + payload(0x12, 8)]
    wire = run_and_capture(analyzer, m, s, "S1", master_rows, slave_rows,
                           seconds=max(2.0, slot_ms * 4 * 12 / 1000))
    breaks = [f["break"] for f in wire.frames(1 / 19200)]
    gaps = [(b - a) * 1000 for a, b in zip(breaks, breaks[1:])]
    assert len(gaps) >= 40, len(gaps)
    worst = max(abs(g - slot_ms) for g in gaps)
    mean = statistics.mean(gaps)
    assert worst <= 0.25, f"slot {slot_ms} ms: worst {worst:.3f} ms off"
    assert abs(mean - slot_ms) <= slot_ms * 0.001, f"slot {slot_ms} ms: mean {mean:.3f} ms"
