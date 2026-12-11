# USB LIN Converter (uLC)

[![Buy on Tindie](https://img.shields.io/badge/Tindie-Buy_USB_LIN_Converter-fb5b1b?logo=tindie&logoColor=white)](https://www.tindie.com/products/lll7/usb-lin-converter/)
[![Buy on Lectronz](https://img.shields.io/badge/Lectronz-Buy_in_EU-5468ff)](https://lectronz.com/products/usb-lin-converter)
[![Product page](https://img.shields.io/badge/docs-ucandevices.github.io-1f6feb)](https://ucandevices.github.io/ulc.html)
[![CI](https://github.com/uCAN-LIN/LinUSBConverter/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/uCAN-LIN/LinUSBConverter/actions/workflows/ci.yml)

> **Open source USB ↔ LIN bus dongle. LIN 2.2A master, slave or monitor. SLCAN-compatible virtual COM port - works on Windows, Linux and macOS with no proprietary drivers.**

<p align="center">
  <img src="https://ucandevices.github.io/img/products/ulc.webp" alt="USB LIN Converter (uLC) - dongle photo" width="60%">
</p>

The **USB LIN Converter (uLC)** is a small open-source USB dongle (STM32F042, ~31 × 18 mm) that lets a PC act as a LIN bus master, slave or passive monitor. It enumerates as a USB CDC virtual COM port and speaks an SLCAN-style ASCII protocol, so it bridges into Linux SocketCAN via `slcand` and works with parts of can-utils.

A commercial automotive LIN analyzer typically costs hundreds to thousands of euros; the uLC is a low-cost, fully open alternative.

The LIN protocol implementation is based on [openLIN](https://github.com/open-LIN).

---

## Features

- LIN 2.2A support (also works with LIN 2.1 and 2.0 nodes, and with LIN 1.3 nodes using classic checksum)
- **Monitor mode** - full frame reception plus single-frame transmission
- Optional millisecond **timestamps** on received frames (`Z1`)
- Classic, enhanced or **automatic checksum** (`r32` accepts both, for mixed or unknown buses)
- **Master mode** - up to 16 scheduled frame slots
- **Slave mode** - up to 16 scheduled frame slots for slave simulation
- 9600 / 19200 baud rate selection
- **Galvanic isolation** (digital isolator) between LIN and the USB / PC side
- 1 kΩ LIN master termination, connected with solder jumper J3 or a jumper on header J5 (close it when the converter is the bus master)
- External 4.5 - 28 V powers the LIN transceiver
- Device size 31 × 18 mm (without USB connector)
- USB DFU bootloader for firmware updates
- No proprietary drivers - Linux / macOS / Windows
- **MCP server** so AI agents can sniff and reverse-engineer a LIN bus ([see below](#ai-agents-mcp-server))

---

## Where to buy

| Where | Region | Link |
|---|---|---|
| **Tindie** | Worldwide | https://www.tindie.com/products/lll7/usb-lin-converter/ |
| **Lectronz** | EU | https://lectronz.com/products/usb-lin-converter |
| **Elty** | Poland / EU | https://elty.pl/pl/p/Konwerter-magistrali-LIN-na-USB-LUC-TJA1028-/3705 |
| **Kamami** | Poland / EU | https://kamami.pl/konwertery-can/580287-luc-konwerter-usb-magistrala-lin-5906623421145.html |

---

## Quickstart

1. Plug the device into a USB port. It enumerates as a virtual COM port (`COM3` on Windows, `/dev/ttyACM0` on Linux, `/dev/cu.usbmodem*` on macOS).
2. No driver is needed on Windows 10/11, Linux or macOS: the built-in USB CDC driver is used. Since firmware 3.5 the device has its own USB ID from [pid.codes](https://pid.codes/1209/2779/), `1209:2779`; older firmware used ST's generic `0483:5740` (on Windows 7/8 that needs the [ST Virtual COM Port driver](https://www.st.com/en/development-tools/stsw-stm32102.html)).
3. Open the port at any baud rate (USB CDC ignores baud). Line ending must be CR (`0x0D`).
4. Power the LIN side with 4.5 - 28 V on the external supply pin.
5. Send `S0` to select 19200 baud, then `l` to enter monitor mode. Bus traffic will start to appear.

### Linux SocketCAN bridge

```bash
sudo slcand -l -s8 /dev/ttyACM0 slcan0
sudo ip link set slcan0 up
candump -td slcan0
```

Use `-l`, not `-o`: `-o` sends `O`, which is master mode and stays silent until a schedule is started. `-l` sends `L`, and from firmware 3.10 a converter in `L` mode without slave rows reports all bus traffic like the monitor ([issue #11](https://github.com/uCAN-LIN/LinUSBConverter/issues/11)). With older firmware send `C`, `S1` and `l` to the port yourself and start `slcand` without `-o`/`-l`/`-s`.

### Python (pyserial) sniff snippet

```python
import serial
ser = serial.Serial('/dev/ttyACM0', timeout=1)
ser.write(b'S0\r')   # 19200 baud
ser.write(b'l\r')    # monitor mode
while True:
    line = ser.readline()
    if line:
        print(line.decode(errors='replace').strip())
```

A higher-level Python library is provided in [`python_lib/`](python_lib/) (import `ucanlintools`),
published on PyPI as [`ucan-lin`](https://pypi.org/project/ucan-lin/):

```bash
pip install ucan-lin
```

Versions up to 0.0.9 were published as `ucanlintools`. For a GUI, the Python
[uCCBViewer](https://github.com/UsbCANConverter-UCCbasic/uCCBViewer/releases) 2.8 or later
shows frame times from the converter's timestamps (`Z1`).

### AI agents (MCP server)

[`python_lib/ucanlintools/mcp_server.py`](python_lib/ucanlintools/mcp_server.py) is an
MCP server that lets an AI agent sniff and reverse-engineer a LIN bus: capture traffic
with per-id periods and changing bits, log every data change while you press a button,
find the bus speed and checksum type automatically, and decode or encode signals from
an LDF file. It is **read-only by default**; sending frames and acting as master or
slave needs `--allow-transmit`.

```bash
uvx ucan-lin-mcp --mock             # from PyPI, no install step (Python 3.10+)
# or from this repo: pip install -e "python_lib[mcp]" && ucanlin-mcp --mock
```

Register it with any MCP client as a stdio server:

```json
{
  "mcpServers": {
    "lin": {"command": "uvx", "args": ["ucan-lin-mcp", "--port", "COM3"]}
  }
}
```

`--mock` runs a simulated bus. [`mcp_package/`](mcp_package/) is the `ucan-lin-mcp` launcher
package and [`server.json`](server.json) its MCP Registry entry.

Tools: `device_info`, `monitor_bus`, `detect_bus`, `load_ldf`, `decode_frame`,
`encode_frame`, and with `--allow-transmit` also `send_frame`, `run_master`, `run_slave`.

---

## ASCII command reference

All commands are ASCII terminated with CR (`0x0D`). Errors return `0x07` (BEL).

| Command | Description |
|---|---|
| `O` | Open in master mode |
| `L` | Open in slave mode. Until the first slave row is added it reports all bus traffic like `l` (firmware 3.10+, for `slcand -l`). |
| `l` | Open in monitor mode |
| `C` | Close LIN port |
| `Sx` | Baud: `S2` = 9600, others = 19200 |
| `V` / `v` / `N` | Hardware / firmware version / serial number query |
| `tiiildd...` | Transmit full header + data frame (id, length, data) |
| `r0iil` | Header only request (slave answers) |
| `r1ff0` | Master mode: start sending frames from schedule table |
| `r2ff0` | Clear schedule table |
| `r31` / `r30` / `r32` | Checksum for all frames: `r31` classic (LIN 1.x), `r30` enhanced (LIN 2.x, default), `r32` auto: received frames may use either, sent frames use enhanced (firmware 3.10+). Diagnostic frames 0x3C/0x3D always use classic. Replies `Z`. Kept until power off; `t3x` works too. |
| `Z1` / `Z0` | Timestamps on / off (firmware 3.10+). With `Z1` every reported frame ends with 4 hex digits: the frame start (its break) in ms, `0000`-`EA5F`, wrapping every 60 s like LAWICEL SLCAN. E.g. `t0123112233` + `07D0`. Kept until power off. Before firmware 3.13 the timestamps of a converter that transmits (master, or a slave answering) ran 10-13 % short; a monitor was right. |
| `t04bbbb` | Custom LIN baud rate, `bbbb` = 4 hex digits (e.g. `t0428B1` = 10417 baud). Send before adding frames. Replies `Z`. |
| `T0iipptt0ldd...` / `R0iipptt0l` | Frame with explicit delay `pp` and response wait time `tt` (ms, hex), e.g. `T00A643001A5`. `pp` is the time from the start of the previous slot's header to this slot's header (firmware 3.4 and later; older firmware started it when the previous frame ended). |
| | Commands are executed one at a time. From firmware 3.10 up to 64 bytes of commands sent together are queued (e.g. `C\rS1\r` in one write); older firmware ran only the last one, so wait for each reply (CR, `z`/`Z` or BEL) before sending the next command. |

Full command reference and examples: https://ucandevices.github.io/ulc.html

---

## Repository layout

| Directory | Contents |
|---|---|
| [`embedded/`](embedded/) | STM32F042 firmware sources (STM32CubeMX project `LUCEmbedded.ioc`, Atollic TrueSTUDIO project under `embedded/TrueSTUDIO/`). USB layer generated with STM32CubeMX. |
| [`pcb/`](pcb/) | Open-hardware KiCad project for the LIN_USB_CONVERTER board, Gerbers and 1-click BOM. |
| [`python_lib/`](python_lib/) | `ucanlintools` Python package with high-level master / slave / monitor helpers and examples. |
| [`doc/`](doc/) | LIN 2.2A specification, MCU datasheet, LIN transceiver datasheet and supporting documents. |

---

## Build

Source is pure C. Release images are built with `make` in `embedded/` (arm-none-eabi-gcc, as in CI). The build uses `-flto`: without it firmware 3.10 does not fit the 16 KB flash of the STM32F042G4. Import the Eclipse project in `embedded/TrueSTUDIO/LUCEmbedded` into **STM32CubeIDE** (tested with 1.19) and build the `Debug` configuration; the image is `Debug/LUCEmbedded.bin`. The openLIN stack is vendored in `embedded/Src` (`open_lin_*.c/h`, `implementation/ST32`). The USB CDC layer was generated with STM32CubeMX from `embedded/LUCEmbedded.ioc`.

## Bootloader

The STM32F042 has an embedded ROM USB DFU bootloader. To enter it from a running device send `boot\r` over the virtual COM port. See this [tutorial](https://www.youtube.com/watch?v=-gnX25AGyI0) for the flashing flow.

With STM32CubeProgrammer installed, the flashing can be scripted:

```bash
python -c "import serial; serial.Serial('COM3').write(b'boot\r')"
STM32_Programmer_CLI -c port=usb1 -w LUC_0310.bin 0x08000000 -v -g 0x08000000
```

---

## Testing

The test suite lives in [`python_lib/tests`](python_lib/tests) (pytest). It covers the firmware and the `ucanlintools` library:

| File | Hardware | What it tests |
|---|---|---|
| `test_ldf_parser.py`, `test_linframe.py`, `test_luc_encoding.py` | none | LDF parsing, signal encode/decode, frame formatting |
| `test_luc_hardware.py` | 1-2 dongles | Library: version query, mode switching, monitor loopback, master → slave |
| `test_firmware_protocol.py` | 1-2 dongles | Firmware over raw serial: malformed-command rejection, 16-row table limit, all frame lengths 1-8 in both directions with exact data check, live data update, diagnostic frames 0x3C/0x3D, unanswered headers, extended `T`/`R` row timing, custom baud rate, monitor reception (including back-to-back frames), monitor transmit, and headers with a wrong PID parity (made with a baud-rate offset) ignored by slave and monitor. Parametrized for 19200 and 9600 baud. |
| `test_lib_simulation.py` | 2 dongles | Scripted `MasterSimulation.py` / `SlaveSimulation.py`: LDF-encoded master frame, slave response, both changing at runtime, at both speeds |

**Setup:** two converters on one LIN bus (LIN pins connected, external LIN supply applied). `LUC_MASTER_PORT` is used as LIN master, `LUC_SLAVE_PORT` as slave / monitor. Tests skip automatically when a port can't be opened, so the offline tests always run.

```bash
cd python_lib
pip install pyserial lark pytest
LUC_MASTER_PORT=COM3 LUC_SLAVE_PORT=COM56 PYTHONPATH=. pytest tests -v
# swap the ports and run again to test each converter in both roles
LUC_MASTER_PORT=COM56 LUC_SLAVE_PORT=COM3 PYTHONPATH=. pytest tests -v
```

On Windows PowerShell set the variables with `$env:LUC_MASTER_PORT="COM3"` etc.

The soak test runs only when `LUC_SOAK_S` is set to its length in seconds, e.g. `LUC_SOAK_S=600` for 10 minutes. Without it, it is skipped.

`tests/test_wire_timing.py` measures the LIN timing on the wire with a Saleae logic analyzer on the LIN line: header and frame length, bit rate, break length and slot timing against the LIN 2.2A limits. It also decodes every frame on the wire on its own (PID parity, data, classic and enhanced checksum) and compares it with what the converters report, and checks that the line stays idle after `C` and for commands that do not send (port open/close, speeds, modes without rows). It runs only with `LUC_SALEAE=1`; it needs Logic 2 and `pip install logic2-automation`. Original Saleae Logic and most clones take 0-5 V only: with a 12 V LIN supply connect the analyzer to the transceiver's RXD pin instead.

### How firmware 3.13 was tested

- Two converters on one LIN bus (5 V LIN supply), both flashed with 3.13 (13 788 bytes), and a Saleae logic analyzer on the LIN line as an independent clock.
- Timing fix: the master sends a frame inside the SysTick interrupt and a slave sends its response inside the UART interrupt (same priority), so the SysTick interrupts that fell due meanwhile were lost. The HAL ms tick now comes from TIM2, a hardware counter that keeps running, and the master scheduler gets the real elapsed time from it.
- Logic analyzer, four 20 ms slots (80 ms cycle), each converter as master once:

| | 3.12 | 3.13 |
|---|---|---|
| Cycle on the wire | 77.58 ms (slots 19 or 20 ms) | 79.98 / 80.00 ms (±0.02 ms) |
| `Z1` steps, master | 67.5 ms | 80.00 ms |
| `Z1` steps, answering slave | 70.1 ms | 79.98 / 80.02 ms |

- Full suite in both directions with a 10 minute soak (`LUC_SOAK_S=600`): **91/91 passed** each time. New tests: baud rate tolerance (slave ±2 % off), response length mismatch, the soak test (no lost or duplicated frames), and `test_schedule_period_matches_config` / `test_timestamps_match_pc_clock`, which fail on 3.12.

### How firmware 3.10 was tested

- Two converters on one LIN bus, both flashed with `LUC_0310.bin` (built with `make`, now with `-flto`: 14 168 bytes, 3.9 was 16 324 of the 16 KB).
- Full suite in both directions (roles swapped): **79/79 passed** each time.
- New tests: `test_monitor_timestamps_follow_schedule` (100 ms slot gives 95-105 ms timestamp steps), `test_monitor_auto_checksum_sees_both_types`, `test_slave_without_rows_listens_like_monitor` (issue #11, both speeds), `test_slcand_style_open_of_a_running_converter`, `test_commands_during_busy_bus_keep_lines_intact`, `test_port_closed_while_monitor_busy_then_reopened`, plus single-dongle checks for `Z1`/`Z0`/`r32` and several commands in one USB write. With 3.9 code on the receiving converter the first four fail.
- Output fix: frame reports (interrupts) and command replies (main loop) shared one buffer, and an interrupt waited for USB, whose interrupt has the same priority. Reproduced on the old code: monitor busy, port closed without `C`, reopened: the converter no longer answered USB ("device not functioning") until replugged. With 3.10 it answers at once.
- The command parser, monitor, slave and output queue were also compiled with gcc on the PC and fed bus bytes: timestamps (including back-to-back frames and the 60 s wrap), all checksum modes, `L` without and with rows, queued commands, lines never mixed or cut when the output queue is full.

### How firmware 3.9 was tested

- Same setup, both converters flashed with `LUC_0309.bin`.
- PID parity fix: a header whose protected ID failed the parity check was still handled with the ID of the previous frame. In slave mode the converter answered it if that previous ID was a publish slot. In monitor mode it reported the frame under the previous ID when classic checksum was used. LIN 2.2A requires such a header to be ignored, and now it is.
- The converters always send a correct parity, so the bad header is made with a baud-rate offset. The receiving side runs about 6-7 % off and reads bit 7 of each byte from the neighbouring bit. That corrupts the parity bit of a chosen PID while other PIDs and the data bytes (C0 C0 C0 C0, classic checksum FC) still read correctly.
  - Monitor at 20557 baud, master at 19200: 3.8 reported the bad 0x05 header 71 times in 2 s as 0x01 without data; 3.9 reports it 0 times.
  - Master at 20330 baud, slave at 19200: the 3.8 slave answered the bad 0x03 header 72 times in 2 s with the data of 0x01; the 3.9 slave stays silent.
  - With both sides at 19200 (control) the results are the same on 3.8 and 3.9.
- New regression tests `test_monitor_ignores_header_with_bad_parity` and `test_slave_ignores_header_with_bad_parity` (both fail on 3.8, pass on 3.9). Full suite run twice with the roles swapped: **68/68 passed** in each direction.
- The slave and monitor code was also compiled with gcc on the PC and fed bytes directly: 3.8 failed 3 checks, 3.9 passes all of them.
- The image is 12 bytes smaller than 3.8.

### How firmware 3.8 was tested

- Same setup, both converters flashed with `LUC_0308.bin`.
- Monitor fix: frames sent back to back (each one as soon as the previous command was acknowledged, about 4 ms apart at 19200 baud) leave less idle time than the monitor's end-of-frame timeout, so the next break reset the reception and the previous frame was lost. The monitor now reports the previous frame when the next break arrives. Before: 15 of 32 frames received; with the fix: 32 of 32, in order.
- New regression test `test_monitor_reports_back_to_back_frames` (fails on 3.7, passes on 3.8); full suite run twice with the roles swapped: **66/66 passed** in each direction.
- CANgaroo uLC driver hardware test (two converters, Windows): 32/32 checks passed.

### How firmware 3.7 was tested

- Same setup, both converters flashed with `LUC_0307.bin`.
- Slave fix traced byte by byte with a diagnostic build: when the slave subscribed a frame nobody answered, the next header's break byte was counted as that frame's data, and the stale count made the slave take the following frame's last data byte as its checksum and drop it. With the fix the slave receives every following frame (23 of 23 in 1.5 s, before 0).
- New regression test `test_slave_subscribed_to_unanswered_header_keeps_next_frame`; full suite run twice with the roles swapped: **65/65 passed** in each direction.

### How firmware 3.6 was tested

- Same setup, both converters flashed with `LUC_0306.bin`.
- Clock recovery checked with a test-only build that reported the CRS registers: the CRS synchronised to the USB SOF within the first seconds (SYNCOK set, no errors afterwards) and moved the HSI48 trim from 32 to 35 on one converter, i.e. that converter's clock ran measurably slow without it.
- Full suite run twice with the roles swapped: **63/63 passed** in each direction; master slot periods unchanged from 3.4 (within about 1 ms of the configured delay).

### How firmware 3.5 was tested

- Same setup, both converters flashed with `LUC_0305.bin`. They enumerate as `1209:2779` and Windows 10 loads its built-in CDC driver without any installation.
- Full suite run twice with the roles swapped: **55/55 passed** in each direction. Firmware 3.5 changes only the USB ID, the LIN code is the same as 3.4.

### How firmware 3.4 was tested

- Two uLC converters (hardware `V0001`), both flashed with `LUC_0304.bin`, connected on one powered LIN bus.
- Full suite run twice with the roles swapped: **55/55 passed** in each direction (110 test runs).
- Master slot timing measured with the second converter as monitor (3 s window, 19200 baud): the slot period now matches the configured delay within about 1 ms for 0, 2, 4 and 8 data bytes, for 10, 20 and 40 ms delays, and for unanswered subscriber slots. Firmware 3.3 added the frame time to every slot (+2 to +6 ms) and the full response timeout to unanswered subscriber slots (+12 ms).

### How firmware 3.3 was tested

- Two uLC converters (hardware `V0001`), both flashed with `LUC_0303.bin`, connected on one powered LIN bus.
- Full suite run twice with the roles swapped: **47/47 passed** in each direction (94 test runs).
- Bus throughput measured during testing (4 s window, 16-frame schedule): every frame scheduled 12-14 times at 19200 baud and 10-11 times at 9600 baud, no lost or corrupted frames, no unexpected serial output.
- The bugs fixed in 3.3 each have a regression test: malformed row locking the table, slave mode stalling after the first response at 9600 baud, slave mode not answering at all, master not reporting slave responses, 6-8 byte responses timing out at 9600 baud, and the classic checksum setting being ignored. The checksum tests were also run against the previous firmware and fail there, as expected.

---

## FAQ

**What is the cheapest USB LIN bus converter that works on Linux?**
The uCanDevices USB LIN Converter (uLC) is a low-cost open source dongle that enumerates as a USB CDC virtual COM port on Linux, macOS and Windows. It uses an SLCAN-style ASCII protocol so it bridges into SocketCAN via `slcand`.

**Does it support master and slave mode?**
Yes - monitor (full reception plus single-frame transmission), master (up to 16 scheduled slots) and slave (up to 16 slots for slave simulation). Modes are selected with the `O`, `L` and `l` commands.

**Is the LIN side optically isolated from the USB host?**
Yes. The LIN transceiver is optically isolated from the PC side, protecting the host from automotive transients. The LIN side needs an external 4.5 - 28 V supply since USB only powers the MCU.

**Which LIN baud rates and LIN version are supported?**
LIN 2.2A, with selectable 9600 and 19200 baud. LIN 2.2 and 2.2A only clarify LIN 2.1 (errata, bit sampling, wake-up wording), with no change to frames, so LIN 2.1 and 2.0 nodes work the same way. Classic and enhanced checksum are switchable with the `r31` / `r30` commands (firmware 3.3 and later). Custom frame timing is supported in master mode.

**Can I use it to flash an ECU over LIN?**
It is a generic LIN interface. ECU flashing depends entirely on the target ECU's own LIN bootloader; if that bootloader is documented or already supported by an existing tool, you can drive it through this dongle.

**Is the firmware open source?**
Yes - this repository contains firmware (`embedded/`), hardware (`pcb/`) and the Python helper library (`python_lib/`). The device also has a USB DFU bootloader for in-field updates.

---

## Related projects

- LIN protocol implementation: [openLIN](https://github.com/open-LIN)
- Sibling products: [USB CAN Converter (UCCB)](https://ucandevices.github.io/uccb.html), [CAN FD USB Converter (CFUC)](https://ucandevices.github.io/cfuc.html), [SENT (J2716) USB Converter](https://ucandevices.github.io/sentusb.html)

## Links

- Product page: https://ucandevices.github.io/ulc.html
- All uCanDevices products: https://ucandevices.github.io/
- Contact: devices.ucan@gmail.com

## License

See [LICENSE](LICENSE).
