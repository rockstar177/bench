# Bench: ET5410A+ / RD6018
![bench](docs/screenshot1.png).
![bench](docs/screenshot2.png).
A GTK4 program in C for a lab bench: the **East Tester ET5410A+** electronic load and the **Riden RD6018** power supply in one window. Runs on Linux and Windows.

[Русская версия](README.ru.md)

## Features

**ET5410A+ load**
- U, I, P, R readings. CC / CV / CP / CR modes, setpoint.
- Input on/off, Sense, current range (3 A fine / 40 A coarse).
- Battery over-discharge protection: cutoff = V/cell × number of cells S.
- Delivered-capacity counter, Ah and Wh.
- "Release load" button: return the instrument to manual mode without closing the program.
- SCPI field (shown when `ET5410_SCPI=1`): send the instrument any command. A query ending in `?` shows the reply; a command without `?` shows OK or an error.
- The "Load protection" line shows the `LOAD:ABNO?` reply.

**RD6018 supply** (UniSoft or stock firmware)
- U, I, P readings, CV/CC mode (by color), Vin, temperature, memory preset.
- U/I setpoint. Output on/off, kept in sync with the front panel.
- OVP/OCP thresholds, tripped-protection indication.
- Connection over USB or Wi-Fi: Modbus TCP, port 502, through a gateway (e.g. riden-dongle). The window has a host field and a list of remembered addresses; an empty field means USB.

**Common**
- Load test: up to 5 currents in sequence, each step with its own duration. Duration 0 means hold the first current until "Stop".
- The test stops on its own and writes the reason into the table if:
  - the load protection tripped (`LOAD:ABNO?` is not `NONE`);
  - the load cannot draw the set current (`UN`), i.e. the source went into current limit;
  - the voltage dropped below half of its initial value, i.e. the source shut off.

  The first 1.5 s of each step are not checked while the current ramps up. The test will not start if the load protection has already tripped.
- Measurement table in a separate window. Logs both instruments and the **efficiency = P_load / P_source**. Export to CSV.
- Automatic port discovery: instruments are identified by protocol, not by port name.
- Single instance: launching again raises the already-open window.

## Files

| File | Purpose |
|---|---|
| `bench_gui.c` | UI, polling, test, table |
| `et5410.c/.h` | load driver (text commands, 9600 8N1, `\n`) |
| `rd6018.c/.h` | RD6018 driver (Modbus, address 1): RTU 115200 8N1 over USB, TCP over the network |
| `modbus_rtu.c/.h` | Modbus RTU master: functions 03 and 06, CRC-16, retries |
| `modbus_tcp.c` | Modbus TCP master: MBAP header on top of the same core |
| `serial_port.c/.h` | serial port for Linux and Windows |
| `tcp_port.c/.h` | TCP socket for Linux and Windows (Winsock), the counterpart of `serial_port` |
| `rdtest.c` | console utility to check the RD6018 without the GUI (USB or network) |
| `tcp_test.c` | standalone TCP smoke test (not built by CMake) |
| `icons/`, `bench.rc` | icon (SVG, PNG, ICO) and the Windows resource |
| `install-linux.sh` | install into `~/.local` with icon and launcher |

The layers are independent: instrument driver → protocol (RTU / TCP) → transport (serial / tcp). A new Modbus instrument is added with its own `xxx.c` on top of `modbus_rtu.c` / `modbus_tcp.c`.

## Build

### CMake (Qt Creator or terminal)
```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```
`CMakeLists.txt` finds GTK4 via pkg-config and enables `-Wall -Wextra`. On Windows it also adds `bench.rc` (the icon), links Winsock (`ws2_32`), and hides the console.

### Linux (Arch / CachyOS), without CMake
```sh
sudo pacman -S gcc gtk4 pkgconf
gcc -O2 -Wall bench_gui.c et5410.c rd6018.c modbus_rtu.c modbus_tcp.c serial_port.c tcp_port.c \
    -o bench-gui $(pkg-config --cflags --libs gtk4)
```
On fish older than 3.4 use `(...)` instead of `$(...)`.

Console utility:
```sh
gcc -O2 -Wall rdtest.c rd6018.c modbus_rtu.c modbus_tcp.c serial_port.c tcp_port.c -o rdtest
```

### Windows (MSYS2, UCRT64 shell)
```sh
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-gtk4 mingw-w64-ucrt-x86_64-pkgconf
gcc -O2 -Wall bench_gui.c et5410.c rd6018.c modbus_rtu.c modbus_tcp.c serial_port.c tcp_port.c \
    -o bench-gui.exe $(pkg-config --cflags --libs gtk4) -mwindows
```
Without `-mwindows` the program keeps a console, which is handy for debugging (see below).

The TCP code uses Winsock. GTK usually pulls in `ws2_32` through its own dependencies, but if the linker complains about `WSAStartup`, append `-lws2_32`. For building `rdtest` on Windows (no GTK), `-lws2_32` is always required.

To run the program outside MSYS2, the DLLs from `/ucrt64/bin` must sit next to the `.exe`. List them with `ldd bench-gui.exe | grep ucrt64`.

## Icon and launcher

The icon lives in `icons/`: `bench.svg`, PNG 16…256, and `bench.ico` for Windows. The icon and application ID is `org.kirill.bench`.

**Linux:** build, then run `./install-linux.sh`. The script puts the program in `~/.local/bin`, the icons in `~/.local/share/icons/hicolor`, and the launcher `org.kirill.bench.desktop` into the applications menu. On Wayland the window is matched to the launcher by the application ID, so the `.desktop` file name must match the ID.

**Windows:** the icon is baked into the `.exe` at build time:
```sh
windres bench.rc -O coff -o bench_res.o
gcc -O2 -Wall bench_gui.c et5410.c rd6018.c modbus_rtu.c modbus_tcp.c serial_port.c tcp_port.c bench_res.o \
    -o bench-gui.exe $(pkg-config --cflags --libs gtk4) -mwindows
```
Shortcut: right-click `bench-gui.exe` → "Send to" → "Desktop (create shortcut)".

## Running

```sh
./bench-gui
```
Ports are discovered automatically:
- Linux: `/dev/ttyUSB*` and `/dev/ttyACM*` are scanned;
- Windows: COM1…COM64, existing ports are detected via `QueryDosDevice` without opening them.

How the instruments are identified:
- RD6018 — by the reply to a Modbus read of register 0 (model ID **60181**) at 115200;
- ET5410A+ — by the reply to `*IDN?` (the string contains `ET54`) at 9600.

A port already taken by one instrument is left alone while the other is being searched for. A missing instrument is searched for again as soon as a new USB port appears, and no more than once every 5 s if the set of ports has not changed.

**Wi-Fi (RD6018).** The window has a "Wi-Fi host" field and a list of remembered addresses. A non-empty host means a Modbus TCP connection (port 502) through a gateway (riden-dongle); an empty field means USB.

### Environment variables

| Variable | Effect |
|---|---|
| `ET5410_DEV` | load port, set manually (`/dev/ttyUSB1`, `COM5`) |
| `RD6018_DEV` | source port, set manually |
| `ET5410_DEBUG=1` | print the exchange with the load to stderr |
| `RD6018_DEBUG=1` | print Modbus frames to stderr |
| `ET5410_SCPI=1` | show the manual SCPI input field |

Linux: `ET5410_DEBUG=1 ./bench-gui`
Windows (cmd): `set RD6018_DEBUG=1` then `bench-gui.exe` (built without `-mwindows`)

### rdtest

```
./rdtest [port]                 status
./rdtest [port] set <V> <A>     setpoint
./rdtest [port] on | off        output
./rdtest [port] prot <V> <A>    OVP / OCP
./rdtest [port] speed [N]       N polls in a row, speed measurement
```
The default port is `/dev/ttyUSB0` / `COM3`, or `RD6018_DEV`.
Over the network: set `RD6018_HOST` (the gateway address), and `rdtest` uses Modbus TCP on port 502 instead of USB.

## Table and CSV

A row is added with the "Take row" button and automatically at the end of each load-test step.
The CSV is saved into the home folder as `bench_log_YYYYMMDD_HHMMSS.csv`. Separator `;`, decimal point. Columns:
```
N;time;U_load_V;I_load_A;P_load_W;U_src_V;I_src_A;P_src_W;eff_pct;note
```
If an instrument is offline, its cells are empty.

Efficiency is computed only when both instruments are online, the Riden output is on, and the source delivers more than 0.05 W. The Riden measures at its own terminals and the load at its own, so wiring losses are included in the efficiency. If the load is wired to the Riden directly, the efficiency reflects exactly those losses.

## Protocols

### ET5410A+
| Command | Reply / action |
|---|---|
| `*IDN?` | `ET5410A+ <serial> <versions>` |
| `MEAS:ALL?` | `R <I> <V> <P> <R>` |
| `CH:MODE CC\|CV\|CP\|CR` | mode |
| `CURR:CC`, `VOLT:CV`, `POWE:CP`, `RESI:CR` `<value>` | setpoint |
| `CH:SW ON\|OFF` | input |
| `LOAD:CRANge HIGH\|LOW`, `LOAD:CRANge?` | current range |
| `LOAD:Sense ON\|OFF` | Sense |
| `LOAD:ABNO?` | protection status (`NONE` — OK) |
| `SYST:LOCA` | return to manual mode |

The instrument answers control commands with a string containing `success`. If there is no reply, the command is retried once (the CH340 occasionally drops bytes).

### RD6018 (Modbus, holding registers, big-endian)
| Reg. | What | Scale |
|---|---|---|
| 0 | model (60181) | — |
| 1–2 | serial number, u32 | — |
| 3 | firmware (139 = 1.39) | — |
| 4 / 5 | sign / temperature | °C |
| 8 / 9 | V-SET / I-SET | /100 |
| 10 / 11 | V-OUT / I-OUT | /100 |
| 13 | P-OUT | /100 |
| 14 | V-IN | /100 |
| 16 | protection: 0 none, 1 OVP, 2 OCP | — |
| 17 | 0 = CV, 1 = CC | — |
| 18 | output 0/1 | — |
| 19 | memory preset | — |
| 82 / 83 | OVP / OCP | /100 |

Status is read in a single request (registers 4–19). On UniSoft V1.39.1p that is about 110 requests per second, under 10 on stock firmware. The GUI polls the source 4 times per second and the load twice. USB uses Modbus RTU, the network uses Modbus TCP (MBAP header); the register set is the same.

## If something doesn't work

- **The instrument isn't detected by the system at all** (nothing in `dmesg` on plug-in). Check the cable: many micro-USB cables are charge-only, with no data lines.
- **Linux: the port exists but won't open.** Add yourself to the port's group and log back in:
  `sudo usermod -aG uucp $USER` (Arch / CachyOS; on Debian / Ubuntu the group is `dialout`).
- **Linux: the port appears and immediately disappears.** `brltty` or ModemManager is grabbing it.
- **Windows: the instrument isn't found.** The port is busy with another program (Riden's stock software, DC Load). Close it.
- **Wi-Fi: the RD6018 won't connect.** Check that the gateway (riden-dongle) is reachable (`ping`), is listening on port 502, and that the instrument is attached to it. The host goes into the "Wi-Fi host" field.
- **The load in CC "pumps" the source in CC.** This is not a program bug: two current regulators working against each other are an unstable pair. To test the source's current limit, put the load in CR.
- **To see the exchange** — run with `ET5410_DEBUG=1` / `RD6018_DEBUG=1`.

## ET5410A+ notes

- Protection thresholds are set only by SCPI commands, there is no menu for them: `CURR:IMAX` (current), `POWE:PMAX` (power), `VOLT:VMAX` (voltage). Query with the same command plus `?`.
- `CURR:IMAX` has two values, for the fine and coarse ranges: the command acts on the current range. The instrument remembers them.
- The A+ limits are lower than the ET5410 protocol description: `CURR:IMAX` up to 42 A on the coarse range and 3.1 A on the fine range, `POWE:PMAX` 400 W.
- The `LOAD:ABNO?` flag (`OC`, `OP`, `OV`, `OT`, `LRV`) holds until the instrument is powered off. `CH:SW ON/OFF` does not clear it.
- The instrument answers an unknown command with `cmd err`.
- The input state can be queried with `CH:SW?` (reply `ON` or `OFF`).

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
