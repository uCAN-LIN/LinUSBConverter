# ucanlintools — Python library for the uCAN LIN USB Converter

`ucanlintools` is a Python 3 library for driving the
[uCAN LIN USB Converter](https://ucandevices.github.io/ulc.html) and for
working with LIN Description Files (LDF). It lets a PC act as a LIN **master**,
**slave**, or passive **monitor**, transmit/receive LIN frames, and
encode/decode signals described in an LDF.

It works on Windows, Linux and macOS. The converter enumerates as a USB CDC
virtual serial port: VID `1209` / PID `2779` ([pid.codes](https://pid.codes/1209/2779/))
since firmware 3.5, STMicroelectronics VID `0483` / PID `5740` before.

---

## Installation

```bash
pip install ucan-lin              # from PyPI; import ucanlintools
# or, from a checkout of this repo:
pip install pyserial lark
```

Versions up to 0.0.9 were published as `ucanlintools`; from 0.1.0 the PyPI
name is `ucan-lin`. The import name is still `ucanlintools`.

Dependencies: `pyserial` (serial I/O) and `lark` (LDF grammar). `lark` is
only needed if you use the LDF / signal features; `LUC` itself needs only
`pyserial`.

---

## Mental model (read this first)

A LIN converter is configured in three phases. **Order matters.**

1. **Configure (port is "closed" / in CONFIG state).**
   Open the port, pick a mode (`openAsMaster` / `openAsSlave` /
   `openAsMonitor`), set bus speed, and register frames in the schedule table.
   In this phase every command **reads and verifies its reply**, so the
   methods return `True`/`False` reliably.

2. **Run.** Call `enable()`. This starts two background threads that
   continuously read the serial port and dispatch received frames to your
   handler(s). **In master/slave mode this also starts the schedule.**

3. **Stop.** Call `disable()` to stop the threads, then `deInitSerial()` to
   close the port.

> ⚠️ **Key concurrency rule.** Once `enable()` has been called, the background
> rx thread owns all serial reads. Commands you send while running
> (e.g. `addTransmitFrameToTable` to update a payload) are written to the
> device but their reply is consumed by the rx thread, so those calls return
> `True` immediately without confirmation. **Do all table setup *before*
> `enable()` when you need a confirmed result.**

The three modes:

| Mode    | Method            | Role on the bus                                                                 |
|---------|-------------------|---------------------------------------------------------------------------------|
| Master  | `openAsMaster()`  | Sends headers on a schedule; transmits its table frames and polls slave frames. |
| Slave   | `openAsSlave()`   | Responds to a master's headers with the frames in its transmit table.           |
| Monitor | `openAsMonitor()` | Passive listener; can also inject a single frame on demand (see below).         |

---

## API reference (`ucanlintools.LUC`)

```python
from ucanlintools.LUC import LUC
lin = LUC(port, timeout=0.02, baudrate=9600)
```

`LUC(port, timeout=0.02, baudrate=9600)` — open the converter on `port`
(e.g. `"COM3"` or `"/dev/ttyACM0"`). **Use `baudrate=19200`**; the default
`9600` is known to corrupt frames (see *Troubleshooting*).

### Configuration commands (call before `enable()`)

| Method | Sends | Returns | Notes |
|--------|-------|---------|-------|
| `requestFirmwareVersion()` | `v` | firmware string, e.g. `"030A"` (3.10) | |
| `close()` | `C` | `True` on ack | Returns the converter to CONFIG state. Safe to call first. |
| `highSpeed()` | `S1` | `True` on ack | 19200 baud LIN bus. |
| `lowSpeed()` | `S2` | `True` on ack | 9600 baud LIN bus. |
| `openAsMaster()` | `O` | `True` on ack | |
| `openAsSlave()` | `L` | `True` on ack | |
| `openAsMonitor()` | `l` | `True` on ack | |
| `setChecksum(mode)` | `r30`/`r31`/`r32` | `True` on ack | `'enhanced'` (LIN 2.x, default), `'classic'` (LIN 1.x) or `'auto'` (accept both; firmware 3.10+). Kept until power off. |
| `enableTimestamps(on=True)` | `Z1`/`Z0` | `True` on ack | Frames get `.timestamp`: frame start in ms, 0-59999, wraps every 60 s (firmware 3.10+). Kept until power off: call `enableTimestamps(False)` before handing the converter to another program. |
| `addTransmitFrameToTable(id, data)` | `t…` | `True` on ack | Register a frame the node will send. `data` is `bytes` (preferred) or `int`. |
| `addReceptionFrameToTable(id, length)` | `r…` | `True` on ack | Register a frame id (and its byte `length`) the node should receive. |

### Runtime commands

| Method | Description |
|--------|-------------|
| `enable()` | Start the rx threads and (master/slave) the schedule. Returns `1`. Call exactly once per `LUC` instance. |
| `disable()` | Stop the rx threads and reception. Idempotent. *(In monitor mode its return value is unreliable — see Limitations — but it still stops correctly.)* |
| `deInitSerial()` | Flush and close the serial port. Idempotent. |
| `isRunning()` | `True` while the rx thread is alive. Handy for blocking main loops. |

### Reception handlers

| Method | When the handler fires |
|--------|------------------------|
| `set_frame_rx_handler(fn)` | On **every** received frame. |
| `set_new_frame_rx_handler(fn)` | Only when a frame's **data changed** since the last time that id was seen. |

The handler receives a frame object with `.id` (int), `.data` (bytes) and
`.timestamp` (ms from the converter, or `None` when timestamps are off).
Handlers run in the rx thread.

---

## Example: Master mode

```python
import time
from ucanlintools.LUC import LUC

def on_frame(f):
    print(f"0x{f.id:02x}: {f.data.hex()}")

lin = LUC("COM3", baudrate=19200)
lin.set_new_frame_rx_handler(on_frame)

# --- configure (verified) ---
lin.close()
lin.highSpeed()
lin.openAsMaster()
lin.addTransmitFrameToTable(0x01, b"\x22\x33")  # master sends id 1 = 22 33
lin.addReceptionFrameToTable(0x34, 8)           # master polls id 0x34 (8 bytes)

# --- run ---
lin.enable()              # schedule starts now
time.sleep(2)

# Update a payload while running (fire-and-forget, returns True):
lin.addTransmitFrameToTable(0x01, b"\xAA\x55")
time.sleep(2)

# --- stop ---
lin.disable()
lin.deInitSerial()
```

## Example: Slave mode

```python
import time
from ucanlintools.LUC import LUC

lin = LUC("COM33", baudrate=19200)
lin.set_new_frame_rx_handler(lambda f: print("from master:", f.data.hex()))

lin.close()
lin.lowSpeed()
lin.openAsSlave()
lin.addReceptionFrameToTable(0x0B, 1)   # listen for id 0x0B from the master
lin.addTransmitFrameToTable(0x0C, b"\x00\x00")  # respond to id 0x0C
lin.enable()

time.sleep(5)
lin.disable()
lin.deInitSerial()
```

## Example: Monitor mode (passive sniff + frame injection)

```python
import time
from ucanlintools.LUC import LUC

lin = LUC("COM3", baudrate=19200)
lin.set_frame_rx_handler(lambda f: print(f"0x{f.id:02x}: {f.data.hex()}"))

lin.close()
lin.highSpeed()
lin.openAsMonitor()
lin.enable()

# In monitor mode, addTransmitFrameToTable injects ONE frame immediately:
lin.addTransmitFrameToTable(0x16, b"\x11\x22\x33")

time.sleep(2)
lin.disable()
lin.deInitSerial()
```

> **Monitor self-loopback note:** because the LIN transceiver also reads the
> bus while driving it, a frame you inject in monitor mode is echoed back to
> your handler — but only its **header** (the id with an *empty* payload), not
> the data bytes. To verify full data payloads you need a second node (a master
> or slave) on the bus.

## Example: clean shutdown on Ctrl-C

```python
import time

def listen(lin):
    try:
        while lin.isRunning():
            time.sleep(1)
    except (KeyboardInterrupt, SystemExit):
        lin.disable()
        lin.deInitSerial()
```

---

## MCP server (AI agents)

`ucanlintools.mcp_server` exposes the converter to AI agents over the Model
Context Protocol (stdio). It is published on PyPI as `ucan-lin-mcp`
(Python 3.10+):

```bash
uvx ucan-lin-mcp                     # auto-detect the converter, read-only
uvx ucan-lin-mcp --port COM3 --allow-transmit
uvx ucan-lin-mcp --mock              # simulated bus, no hardware
# from this repo instead: pip install -e ".[mcp]" && ucanlin-mcp --mock
```

| Tool | What it does |
|------|--------------|
| `device_info` | Port, firmware, transmit flag, loaded LDF. |
| `monitor_bus` | Passive capture: per-id count, period, last data, distinct values, `changing_bits` mask, and a time-ordered log of data changes. |
| `detect_bus` | Tries 19200 / 10417 / 9600 baud with enhanced and classic checksum and reports which one sees frames. |
| `load_ldf`, `decode_frame`, `encode_frame` | Signal names and values from an LDF. |
| `send_frame` | Inject a frame from monitor mode (`--allow-transmit`). |
| `run_master`, `run_slave` | Run a schedule or simulate a node for a few seconds (`--allow-transmit`). |

Notes:

- The server reads the serial port directly rather than through `LUC`. With
  firmware 3.10+ it turns on the converter's timestamps (`Z1`) for the call
  and off again afterwards, so periods and change times have 1 ms resolution
  without USB jitter; with older firmware each frame gets a host timestamp.
- `checksum="auto"` (firmware 3.10+) accepts classic and enhanced frames.
- The converter drops frames whose checksum type does not match its setting,
  so a bus can look silent in monitor mode until `detect_bus` finds the right
  combination.
- Signals are decoded with LIN bit order (LSB first, `bit_offset` from the
  LDF), the same as `LINFrame`.
- The port is opened per tool call and closed afterwards.

---

## LDF parsing and signal encode/decode

Signals are packed in LIN bit order: the frame is one little-endian number
and each signal sits at its `bit_offset` from the LDF (bit 0 = LSB of byte 0).

> **Changed in 0.1.0:** up to 0.0.9 `encode`/`decode` packed signals MSB
> first in declaration order and ignored `bit_offset`, so sub-byte signals
> came out in the wrong place (e.g. a 4-bit signal at offset 0 encoded as
> `0x10` instead of `0x01`). Byte-aligned 8-bit signals are unaffected.

```python
from ucanlintools.LDF_parser import parseLDF

ldf = parseLDF("my_network.ldf")
frame = ldf.get_message_by_name("FRAME_A")    # or .get_message_by_id(52)

# Encode named signals into the raw payload bytes:
payload = frame.encode({"SIGNAL_A": 1})        # -> b'\x01'

# Decode raw bytes back into signal values:
frame.decode(b"\x00")
print(frame.diff_str())                        # -> {'SIGNAL_A' : 0}
```

`diff_str()` returns only the signals whose value changed since the previous
call (useful for compact logging).

Tie it together — decode received frames against an LDF:

```python
frame = ldf.get_message_by_id(52)

def on_new(f):
    if f.id == frame.id:
        frame.decode(f.data)
        print(frame.diff_str())

lin.set_new_frame_rx_handler(on_new)
```

---

## Limitations / gotchas

- **Use `baudrate=19200`.** The default `9600` causes intermittent frame
  corruption (frames silently dropped on a parse error).
- **Configure before `enable()`** for verified table setup; calls made after
  `enable()` return `True` without confirmation (rx thread owns reads).
- **Monitor mode:** injected frames loop back as headers only (no payload);
  and `disable()` may return `False` in monitor mode even though it stopped
  correctly (the stop command is itself echoed on the bus, contaminating the
  reply). The threads are still stopped.
- **LDF support is partial:** only `Signals` and `Frames` sections are used;
  schedule tables, encoding types and node attributes are parsed but ignored.
- `enable()` may be called only once per `LUC` instance (threads can't be
  restarted). Create a new `LUC` to run again.

---

## Tests

The test suite is pytest-based and lives in `tests/`:

- **Offline tests** (no hardware): `test_ldf_parser.py`, `test_linframe.py`,
  `test_luc_encoding.py`.
- **Hardware tests**: single-dongle tests use the port from `LUC_MASTER_PORT`
  (default `COM3`); two-dongle tests also need `LUC_SLAVE_PORT` (default
  `COM33`) on the same powered LIN bus. Hardware tests **skip automatically**
  if the required dongle can't be opened.
  - `test_luc_hardware.py` - library basics: version, mode switching,
    monitor loopback, master → slave.
  - `test_firmware_protocol.py` - firmware over the raw serial protocol:
    command validation, table limits, all frame lengths in both directions,
    diagnostic frames, timing, custom baud rate, monitor mode; at 19200 and
    9600 baud.
  - `test_lib_simulation.py` - scripted master/slave simulation with
    `examples/example_LDF.ldf`.

Run the suite twice with the two ports swapped to test each dongle as both
master and slave. See the main [README](../README.md#testing) for how
firmware releases are tested.

```bash
cd python_lib
pip install pytest
# run everything that doesn't need hardware + any reachable dongles:
PYTHONPATH=. pytest tests -v
# point at your dongles:
LUC_MASTER_PORT=COM3 LUC_SLAVE_PORT=COM33 PYTHONPATH=. pytest tests -v
```

On Windows PowerShell, set the env vars with `$env:PYTHONPATH="."` etc.

---

## Underlying serial (SLCAN-style) protocol — reference for tooling

Commands are ASCII, terminated by `\r`. Replies are terminated by `\r`.

| Command | Meaning | Reply |
|---------|---------|-------|
| `v` | firmware version | `vMMmm` |
| `V` | hardware version | `VMMmm` |
| `O` / `L` / `l` | open master / slave / monitor | `\r` |
| `C` | close (back to config) | `\r` |
| `S1` / `S2` | bus speed 19200 / 9600 | `\r` |
| `r30` / `r31` / `r32` | checksum enhanced / classic / auto (3.10+) | `Z\r` |
| `Z1` / `Z0` | frame timestamps on / off (3.10+) | `\r` |
| `t0<id><len><data…>` | transmit frame (table entry, or immediate in monitor) | `z\r` |
| `r0<id><len>` | reception table entry | `z\r` |
| `r1ff0` | start schedule / reception (sent by `enable()`) | `z\r` |
| `r2ff0` | stop (sent by `disable()`) | `z\r` |
| received frame | reported by the device | `t0<id><len><data…>[<ms>]\r` |

`<id>` is 2 hex digits, `<len>` is 1 hex digit (0–8), `<data…>` is `len` bytes
as hex pairs. `<ms>` (only after `Z1`) is 4 hex digits, the frame start in ms,
`0000`-`EA5F`. Tools that parse id, length and data and ignore the rest (like
uCCBViewer) keep working with timestamps on.

## More info

- Hardware & docs: https://ucandevices.github.io
- Source: https://github.com/uCAN-LIN/LinUSBConverter/tree/master/python_lib
