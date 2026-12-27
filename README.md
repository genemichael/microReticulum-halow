# microReticulum-halow

A [Reticulum](https://reticulum.network) transport node on the Heltec RC32-68 (ESP32-S3 with a Morse Micro
MM6108 Wi-Fi HaLow radio, 902 to 928 MHz in the US). It runs
[microReticulum](https://github.com/attermann/microReticulum) on plain ESP-IDF, with no Arduino layer.

**Status: experiment, not a product.** A few boards run it on one small network. What has been shown on
hardware and what has not is listed below. Read that list before you rely on anything here.

## The public mesh

Everything here is set up to join one shared network, so that boards built by different people find
each other without any arranging:

| Setting | Value |
|---|---|
| Mesh ID | `rns-halow` |
| Country and channel | `US`, S1G channel 43 (923.5 MHz, 1 MHz wide) |
| Address range | `10.9.9.x`, each board picks its own from its MAC |
| Reticulum | UDP broadcast on port 4242, mesh forwarding off |

A plain build uses these. The mesh passphrase is fixed and public (see "Things to know"), so this is an
open network. Reticulum encrypts its own traffic.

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
- Optional, as a separate image (`RNS_BLE=1 ./build.sh`): **appears to phone apps as an RNode over
  Bluetooth LE.** An app that can use an RNode (tried with Columba on an iPhone and Ratspeak on an
  Android phone) pairs with the board and
  uses it as its radio, with no change to the app. There is no LoRa radio: the board keeps the radio
  settings the app sends, reports them back, and carries the app's packets onto HaLow. In this image the
  2.4 GHz access point stays off, because the two together ran the board out of memory.
- Serves a settings page at `http://192.168.4.1/` on its access point: mode, access point name and
  password, the HaLow mesh ID and channel number, the page's own password, the board's status, and its
  recent log. Changing the mesh ID or channel needs no reflash. Each board names its access
  point `RNS-HaLow-` plus the last four characters of its MAC until the owner changes it.
- Has a setup button (the user button, GPIO0). Held 10 seconds and released, the access point and settings
  page come up for one start, even in standalone mode. Held 20 seconds and released, the saved settings
  are erased. Identities are not touched. In the Bluetooth image, held 5 seconds and released, a new
  phone can pair for two minutes.
- Optional: a TCP client link to a Reticulum server reachable over the mesh.
- Serves one short NomadNet page (400 bytes or less) and announces itself as a NomadNet node.
- Takes in transfers the sender compressed (bzip2), which Python Reticulum does by default.
- Keeps its identities across restarts (can be turned off).
- Restarts itself if the Reticulum task stops running (task watchdog, 30 seconds), or if the HaLow
  driver reports that the radio chip has stopped answering, and prints why it last restarted and how
  many times it has started.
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
- The 10 second button hold bringing up the access point and settings page on two boards, one of them a
  standalone board and one with the Bluetooth image (2026-12-25).
- A new mesh ID saved from the settings page on two boards. Both restarted on the saved mesh ID and
  linked to each other on it, and Reticulum packets passed between them over UDP. Their identities were
  unchanged (2026-12-25).

- **Bluetooth RNode image, one board, Columba on an iPhone (2026-12-02):**
  - Pairing with the fixed PIN after the 5 second button hold, and the phone reconnecting by itself
    after board restarts and after the interface was deleted and added again in the app.
  - Text messages delivered to a device four hops away in one to two seconds, each time the link was up.
  - A 1,054 byte message, which needs a link through the board and a multi-part transfer, delivered in
    one second.
  - A photo at the app's highest quality setting, and a short voice call that the caller described as
    great, with the app set to 125 kHz, spreading factor 5, coding rate 5.
  - About 700 packets from the phone and 320 to it in four minutes with nothing dropped on the
    Bluetooth side.
- **Bluetooth RNode image, Ratspeak on an Android phone (2026-12-02), as reported by the person who
  ran it:** text, a photo and a voice call, with the app set to 250 kHz, spreading factor 5, coding
  rate 5. The phone stayed connected on a walk with the board carried along.
- The task watchdog restarting a board whose Reticulum task was stuck behind a stalled HaLow radio
  (2026-12-02, twice).
- **The public mesh settings, 2026-12-27**, with two HD01 routers, one HT-H7608 and four boards: boards
  flashed with the one-file image came up as new on `rns-halow` and linked by radio to the routers and to
  each other with nothing set by hand; a computer cabled to one HD01 found a board's Reticulum destination
  at 1 hop across the radio, and pinged a Pi cabled to a second HD01 across the radio.

## What is known to go wrong

- **The HaLow radio sometimes stops taking and hearing frames.** The log shows
  `Transmit blocked: 6` once a second and the count of received packets stands still. Seen several
  times on 2026-12-02 on the Bluetooth image, once for seventeen minutes with the board otherwise
  looking alive. What happens: the radio chip stops answering, the HaLow driver's health check fails
  about 90 seconds later, and the driver's own recovery reloads the chip but has nothing to bring a mesh
  back. Why the chip stops is not known. It was not seen in about two and a half hours of logs from
  images without Bluetooth, and at least six times in about the same time with Bluetooth, which is
  suggestive and not proof.
  **The board now restarts itself when the driver reports this** (`CONFIG_RNS_RESTART_ON_RADIO_HANG`,
  on by default; restart reason `halow-radio-hung`). That is built and linked in. It has not yet been
  seen to act on a board.
- **In Columba on an iPhone, with the app's radio set to 500 kHz and spreading factor 6, sending a
  photo restarted the app's own Reticulum process every time** (four of four) and dropped the Bluetooth
  link with it. The same photo path worked at the settings in the list above. Why is not known.

## What has not been shown

- **Range.** Not tested yet.
- **Switching mode from the settings page, and the 20 second erase.** The code is in and builds. Neither
  has been tried on a board yet. Saving a mesh ID and the 10 second hold have (see above).
- **The channel field.** Only the mesh ID has been changed on a board. A different channel number has
  not been saved on one, and the fallback for a channel the radio refuses has not been seen to act.
- **A board joining HaLow after it started alone.** Up to 0.3.2 a board with no peer never started
  Reticulum, Bluetooth or the TCP server for phones. From 0.3.3 it waits 8 seconds and starts anyway.
  On 2026-12-26 one Bluetooth board with no peer in range started Reticulum and was advertising over
  Bluetooth about 11 seconds after power on. A peer arriving afterwards, a phone connecting over
  Bluetooth in that state, and the TCP server for phones in that state have not been seen yet.
- **Voice calls, beyond one short one.** An earlier LXST call across two boards connected and lost almost
  all of its audio. One short call through the Bluetooth image worked. Nothing longer has been tried.
- **A long reply sent by the board itself, on a board.** It failed over TCP until 2026-12-02. The cause
  was found (a packet for a link was cut to 464 bytes before the link's agreed size was applied) and is
  patched; with the patch it passes on a computer against Python Reticulum 1.5.4. It has not been tried
  on a board, so the page limit is still 400 bytes.
- **Any phone app other than Columba on an iPhone and Ratspeak on Android** with the Bluetooth image.
  Sideband has not been tried.
- **Bluetooth and the 2.4 GHz access point at the same time.** They ran the board out of internal memory.
  The Bluetooth image leaves the access point off.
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
| `examples/mesh/main/RnodeEmu.h`, `RnodeBle.*` | The board as an RNode over Bluetooth LE: the RNode protocol with no radio behind it, and the NimBLE service, pairing and Reticulum interface | GPL-3.0 |
| `boards/rc32-68/sdkconfig.ble-rnode` | Settings for the Bluetooth image | GPL-3.0 |
| `patches/` | Three fixes to microReticulum, applied by `tools/fetch_deps.sh`. None is in upstream at the commit used. | GPL-3.0 |
| `components/urns/libbz2/` | bzip2 1.0.8, unmodified, for compressed transfers | bzip2 licence, see `components/urns/libbz2/LICENSE` |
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

- **Ready-made images in the repository.** `tools/make_image.sh` turns your build into one flashable
  file (see "Flash"). An image contains Heltec's calibration file, whose sharing terms are not known to
  us, which is why none is kept in git.
- **Heltec's calibration file** (`bcf_HC01_V2_3V3.mbin`). Its redistribution terms are not known to us, so it is
  not included. It comes from Heltec's `ESP_HaLow` repository, `tools/bcf/libbcf_HC01_V2_L.a`:

  ```
  ar x libbcf_HC01_V2_L.a bcf_HC01_V2_3V3.mbin.o
  objcopy -O binary --only-section=.rodata._fw_mbin bcf_HC01_V2_3V3.mbin.o bcf_HC01_V2_3V3.mbin
  ```

  The build also expects `bcf_HC01_V2_3V3.mbin.o` next to the `.mbin`.
- **Private network values.** The values in git are the public mesh. If you want something else, put it
  in `boards/rc32-68/sdkconfig.local`, which is git-ignored. Copy `boards/rc32-68/sdkconfig.local.example`.
- **microReticulum and its dependencies.** Fetched into `deps/` (git-ignored) by `tools/fetch_deps.sh`
  at the commits and tags this was built with. microReticulum is at upstream commit `5dd9af9` (0.5.1 plus
  19 commits); the script then applies the three patches in `patches/`. If `deps/microReticulum` is
  left over from an older checkout the script says so and stops: remove that folder and run it again.

## Build

Needs ESP-IDF v5.4.2 installed (default location `~/esp/esp-idf`, override with `IDF_PATH`).

1. Get the libraries this builds on:

   ```
   ./tools/fetch_deps.sh
   ```

2. Get Heltec's calibration file, as described under "What is not in here".

3. Optional: your own name and passwords. Skip this to build a board for the public mesh as it is.

   ```
   cp boards/rc32-68/sdkconfig.local.example boards/rc32-68/sdkconfig.local   # then edit it
   ```

4. Build one of the two images:

   | Image | Command | What the board is |
   |---|---|---|
   | Transport | `RC_BCF_MBIN=/path/to/bcf_HC01_V2_3V3.mbin ./build.sh` | A HaLow repeater. Optional 2.4 GHz access point for phones. |
   | Bluetooth RNode | `RNS_BLE=1 RC_BCF_MBIN=/path/to/bcf_HC01_V2_3V3.mbin ./build.sh` | Looks like an RNode to a phone app over Bluetooth, and carries its traffic on HaLow. |

   Which one a board is depends on the image. Changing from one to the other means flashing again.

The result is `build/mesh/rc32-68/mesh.bin`, about 2.6 MB. The log is `build.log`.

## Flash

Two ways. Be sure which board is on the port.

**Keep the board's settings and identities** (an update):

```
PORT=/dev/cu.usbmodemXXX ./flash.sh
```

This writes the bootloader, the partition table and the app, and leaves the settings area alone.

**One file, for a new board or to hand to someone else:**

```
./tools/make_image.sh
python -m esptool --chip esp32s3 -p /dev/cu.usbmodemXXX -b 460800 write_flash 0x0 build/rc32-68-halow.bin
```

`make_image.sh` merges the three parts into `build/rc32-68-halow.bin`. Anyone with `esptool` can write that
one file at address 0, with no ESP-IDF installed (`pip install esptool`). It also covers the settings area,
so the board starts as new: saved settings and identities are erased, and it makes fresh identities.

A board flashed either way with the values in git joins the public mesh with nothing more to set.

## Things to know

- **Not built for many boards in one place yet.** This has been run with a handful of boards. Three
  limits in the code say a crowd will not work as it stands. None of them has been tested at size.
  - *Addresses.* A board picks its HaLow address from its MAC, one of 64. Two boards can land on the
    same one, and above 64 boards some must. Two boards that share an address drop each other's packets.
  - *Peer links.* A board holds at most 16 mesh peer links (`UMAC_MESH_MAX_PEERS`). In a crowd it can
    exchange frames with 16 others and no more. What it does with the 17th has not been looked at.
  - *Airtime.* Every board is a Reticulum transport node, so each repeats every new announce it hears
    once, and every packet also goes as a direct copy to up to 8 neighbours. With many boards in range
    of each other that is a great deal of traffic on one channel.

  Until these are dealt with, treat the default mesh ID as a way to try a few boards together, not as
  one mesh for everyone to join.
- **The mesh passphrase is fixed and public.** The fork has one mesh passphrase compiled into the library
  (`MESH_SAE_PASSWORD` in `umac/mesh/umac_mesh.c`). Every node built from this source shares it. Do not
  treat a mesh built from this as private. Reticulum still encrypts its own traffic.
- **Private keys sit in the board's flash, unencrypted.** With `CONFIG_RNS_STORE_IDENTITY=y` (the default)
  the node keeps two 64-byte private keys in flash so its addresses stay the same across restarts. Anyone
  who can plug into the board's USB port can read them and pose as that node. Set it to `n` to get a new
  identity at every start instead. Path tables are not stored either way.
- **The Bluetooth PIN is public.** The board has no display, so the pairing PIN is fixed: `123456` unless
  you change `CONFIG_RNS_BLE_PIN`. A new phone can pair only for two minutes after the button is held
  5 seconds, so pairing needs the board in hand. Reticulum traffic is encrypted end to end whatever the
  PIN.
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
