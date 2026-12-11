"""Firmware tests over the raw serial (SLCAN-style) protocol.

These talk to the converter directly with pyserial instead of going through
``LUC`` so every reply and every reported frame can be checked byte for byte.

Single-dongle tests use ``master_port``. Two-dongle tests need both dongles on
one powered LIN bus: ``master_port`` runs as LIN master, ``slave_port`` as LIN
slave (or as monitor). Run the suite a second time with the ports swapped to
test both converters in both roles.
"""
import os
import time

import pytest
import serial

SPEEDS = ["S1", "S2"]  # 19200 / 9600 baud


class Dongle:
    def __init__(self, port):
        self.ser = serial.Serial(port, 115200, timeout=0.1, write_timeout=1)

    def cmd(self, line, wait=0.04):
        """Send one command, return everything received within ``wait``."""
        self.ser.write(line.encode() + b"\r")
        time.sleep(wait)
        return self.ser.read(500)

    def reset(self):
        self.ser.write(b"r2ff0\r")
        time.sleep(0.05)
        self.cmd("C")
        self.cmd("r30")  # checksum mode survives 'C', back to enhanced
        self.cmd("Z0")   # so do timestamps
        self.ser.reset_input_buffer()

    def start(self):
        self.ser.write(b"r1ff0\r")

    def drain(self):
        return self.ser.read(200000)

    def close(self):
        self.reset()
        self.ser.close()
        time.sleep(0.05)


def ack(reply):
    """Command reply lines without frame reports streamed by a running dongle."""
    return [l for l in reply.split(b"\r")[:-1] if not l.startswith(b"t")]


def assert_acked(*replies):
    for r in replies:
        assert ack(r) in ([b"z"], [b"Z"]), r


def frames(buf):
    """Parse 't0IILdata' reports -> ({id: [DATA_HEX, ...]}, [unparsable lines])."""
    out, junk = {}, []
    for l in buf.decode("ascii", "replace").split("\r"):
        if not l or l in ("z", "Z"):
            continue
        try:
            fid, n, data = int(l[2:4], 16), int(l[4], 16), l[5:]
            if l[0] == "t" and len(data) == 2 * n:
                out.setdefault(fid, []).append(data.upper())
                continue
        except (ValueError, IndexError):
            pass
        junk.append(l)
    return out, junk


def stamped(buf):
    """Parse 't0IILdataTTTT' reports (timestamps on) -> [(id, DATA_HEX, ms)]."""
    out = []
    for l in buf.decode("ascii", "replace").split("\r"):
        if l.startswith("t") and len(l) >= 9:
            n = int(l[4], 16)
            if len(l) == 5 + 2 * n + 4:
                out.append((int(l[2:4], 16), l[5:5 + 2 * n].upper(), int(l[-4:], 16)))
    return out


def payload(fid, n):
    return "".join(f"{(fid * 16 + i) & 0xFF:02X}" for i in range(n))


@pytest.fixture
def dongle(master_port):
    d = Dongle(master_port)
    d.reset()
    yield d
    d.close()


@pytest.fixture
def pair(master_port, slave_port):
    m, s = Dongle(master_port), Dongle(slave_port)
    m.reset()
    s.reset()
    yield m, s
    m.close()
    s.close()


def start_bus(m, s, speed, master_rows, slave_rows):
    """Configure slave then master (rows after speed: timeouts depend on baud) and start both."""
    s.cmd(speed)
    s.cmd("L")
    replies = [s.cmd(r) for r in slave_rows]
    m.cmd(speed)
    m.cmd("O")
    replies += [m.cmd(r) for r in master_rows]
    assert_acked(*replies)
    s.start()
    m.start()


def run_for(m, s, seconds):
    time.sleep(seconds)
    return frames(m.drain()), frames(s.drain())


# --------------------------------------------------------------------------- #
# Single dongle: command parser robustness
# --------------------------------------------------------------------------- #
def test_firmware_version_format(dongle):
    reply = dongle.cmd("v")
    assert reply.startswith(b"v") and len(reply) == 6, reply


@pytest.mark.parametrize("line", [
    "t0C2BEEF",  # length 0xB > 8
    "r00B9",     # length 9 > 8
    "t00B1",     # data missing
    "t0ZZ1AA",   # bad id
])
def test_malformed_row_rejected_and_table_still_usable(dongle, line):
    """A rejected row must not leave state behind that blocks later rows (fixed in 3.3)."""
    dongle.cmd("O")
    assert dongle.cmd("t0091AA") == b"z\r"   # longer command first: no stale bytes reused
    assert dongle.cmd(line) == b"\r"
    assert dongle.cmd("t0011A5") == b"z\r"


def test_table_holds_16_rows_and_rejects_17th(dongle):
    dongle.cmd("O")
    for i in range(16):
        assert dongle.cmd(f"t0{i:02X}1AA") == b"z\r"
    assert dongle.cmd("t0201AA") == b"\r"
    assert dongle.cmd("t0011BB") == b"z\r"   # updating an existing row still works


def test_invalid_custom_baudrate_rejected(dongle):
    assert b"Z" not in dongle.cmd("t04ZZZZ")


def test_commands_in_one_usb_packet(dongle):
    """slcand writes "C\rS1\r" at once; firmware 3.9 ran only the last command."""
    dongle.cmd("l")                       # open, so the 'C' matters
    reply = dongle.cmd("C\rS1\rv")
    assert reply.startswith(b"\r\rv") and reply.endswith(b"\r"), reply
    assert dongle.cmd("L") == b"\r"       # closed by the queued 'C', so 'L' is accepted


def test_timestamp_and_auto_checksum_commands(dongle):
    assert dongle.cmd("Z1") == b"\r"
    assert dongle.cmd("Z0") == b"\r"
    assert dongle.cmd("r32") == b"Z\r"
    assert dongle.cmd("t32") == b"Z\r"
    assert dongle.cmd("r30") == b"Z\r"


# --------------------------------------------------------------------------- #
# Two dongles: master <-> slave
# --------------------------------------------------------------------------- #
@pytest.mark.parametrize("speed", SPEEDS)
def test_all_lengths_both_directions(pair, speed):
    """Full 16-row table: master publishes ids 1..8 (len 1..8), slave answers 0x11..0x18 (len 1..8)."""
    m, s = pair
    master_rows = [f"t0{i:02X}{i}{payload(i, i)}" for i in range(1, 9)] + \
                  [f"r0{0x10 + i:02X}{i}" for i in range(1, 9)]
    slave_rows = [f"r0{i:02X}{i}" for i in range(1, 9)] + \
                 [f"t0{0x10 + i:02X}{i}{payload(0x10 + i, i)}" for i in range(1, 9)]
    start_bus(m, s, speed, master_rows, slave_rows)
    (mf, mjunk), (sf, sjunk) = run_for(m, s, 4)
    assert not mjunk and not sjunk
    for i in range(1, 9):
        assert set(sf.get(i, [])) == {payload(i, i)}, f"slave rx id {i:#x}"
        assert set(mf.get(0x10 + i, [])) == {payload(0x10 + i, i)}, f"master rx id {0x10 + i:#x}"
        assert len(sf[i]) >= 3 and len(mf[0x10 + i]) >= 3


@pytest.mark.parametrize("speed", SPEEDS)
def test_live_data_update(pair, speed):
    m, s = pair
    start_bus(m, s, speed, ["t0011A5", "r0111"], ["r0011", "t0111C3"])
    run_for(m, s, 0.5)
    m.cmd("t00115A")
    s.cmd("t0111EE")
    (mf, _), (sf, _) = run_for(m, s, 1.0)
    assert sf[0x01][-1] == "5A"
    assert mf[0x11][-1] == "EE"


@pytest.mark.parametrize("speed", SPEEDS)
def test_diagnostic_frames(pair, speed):
    """0x3C master request / 0x3D slave response, 8 bytes (classic checksum)."""
    m, s = pair
    start_bus(m, s, speed, ["t03C80102030405060708", "r03D8"], ["r03C8", "t03D81122334455667788"])
    (mf, _), (sf, _) = run_for(m, s, 2)
    assert set(sf.get(0x3C, [])) == {"0102030405060708"}
    assert set(mf.get(0x3D, [])) == {"1122334455667788"}


@pytest.mark.parametrize("speed", SPEEDS)
def test_unanswered_header_does_not_stall_schedule(pair, speed):
    m, s = pair
    start_bus(m, s, speed, ["t0051A5", "r0062", "t0071C3"], ["r0051", "r0071"])
    (_, _), (sf, _) = run_for(m, s, 2)
    assert len(sf.get(0x05, [])) >= 5 and len(sf.get(0x07, [])) >= 5


@pytest.mark.parametrize("speed", SPEEDS)
def test_slave_subscribed_to_unanswered_header_keeps_next_frame(pair, speed):
    """The slave subscribes 0x04, which nobody answers. The next header's break used to be
    counted as 0x04 data and the stale count lost the following frame (fixed in 3.7)."""
    m, s = pair
    start_bus(m, s, speed, ["t0014" + payload(1, 4), "r0044"], ["r0014", "r0044"])
    (_, _), (sf, sjunk) = run_for(m, s, 2)
    assert not sjunk
    assert set(sf.get(0x01, [])) == {payload(1, 4)}
    assert len(sf[0x01]) >= 5


@pytest.mark.parametrize("speed", SPEEDS)
def test_extended_row_format_period(pair, speed):
    """'T'/'R' rows with explicit period 0x64 (100 ms) and timeout 0x30 ms."""
    m, s = pair
    start_bus(m, s, speed, ["T00A643001A5", "R00B643002"], ["r00A1", "t00B2CAFE"])
    (mf, _), (sf, _) = run_for(m, s, 2)
    assert 6 <= len(sf.get(0x0A, [])) <= 14
    assert set(mf.get(0x0B, [])) == {"CAFE"} and 6 <= len(mf[0x0B]) <= 14


def test_checksum_mode_command(dongle):
    assert dongle.cmd("r31") == b"Z\r"
    assert dongle.cmd("r30") == b"Z\r"
    assert dongle.cmd("t31") == b"Z\r"


@pytest.mark.parametrize("speed", SPEEDS)
def test_classic_checksum_both_sides(pair, speed):
    m, s = pair
    m.cmd("r31")
    s.cmd("r31")
    start_bus(m, s, speed, ["t0011A5", "r0112"], ["r0011", "t0112BEEF"])
    (mf, _), (sf, _) = run_for(m, s, 1.5)
    assert set(sf.get(0x01, [])) == {"A5"} and len(sf[0x01]) >= 10
    assert set(mf.get(0x11, [])) == {"BEEF"} and len(mf[0x11]) >= 10


@pytest.mark.parametrize("speed", SPEEDS)
def test_checksum_mismatch_rejected(pair, speed):
    """Master classic, slave enhanced: normal frames fail the checksum on both sides
    (fixed in 3.3, the mode used to be ignored). Diagnostic frames are always classic."""
    m, s = pair
    m.cmd("r31")
    start_bus(m, s, speed, ["t0011A5", "r0112", "t03C80102030405060708"],
              ["r0011", "t0112BEEF", "r03C8"])
    (mf, _), (sf, _) = run_for(m, s, 1.5)
    assert 0x01 not in sf
    assert 0x11 not in mf
    assert set(sf.get(0x3C, [])) == {"0102030405060708"}


def test_monitor_checksum_mode(pair):
    """A monitor only reports frames whose checksum matches its own mode."""
    m, mon = pair
    m.cmd("r31")
    m.cmd("S1")
    m.cmd("O")
    assert_acked(m.cmd("t0011A5"))
    mon.cmd("S1")
    mon.cmd("l")
    m.start()
    time.sleep(1)
    enhanced, _ = frames(mon.drain())
    mon.cmd("r31")
    mon.drain()
    time.sleep(1)
    classic, _ = frames(mon.drain())
    assert 0x01 not in enhanced
    assert set(classic.get(0x01, [])) == {"A5"}


def test_custom_baudrate(pair):
    """10417 baud (0x28B1) on both sides, 8-byte frames in both directions."""
    m, s = pair
    assert ack(s.cmd("t0428B1")) == [b"Z"]
    assert ack(m.cmd("t0428B1")) == [b"Z"]
    s.cmd("L")
    replies = [s.cmd("r0018"), s.cmd("t0118" + payload(0x11, 8))]
    m.cmd("O")
    replies += [m.cmd("t0018" + payload(1, 8)), m.cmd("r0118")]
    assert_acked(*replies)
    s.start()
    m.start()
    (mf, _), (sf, _) = run_for(m, s, 2)
    assert set(sf.get(0x01, [])) == {payload(1, 8)}
    assert set(mf.get(0x11, [])) == {payload(0x11, 8)}
    m.cmd("S1")
    s.cmd("S1")


@pytest.mark.parametrize("offset", [-2.0, -1.0, 1.0, 2.0])
def test_baud_rate_tolerance(pair, offset):
    """Master at 19200, slave off by ``offset`` percent. LIN 2.2A allows the master
    clock +-0.5% and a slave without sync-byte resync +-1.5%, so nodes 2% apart
    must still talk. The converter has no auto baud (OPEN_LIN_AUTO_BAUND is off)."""
    m, s = pair
    baud = round(19200 * (1 + offset / 100))
    try:
        assert ack(s.cmd(f"t04{baud:04X}")) == [b"Z"]
        s.cmd("L")
        replies = [s.cmd("r0018"), s.cmd("t0118" + payload(0x11, 8))]
        m.cmd("S1")
        m.cmd("O")
        replies += [m.cmd("t0018" + payload(1, 8)), m.cmd("r0118")]
        assert_acked(*replies)
        s.start()
        m.start()
        (mf, mjunk), (sf, sjunk) = run_for(m, s, 1.5)
        assert not mjunk and not sjunk
        assert set(sf.get(0x01, [])) == {payload(1, 8)} and len(sf[0x01]) >= 10, f"slave at {baud}"
        assert set(mf.get(0x11, [])) == {payload(0x11, 8)} and len(mf[0x11]) >= 10, f"slave at {baud}"
    finally:
        m.cmd("S1")
        s.cmd("S1")


@pytest.mark.parametrize("speed", SPEEDS)
def test_response_length_mismatch_rejected(pair, speed):
    """Node configured with a different frame length than the bus carries (a common
    misconfiguration). The receiver must report nothing for that frame, and the
    frames after it in the schedule must keep working.

    0x11: master expects 8, slave answers 4 (response too short, receiver times out)
    0x12: master expects 4, slave answers 8 (5th byte taken as checksum, mismatch)
    0x05: master publishes 8, slave expects 4
    0x06: master publishes 2, slave expects 4
    0x03 / 0x13: correct frames, one each way, between the bad ones."""
    m, s = pair
    master_rows = ["r0118", "t0031A5", "r0124", "t0058" + payload(5, 8), "r0132",
                   "t00620102"]
    slave_rows = ["t0114" + payload(0x11, 4), "r0031", "t0128" + payload(0x12, 8),
                  "r0054", "t0132BEEF", "r0064"]
    start_bus(m, s, speed, master_rows, slave_rows)
    (mf, mjunk), (sf, sjunk) = run_for(m, s, 2.5)
    assert not mjunk and not sjunk, (mjunk[:5], sjunk[:5])
    assert set(sf.get(0x03, [])) == {"A5"} and len(sf[0x03]) >= 10
    assert set(mf.get(0x13, [])) == {"BEEF"} and len(mf[0x13]) >= 10
    for fid in (0x11, 0x12):
        assert not [d for d in mf.get(fid, []) if d], f"master reported bad {fid:#x}: {mf[fid][:3]}"
    for fid in (0x05, 0x06):
        assert not [d for d in sf.get(fid, []) if d], f"slave reported bad {fid:#x}: {sf[fid][:3]}"


SOAK_CYCLE = 80   # ms: 4 slots of 20 ms


def start_soak_schedule(m, s):
    """Four 8-byte frames in 20 ms slots, two each way (about 1/3 bus load at 19200).
    Master publishes 0x01, 0x02; slave answers 0x11, 0x12. Timestamps on both."""
    for d in (m, s):
        d.cmd("S1")
        assert d.cmd("Z1") == b"\r"
    s.cmd("L")
    replies = [s.cmd(r) for r in ("r0018", "r0028", "t0118" + payload(0x11, 8),
                                  "t0128" + payload(0x12, 8))]
    m.cmd("O")
    replies += [m.cmd(f"T0{fid:02X}140E08" + payload(fid, 8)) for fid in (1, 2)]
    replies += [m.cmd(f"R0{fid:02X}140E08") for fid in (0x11, 0x12)]
    assert_acked(*replies)
    s.start()
    m.start()
    time.sleep(0.5)
    m.drain()
    s.drain()


def log_for(m, s, seconds):
    """Read both dongles continuously, as a logger would -> (master rows, slave rows, PC seconds).
    Rows are (id, DATA_HEX, device ms); a cut first line or a malformed line fails."""
    m.drain()   # frames from before the window must not be counted in it
    s.drain()
    mbuf, sbuf = b"", b""
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < seconds:
        time.sleep(0.1)
        mbuf += m.ser.read(m.ser.in_waiting)
        sbuf += s.ser.read(s.ser.in_waiting)
    wall = time.perf_counter() - t0
    for d in (m, s):
        d.cmd("Z0")
    out = []
    for who, buf in (("master", mbuf), ("slave", sbuf)):
        lines = [l for l in buf.split(b"\r")[:-1] if l]
        got = stamped(b"\r".join(lines) + b"\r")
        assert len(got) == len(lines), f"{who}: {len(lines) - len(got)} malformed lines"
        out.append(got)
    return out[0], out[1], wall


def steps_ms(rows, fid):
    stamps = [t for i, _, t in rows if i == fid]
    return [(b - a) % 60000 for a, b in zip(stamps, stamps[1:])]


def test_long_run_no_lost_frames(pair):
    """Soak test, skipped unless LUC_SOAK_S is set (seconds, e.g. 600).

    The schedule repeats every cycle, so every frame of an id must follow the one
    before by the same step: a step near 2x is a lost frame, near 0 a duplicate.
    Steps are compared with their median, not the configured cycle, so the test
    still finds lost frames while slot timing and timestamps are off (see the two
    xfail tests below)."""
    seconds = float(os.environ.get("LUC_SOAK_S", "0"))
    if seconds <= 0:
        pytest.skip("soak test: set LUC_SOAK_S=<seconds> to run")
    m, s = pair
    start_soak_schedule(m, s)
    mrows, srows, wall = log_for(m, s, seconds)
    for who, rows, ids in (("slave", srows, (0x01, 0x02)), ("master", mrows, (0x11, 0x12))):
        for fid in ids:
            assert {d for i, d, _ in rows if i == fid} == {payload(fid, 8)}, f"{who} {fid:#x}: wrong data"
            st = steps_ms(rows, fid)
            med = sorted(st)[len(st) // 2]
            bad = [x for x in st if not 0.85 * med <= x <= 1.15 * med]
            assert not bad, f"{who} {fid:#x}: {len(bad)} of {len(st)} steps off the {med} ms median, e.g. {bad[:10]}"
            assert len(st) + 1 >= wall * 1000 / SOAK_CYCLE * 0.9, f"{who} {fid:#x}: only {len(st) + 1} frames"
    for d in (m, s):    # still answers commands while the bus streams
        assert [l for l in ack(d.cmd("v")) if l.startswith(b"v")], "no version reply"


@pytest.mark.xfail(strict=True, reason="3.12: 20 ms slots come out 19 or 20 ms, the 80 ms cycle "
                                       "77.6 ms (measured with a logic analyzer)")
def test_schedule_period_matches_config(pair):
    """Measured with the PC clock: frames per second must match the configured slots
    within 1% (LIN 2.2A allows the master clock 0.5%). Counting frames in 20 s is
    good to about 0.4%: one frame in 250."""
    m, s = pair
    start_soak_schedule(m, s)
    mrows, srows, wall = log_for(m, s, 20)
    for who, rows, fid in (("slave", srows, 0x01), ("master", mrows, 0x11)):
        n = sum(1 for i, _, _ in rows if i == fid)
        period = wall * 1000 / n
        assert abs(period - SOAK_CYCLE) <= SOAK_CYCLE * 0.01, f"{who} {fid:#x}: {period:.2f} ms per cycle"


@pytest.mark.xfail(strict=True, reason="3.12: the ms tick stops while a node transmits inside an "
                                       "interrupt, so Z1 stamps on master and answering slave run 10-13% short "
                                       "(logic analyzer: 77.6 ms cycle, stamps 67.5 / 70.1)")
def test_timestamps_match_pc_clock(pair):
    """'Z1' timestamps on a master and on an answering slave must advance with real
    time (within 1% of the PC clock). A monitor is not affected."""
    m, s = pair
    start_soak_schedule(m, s)
    mrows, srows, wall = log_for(m, s, 20)
    for who, rows, fid in (("slave", srows, 0x01), ("master", mrows, 0x11)):
        n = sum(1 for i, _, _ in rows if i == fid)
        pc = wall * 1000 / n
        st = steps_ms(rows, fid)
        dev = sum(st) / len(st)
        assert abs(dev - pc) <= pc * 0.01, f"{who} {fid:#x}: stamps {dev:.2f} ms per cycle, PC {pc:.2f}"


# --------------------------------------------------------------------------- #
# Two dongles: monitor mode
# --------------------------------------------------------------------------- #
def test_monitor_sees_master_frames(pair):
    m, mon = pair
    mon.cmd("S1")
    mon.cmd("l")
    m.cmd("S1")
    m.cmd("O")
    assert_acked(m.cmd("t0013112233"), m.cmd("t03C80102030405060708"))
    m.start()
    time.sleep(2)
    f, junk = frames(mon.drain())
    assert set(f.get(0x01, [])) == {"112233"}
    assert set(f.get(0x3C, [])) == {"0102030405060708"}
    assert not junk


def test_monitor_transmit_received_by_slave(pair):
    other, mon = pair
    mon.cmd("S1")
    mon.cmd("l")
    other.cmd("S1")
    other.cmd("L")
    assert_acked(other.cmd("r0162"))
    other.start()
    for _ in range(5):
        assert ack(mon.cmd("t0162AA55", wait=0.1))[:1] == [b"z"]
    time.sleep(0.3)
    f, _ = frames(other.drain())
    assert set(f.get(0x16, [])) == {"AA55"} and len(f[0x16]) >= 4


def test_monitor_reports_back_to_back_frames(pair):
    """Frames sent as fast as the device acks them leave less idle time than the
    monitor's end-of-frame timeout; the next break must not drop the previous frame."""
    tx, mon = pair
    for d in (tx, mon):
        d.cmd("S1")
        d.cmd("l")
    mon.drain()
    for i in range(32):
        tx.ser.write(f"t0221{i:02X}\r".encode())
        while (line := tx.ser.read_until(b"\r")) != b"z\r":
            assert line, f"no ack for frame {i}"
    time.sleep(0.2)
    f, _ = frames(mon.drain())
    assert f.get(0x22) == [f"{i:02X}" for i in range(32)]


# --------------------------------------------------------------------------- #
# Two dongles: header with a wrong PID parity
#
# The converters always send a correct parity, so one side runs at a slightly
# different baud rate and reads bit 7 of each byte from the neighbouring bit.
# Classic checksum and data bytes C0 C0 C0 C0 (checksum FC, bit 7 = bit 6 = 1)
# read correctly either way; only the chosen PID gets a wrong parity bit.
# --------------------------------------------------------------------------- #
BAD_PARITY_DATA = "C0C0C0C0"


def test_monitor_ignores_header_with_bad_parity(pair):
    """Monitor ~7 % fast (20557 baud): it reads bit 7 from bit 6, so PID 0x85
    (id 0x05, P1=1 P0=0) arrives as 0x05, a parity error, while PID 0xC1 (id 0x01)
    still reads correctly. Firmware 3.8 reported the bad header as id 0x01."""
    m, mon = pair
    assert ack(mon.cmd("t04504D")) == [b"Z"]
    mon.cmd("l")
    mon.cmd("r31")
    m.cmd("S1")
    m.cmd("O")
    m.cmd("r31")
    assert_acked(m.cmd("t0014" + BAD_PARITY_DATA), m.cmd("r0054"))
    mon.drain()
    m.start()
    time.sleep(2)
    f, _ = frames(mon.drain())
    mon.cmd("S1")
    # a bad header reported under the previous id would show up as 0x01 without data
    assert len(f.get(0x01, [])) >= 20 and set(f[0x01]) == {BAD_PARITY_DATA}
    # 0x01 and 0x05 alternate. Depending on each dongle's clock some 0x85 PIDs
    # still get through intact (then correctly reported as 0x05); at least 10
    # must have been corrupted, or this test checks nothing.
    assert len(f.get(0x05, [])) <= len(f[0x01]) - 10


def test_slave_ignores_header_with_bad_parity(pair):
    """Master ~6 % fast (20400 baud): the slave reads bit 7 from the stop bit, so
    PID 0x03 (id 0x03, P1=0) arrives as 0x83, a parity error, while PID 0xC1
    (id 0x01) still reads correctly. Firmware 3.8 answered the bad header with
    the data of id 0x01."""
    m, s = pair
    s.cmd("S1")
    s.cmd("L")
    s.cmd("r31")
    assert_acked(s.cmd("t0014" + BAD_PARITY_DATA))
    assert ack(m.cmd("t044FB0")) == [b"Z"]
    m.cmd("O")
    m.cmd("r31")
    assert_acked(m.cmd("r0014"), m.cmd("r0034"))
    s.start()
    m.start()
    time.sleep(2)
    f, _ = frames(m.drain())
    m.cmd("S1")
    assert len(f.get(0x01, [])) >= 20 and set(f[0x01]) == {BAD_PARITY_DATA}
    assert 0x03 not in f


# --------------------------------------------------------------------------- #
# Two dongles: firmware 3.10 - timestamps, auto checksum, 'L' without rows
# --------------------------------------------------------------------------- #
def test_monitor_timestamps_follow_schedule(pair):
    """'Z1' appends the frame start in ms; a 100 ms slot must show 100 ms steps."""
    m, mon = pair
    mon.cmd("S1")
    assert mon.cmd("Z1") == b"\r"
    mon.cmd("l")
    m.cmd("S1")
    m.cmd("O")
    assert_acked(m.cmd("T00A643001A5"))
    mon.drain()
    m.start()
    time.sleep(1.5)
    got = [f for f in stamped(mon.drain()) if f[0] == 0x0A]
    assert len(got) >= 10 and {d for _, d, _ in got} == {"A5"}
    steps = [(b[2] - a[2]) % 60000 for a, b in zip(got, got[1:])]
    assert all(95 <= st <= 105 for st in steps), steps


def test_monitor_auto_checksum_sees_both_types(pair):
    """A monitor in 'r32' reports classic and enhanced frames; in 'r30' only enhanced."""
    tx, mon = pair
    for d in (tx, mon):
        d.cmd("S1")
        d.cmd("l")

    def send_both():
        mon.drain()
        tx.cmd("r30")
        assert ack(tx.cmd("t0221E1", wait=0.1))[:1] == [b"z"]   # enhanced
        tx.cmd("r31")
        assert ack(tx.cmd("t0231C1", wait=0.1))[:1] == [b"z"]   # classic
        tx.cmd("r30")
        time.sleep(0.1)
        return frames(mon.drain())[0]

    assert mon.cmd("r32") == b"Z\r"
    f = send_both()
    assert f.get(0x22) == ["E1"] and f.get(0x23) == ["C1"]
    mon.cmd("r30")
    f = send_both()
    assert f.get(0x22) == ["E1"] and 0x23 not in f


@pytest.mark.parametrize("speed", SPEEDS)
def test_slave_without_rows_listens_like_monitor(pair, speed):
    """GitHub issue #11: slcand -l sends 'L'. Without slave rows the converter must
    report the bus traffic like the monitor (3.9 reported nothing)."""
    m, s = pair
    s.cmd(speed)
    assert s.cmd("L") == b"\r"
    m.cmd(speed)
    m.cmd("O")
    assert_acked(m.cmd("t0013112233"), m.cmd("r0042"))
    s.drain()
    m.start()
    time.sleep(1)
    f, junk = frames(s.drain())
    assert not junk
    assert set(f.get(0x01, [])) == {"112233"} and len(f[0x01]) >= 10
    assert set(f.get(0x04, [])) == {""}      # unanswered header


def test_slcand_style_open_of_a_running_converter(pair):
    """slcand -l -s1 on a converter left open: 'C\rS1\r' in one write, then 'L'."""
    m, s = pair
    s.cmd("S1")
    s.cmd("l")                                   # left open by a previous program
    s.ser.write(b"C\rS1\r")
    time.sleep(0.05)
    assert s.cmd("L") .endswith(b"\r")
    m.cmd("S1")
    m.cmd("O")
    assert_acked(m.cmd("t0011A5"))
    s.drain()
    m.start()
    time.sleep(0.5)
    f, _ = frames(s.drain())
    assert set(f.get(0x01, [])) == {"A5"}


def test_commands_during_busy_bus_keep_lines_intact(pair):
    """Frame reports (interrupts) and command replies (main loop) used one output
    buffer: a frame arriving while a reply was built could garble the line, and an
    interrupt waiting for USB could hang the converter (fixed in 3.10)."""
    m, mon = pair
    mon.cmd("S1")
    mon.cmd("l")
    m.cmd("S1")
    m.cmd("O")
    rows = [f"T0{i:02X}0A100{8}{payload(i, 8)}" for i in range(1, 5)]   # 4 x 8 bytes, 10 ms apart
    assert_acked(*[m.cmd(r) for r in rows])
    m.start()
    time.sleep(0.2)
    buf = b""
    for _ in range(200):
        mon.ser.write(b"v\r")
        buf += mon.ser.read(mon.ser.in_waiting or 1)
    time.sleep(0.3)
    buf += mon.drain()
    lines = buf.split(b"\r")[:-1]
    replies = [l for l in lines if l.startswith(b"v")]
    bad = [l for l in lines if not (l.startswith(b"v") and len(l) == 5)
           and not (l.startswith(b"t") and len(l) == 5 + 2 * int(l[4:5] or b"0", 16))]
    assert not bad, bad[:5]
    assert len(replies) == 200
    f, _ = frames(b"\r".join(l for l in lines if l.startswith(b"t")) + b"\r")
    assert all(set(f.get(i, [])) == {payload(i, 8)} for i in range(1, 5)), f.keys()
    assert sum(len(v) for v in f.values()) >= 50


def test_port_closed_while_monitor_busy_then_reopened(pair):
    """A program that closes the port without 'C' while frames stream in: the PC
    stops reading, and firmware 3.9 then hung inside the UART interrupt waiting
    for USB (replug needed). From 3.10 frames are dropped and it answers on reopen.
    On older firmware this test leaves the monitor dongle hung until replugged."""
    m, mon = pair
    m.cmd("S1")
    m.cmd("O")
    assert_acked(*[m.cmd(f"T0{i:02X}0A1008{payload(i, 8)}") for i in range(1, 5)])
    mon.cmd("S1")
    mon.cmd("l")
    m.start()
    time.sleep(0.5)
    port = mon.ser.port
    mon.ser.close()
    time.sleep(3)
    mon.ser = serial.Serial(port, 115200, timeout=0.1, write_timeout=1)
    mon.drain()
    assert ack(mon.cmd("C", wait=0.2)) == [b""]
    assert mon.cmd("v").startswith(b"v")
