# microReticulum-halow

A [Reticulum](https://reticulum.network) transport node on the Heltec RC32-68 (ESP32-S3 with a Morse Micro
MM6108 Wi-Fi HaLow radio, 902 to 928 MHz in the US). It runs
[microReticulum](https://github.com/attermann/microReticulum) on plain ESP-IDF, with no Arduino layer.

**Status: experiment, not a product.** A few boards run it on one small network. What has been shown on
hardware and what has not is listed below. Read that list before you rely on anything here.

## What the image does

- Joins an 802.11s HaLow mesh and gives itself a static address in a /24 you choose.
- Runs a Reticulum transport node with a UDP interface on that subnet: one Reticulum packet per datagram,
  sent as a broadcast and also straight to each neighbour it has heard. No server address is needed.
  Python Reticulum joins the same network with a stock `UDPInterface`.
- Optional: turns the mesh's own forwarding off on the board, so Reticulum carries every hop.
- Runs in one of two modes, which the owner can switch without reflashing:
  - **Companion:** offers a 2.4 GHz WiFi access point on the ESP32's own radio with a Reticulum TCP server,
    so a phone running Sideband, Columba or NomadNet can use the board as its way onto the HaLow network.
  - **Standalone:** the 2.4 GHz radio stays off. The board is a HaLow transport node only.
- Serves a settings page at `http://192.168.4.1/` on its access point: mode, access point name and
  password, the page's own password, the board's status, and its recent log. Each board names its access
  point `RNS-HaLow-` plus the last four characters of its MAC until the owner changes it.
- Has a setup button (the user button, GPIO0). Held 10 seconds and released, the access point and settings
  page come up for one start, even in standalone mode. Held 20 seconds and released, the saved settings
  are erased. Identities are not touched.
- Optional: a TCP client link to a Reticulum server reachable over the mesh.
- Serves one short NomadNet page (400 bytes or less) and announces itself as a NomadNet node.
- Keeps its identities across restarts (can be turned off).
- Restarts itself if the Reticulum task stops running (task watchdog, 30 seconds), and prints why it last
  restarted and how many times it has started.
- Prints a status line every 10 seconds, with the signal level and noise of each mesh peer.

Setup, step by step, is in [docs/SETUP.md](docs/SETUP.md).

## What has been shown on hardware

All in the United States on channel 43 (923.5 MHz, 1 MHz wide), with three RC32-68 boards, Heltec HD01
HaLow routers running OpenWrt, and Python Reticulum on a Raspberry Pi class host.

- A board announcing over the mesh to Python Reticulum, and its NomadNet page fetched from there
  (2026-11-16).
- Two boards exchanging Reticulum traffic over UDP with no server (2026-11-19).
- A page fetched from a board whose only link was through another board, with the mesh's own forwarding
  off on both (2026-11-19).
- A phone joined to a board's 2.4 GHz access point exchanged messages with a phone on the internet. The
  path was phone, board, HaLow, HD01 router, Linux host, internet (2026-11-29).
- On one board: identities loaded unchanged after a restart, the restart reason line, and the per-peer
  signal lines (2026-11-29).
- The Linux build in `examples/linux_node` running as a service on a Heltec HT-H7608 router (OpenWrt
  23.05.5, MT7628) in mesh mode with the mesh's own forwarding off. It heard three neighbours, links were
  opened to it and its page was requested (2026-11-30).
- The settings page on a phone joined to a board's access point: sign-in, the status box and the log page
  (2026-12-01).
- Three boards flashed from the same source each came up with their own access point name
  (2026-12-01).
- A picture sent between two phone apps arrived with two boards relaying it in between, as reported by
  the person who sent it (2026-12-01). The boards only passed it on. See the next list for transfers the
  board itself sends.

## What has not been shown

- **Range.** Not tested yet.
- **Saving settings, standalone mode and the button.** The code is in and builds. None of the three has
  been tried on a board yet.
- **Voice calls.** One LXST call across two boards connected and lost almost all of its audio. The cause
  is not known.
- **Replies longer than one packet.** Resource transfers from the board to Python Reticulum 1.5.4 do not
  complete. Keep pages short.
- **The watchdog restarting a stuck board.** It is switched on. It has not been seen to fire.
- **Power draw.** Nothing has been measured. The processor is allowed to slow its clock when idle. No
  saving is claimed.
- Whether routes through a board survive its restart now that the identity is kept.
- Three or more boards in a line.
- Any country or channel other than the one above.
- Running for weeks. Uptime has not been recorded.
- The Linux build in `examples/linux_node` carrying traffic between two other nodes. It has run on one
  router and answered for itself. It has not been seen to pass a packet on, and has not been through a
  power cycle.

## What is in here

| Path | What | Licence |
|---|---|---|
| `examples/mesh/main/rns_task.cpp` | Starts Reticulum once the mesh interface is up, announces, serves the page, watchdog | GPL-3.0 |
| `examples/mesh/main/UdpInterface.*` | Reticulum UDP interface on lwIP sockets (broadcast plus unicast copies) | GPL-3.0 |
| `examples/mesh/main/TcpServerInterface.*`, `softap.c` | 2.4 GHz access point and Reticulum TCP server for phones | GPL-3.0 |
| `examples/mesh/main/nodecfg.c`, `portal.c`, `nodelog.c`, `node.h` | Settings kept in flash, the setup button, the settings page, and the log kept in memory | GPL-3.0 |
| `examples/mesh/main/TcpClientInterface.*` | Reticulum TCP client interface (HDLC framing) | GPL-3.0 |
| `examples/linux_node/` | The same node as a Linux program, for OpenWrt HaLow routers. Run on one HT-H7608; see the lists above. | GPL-3.0 |
| `components/urns/` | Build glue that compiles microReticulum and its dependencies from `deps/` | GPL-3.0 |
| `boards/rc32-68/` | RC32-68 pin map and settings | GPL-3.0 |
| `build.sh`, `flash.sh`, `tools/` | Scripts | GPL-3.0 |
| `examples/`, `cmake/`, `Makefile` | Copied from [teapotlaboratories/esp-halow-examples](https://github.com/teapotlaboratories/esp-halow-examples) at `86cb8c09`, with local changes | Apache-2.0, see `LICENSES/` |
| `components/halow/` | Copied from [teapotlaboratories/mm-esp32-halow](https://github.com/teapotlaboratories/mm-esp32-halow) at `c9f3a572` (a patched morselib 2.12.3 with 802.11s mesh), with local changes | Apache-2.0 and others, see the licence files inside it |
| `vendor/morse-firmware/` | Copied unmodified from [MorseMicro/morse-firmware](https://github.com/MorseMicro/morse-firmware) at `fd41e1cf` | Morse Micro Binary Distribution Licence, see `vendor/morse-firmware/firmware/LICENSE` |

The first local changes to the two Teapot Laboratories trees are recorded as patches in `docs/patches/`.
Later changes to them are in this repository's git history: quieter driver logging, and the signal level of
each mesh peer taken from its beacons.

The mesh example's `app_main.c` also quiets the radio's IRQ pin (GPIO14) and drives GPIO3 high to power the
HaLow regulator before the radio starts. Both are needed on the RC32-68.

The Teapot Laboratories fork is called experimental and not production-ready by its authors.
Its original README is kept as `docs/UPSTREAM-README-esp-halow-examples.md`.

## What is not in here

- **Ready-made images.** You build your own. An image contains your network settings.
- **Heltec's calibration file** (`bcf_HC01_V2_3V3.mbin`). Its redistribution terms are not known to us, so it is
  not included. It comes from Heltec's `ESP_HaLow` repository, `tools/bcf/libbcf_HC01_V2_L.a`:

  ```
  ar x libbcf_HC01_V2_L.a bcf_HC01_V2_3V3.mbin.o
  objcopy -O binary --only-section=.rodata._fw_mbin bcf_HC01_V2_3V3.mbin.o bcf_HC01_V2_3V3.mbin
  ```

  The build also expects `bcf_HC01_V2_3V3.mbin.o` next to the `.mbin`.
- **Network values.** The mesh name, subnet and addresses in git are placeholders.
  Real values go in `boards/rc32-68/sdkconfig.local`, which is git-ignored.
  Copy `boards/rc32-68/sdkconfig.local.example`.
- **microReticulum and its dependencies.** Fetched into `deps/` (git-ignored) by `tools/fetch_deps.sh`
  at the commits and tags this was built with.

## Build

Needs ESP-IDF v5.4.2 installed (default location `~/esp/esp-idf`, override with `IDF_PATH`).

```
./tools/fetch_deps.sh
cp boards/rc32-68/sdkconfig.local.example boards/rc32-68/sdkconfig.local   # then edit it
RC_BCF_MBIN=/path/to/bcf_HC01_V2_3V3.mbin ./build.sh
```

The image is `build/mesh/rc32-68/mesh.bin`, about 2.6 MB. The log is `build.log`.

## Flash

```
PORT=/dev/cu.usbmodemXXX ./flash.sh
```

This writes the bootloader, the partition table and the app. Be sure which board is on the port.

## Things to know

- **The mesh passphrase is fixed and public.** The fork has one mesh passphrase compiled into the library
  (`MESH_SAE_PASSWORD` in `umac/mesh/umac_mesh.c`). Every node built from this source shares it. Do not
  treat a mesh built from this as private. Reticulum still encrypts its own traffic.
- **Private keys sit in the board's flash, unencrypted.** With `CONFIG_RNS_STORE_IDENTITY=y` (the default)
  the node keeps two 64-byte private keys in flash so its addresses stay the same across restarts. Anyone
  who can plug into the board's USB port can read them and pose as that node. Set it to `n` to get a new
  identity at every start instead. Path tables are not stored either way.
- **The factory passwords are public.** A board built with the defaults has the access point password
  `rnsgateway` and the settings page sign-in `admin` / `password`. The settings page shows a warning until
  both are changed. Change them before a board leaves your bench.
- **The settings page is plain HTTP.** Its password crosses the access point's WiFi unencrypted beyond
  what the WiFi password gives. The page answers only on the access point, not on the HaLow side.
- **Saving settings restarts the board.** Bad saved settings are ignored at start, so a bad save cannot
  lock you out. The 20 second button hold erases them.
- **The button is GPIO0,** the pin the chip reads at reset to choose flashing mode. The firmware acts
  only when the button is released, so it never restarts while the button is down.
- **Opening the USB serial port restarts the board.** Read the log from the settings page instead.
- **Linux mesh peers** (for example OpenWrt HaLow routers) needed management frame protection switched off on
  their mesh interface (`ieee80211w=0`) to pass traffic with this node.
- **Mesh forwarding off** (`CONFIG_EXAMPLE_MESH_LEAF=y`) means the board talks only to radios it hears
  directly. Use it with UDP-only settings. If your routers run OpenWrt, their forwarding is a separate
  switch on each router.
- **Transmit power.** There is no setting. The image asks for the legal maximum for the country code and
  the radio applies its own limit. On the RC32-68 the chip reported 25 dBm. Staying inside your local limit
  once antenna gain is added is up to you.
- **Random numbers.** Without the Arduino layer the Crypto library finds no hardware random source and warns
  at compile time. `rns_task.cpp` feeds the ESP32's hardware generator into the library's generator after it
  starts and before any key is made. This has been read, not tested.
- **Three workarounds for building microReticulum under plain ESP-IDF** live in `components/urns/CMakeLists.txt`
  and `rns_task.cpp`: two warnings demoted from errors, the library's bundled TLSF allocator renamed by macro,
  and a `nanosleep()` supplied by the app.

## Licence

The code written for this repository is GPL-3.0 (`LICENSE`). The TCP interface follows the framing used in
[microReticulum_Firmware](https://github.com/attermann/microReticulum_Firmware), which is GPL-3.0.
Third-party trees keep their own licences as listed in the table above.
