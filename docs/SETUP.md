# Setup: an RC32-68 Reticulum transport node on HaLow, with a Raspberry Pi gateway

This sets up two things:

1. One or more Heltec RC32-68 boards as Reticulum transport nodes that talk to each other over a HaLow mesh.
2. A Raspberry Pi running Python Reticulum that joins the same HaLow network, so the boards can reach the
   rest of your Reticulum network through it.

All values in this guide are examples. Use your own.

Status: experiment. This arrangement was first run on two boards and one Pi on 2026-11-19. See "What has
and has not been shown" at the end.

## How it fits together

- The boards and your HaLow routers form one 802.11s mesh. Every node must use the same mesh name, country
  and channel.
- Each board runs Reticulum with a UDP interface on port 4242. A packet goes out as a broadcast to the
  whole subnet and also straight to each neighbour the board has heard recently.
- The Pi sits on the same IP subnet (for example on Ethernet behind a HaLow router) and runs a Reticulum
  `UDPInterface` on the same port.
- No server address is configured on the boards. A board talks to whatever it hears.

## Part 1: choose your radio and network values

Write these down first. Every HaLow device on your network must agree on the first three.

| Value | Example | Where it comes from |
|---|---|---|
| Country code | `US` | Two letters. Sets the legal channels and power limit. |
| S1G channel | `43` | Sets both frequency and bandwidth. See the table below. |
| Mesh name (mesh ID) | `rns-halow` | The public mesh. Same on every node. |
| IPv4 subnet prefix | `10.9.9.` | The public mesh's range. A /24. Your Pi needs an address in it. |
| Reticulum UDP port | `4242` | Same on the boards and the Pi. |

### Channel numbers (United States)

In the US plan the centre frequency in MHz is `902 + channel / 2`, and the channel number also fixes the
bandwidth. This table is from memory of the channel plan, not from a measurement. Check it against the
channel list your HaLow router shows, and copy the channel number from the router if in doubt.

| Bandwidth | Channel numbers | Example |
|---|---|---|
| 1 MHz | odd numbers 1 to 51 | 43 is 923.5 MHz |
| 2 MHz | 2, 6, 10, ... 50 | 10 is 907.0 MHz |
| 4 MHz | 8, 16, 24, 32, 40, 48 | 24 is 914.0 MHz |
| 8 MHz | 12, 28, 44 | 28 is 916.0 MHz |

Narrower channels reach further and carry less. Other countries use different channel numbers. Use the
ones your country code allows.

### Transmit power

There is no setting for transmit power yet. The image asks the radio for the legal maximum for the
country code, and the radio applies its own limit. On the RC32-68 the chip reported 25 dBm. You are
responsible for staying inside your local limit once antenna gain is added.

## Part 2: the RC32-68

### What you need

- ESP-IDF v5.4.2 installed (default location `~/esp/esp-idf`).
- Heltec's calibration file `bcf_HC01_V2_3V3.mbin`. It is not in this repository. See README.md for where
  it comes from.
- A USB data cable.

### Settings

Fetch the libraries once:

```
./tools/fetch_deps.sh
```

Copy the example settings file and edit it. The copy is ignored by git, so your values stay private.

```
cp boards/rc32-68/sdkconfig.local.example boards/rc32-68/sdkconfig.local
```

Settings for a transport node:

```
# Radio
CONFIG_HALOW_COUNTRY_CODE="US"
CONFIG_EXAMPLE_MESH_S1G_CHANNEL=43
CONFIG_EXAMPLE_MESH_ID="my-mesh"

# Network
CONFIG_EXAMPLE_MESH_IPV4_PREFIX="10.9.9."
CONFIG_EXAMPLE_MESH_HOST_OCTET=0

# Reticulum
CONFIG_RNS_TRANSPORT=y
CONFIG_RNS_UDP=y
CONFIG_RNS_UDP_PORT=4242
CONFIG_RNS_UDP_UNICAST=y
CONFIG_RNS_TCP_HOST=""
CONFIG_RNS_NODE_NAME="My HaLow node"
CONFIG_RNS_ANNOUNCE_INTERVAL_S=300
CONFIG_RNS_PATH_TABLE_MAX=500
```

What the less obvious ones do:

| Setting | Meaning |
|---|---|
| `CONFIG_EXAMPLE_MESH_HOST_OCTET` | Last number of the board's address. `0` picks one from the board's MAC (100 to 163). Two boards can land on the same number. If they do, set a different fixed value on one of them. |
| `CONFIG_RNS_TCP_HOST` | Leave empty for a UDP-only node. Set it to a Reticulum TCP server's address if you also want a TCP link. |
| `CONFIG_RNS_UDP_UNICAST` | Also send each packet straight to each neighbour, which the radio retries. Leave on. |
| `CONFIG_RNS_PATH_TABLE_MAX` | Most destinations to remember. About 1 KB of memory each. |
| `CONFIG_EXAMPLE_MESH_LEAF` | Optional. `y` turns off the mesh's own forwarding on this board, so Reticulum carries every hop. See the note below before using it. |
| `CONFIG_RNS_STORE_IDENTITY` | On by default. The board keeps its identities in flash so its hashes stay the same across restarts. The private keys are stored unencrypted. See "Things to know". |
| `CONFIG_RNS_AP` | The mode a board starts in until its owner saves a choice. `y` is companion (2.4 GHz access point and a Reticulum TCP server for phones), `n` is standalone (2.4 GHz off). See Parts 5 and 6. |

The node serves one NomadNet page. To use your own text, put it in `boards/rc32-68/page.local.mu`
(also ignored by git). It must be 400 bytes or less.

### Build and flash

```
RC_BCF_MBIN=/path/to/bcf_HC01_V2_3V3.mbin ./build.sh
```

```
PORT=/dev/cu.usbmodemXXX ./flash.sh
```

Be sure which board is on the port before flashing.

### Check it

Open the board's serial console. Within about 10 seconds of starting you should see lines like these:

```
mesh: static IP 10.9.9.141/24
RNS: interfaces tcp=off udp=on
RNS: transport ENABLED
RNS: NomadNet node "My HaLow node" destination hash <32 hex characters>
UdpInterface: listening on port 4242, broadcasting to 10.9.9.255, unicast copies on
UdpInterface: new neighbour 10.9.9.x
```

A status line follows every 10 seconds. `udp_nbrs` is the number of neighbours it can hear and `udp_rx`
should climb when anything else is on the network. `boots` is how many times the board has started and
`last_restart` is why it last restarted.

Under it is one line for each mesh peer:

```
peer[0] <MAC> link=<state> rssi=-61 dBm noise=-103 dBm snr=42 dB beacon_age=<n> ms
```

The signal level is taken from that peer's beacons. Very close radios read near the top of the scale.

If `established_peers=0` stays in the mesh lines, the board is not joining the mesh. Check the country,
channel and mesh name against your routers first.

## Part 3: the Raspberry Pi

The Pi needs an address on the same subnet as the boards, for example `10.9.9.10`, usually by being
plugged into a HaLow router that bridges its Ethernet port to the mesh.

Add this block to the `[interfaces]` section of `~/.reticulum/config`:

```
[[HaLow UDP]]
type = UDPInterface
enabled = yes
mode = access_point
listen_ip = 0.0.0.0
listen_port = 4242
forward_ip = 10.9.9.255
forward_port = 4242
```

- `forward_ip` is your subnet prefix with `255` on the end.
- `mode = access_point` keeps announces from the Pi's other interfaces off the HaLow network. HaLow nodes
  still reach everything by asking for a path, and their own announces still go out to the rest of your
  network. Leave the line out if you want every announce carried onto HaLow.
- The Pi needs `enable_transport = True` to route between HaLow and its other interfaces.

Restart Reticulum:

```
sudo systemctl restart rnsd
```

Check it:

```
rnstatus
```

The list should include `UDPInterface[HaLow UDP/0.0.0.0:4242]` with Status Up.

### If the new interface does not appear

With `share_instance = Yes`, only one program on the Pi holds the interfaces: whichever started first.
If that is another program, such as an LXMF propagation node, restarting `rnsd` changes nothing. Stop
the other program, restart `rnsd`, then start the other program again.

## Part 4: check the whole path

On the Pi, using the hash the board printed:

```
rnpath <destination hash>
```

It should report a path on the HaLow UDP interface. From any NomadNet client on your network, open the
node by the same hash to load its page.

The board keeps the same hash across restarts. With `CONFIG_RNS_STORE_IDENTITY=n` it gets a new hash
every time it restarts.

## Part 5: phones through the board's own WiFi

The ESP32 on the RC32-68 has an ordinary 2.4 GHz WiFi radio beside the HaLow radio. In companion mode the
board offers a WiFi name and runs a Reticulum TCP server on it. To build an image that starts in
companion mode:

```
CONFIG_RNS_TRANSPORT=y
CONFIG_RNS_AP=y
CONFIG_RNS_AP_CHANNEL=6
CONFIG_RNS_TCP_SERVER_PORT=4242
```

- The WiFi name is `RNS-HaLow-` plus the last four characters of the board's MAC, for example
  `RNS-HaLow-1A2B`, so every board from one image has its own name.
- The password is `rnsgateway` and the settings page sign-in is `admin` / `password`. These are public.
  Change them on the settings page (Part 6). To build in your own, set `CONFIG_RNS_AP_SSID`,
  `CONFIG_RNS_AP_PASSWORD` and `CONFIG_RNS_PORTAL_PASSWORD`.
- The channel here is the 2.4 GHz WiFi channel (1 to 11). It has nothing to do with the HaLow channel.
- Up to 4 Reticulum apps at once. Each app on a phone counts as one.

On the phone, join that WiFi name. It has no internet, so the phone may warn you. In Sideband, Columba or
NomadNet add a TCP client interface to `192.168.4.1` port `4242`. The board carries the phone's Reticulum
traffic onto HaLow. The server listens on the access point only, not on the HaLow side.

## Part 6: the settings page and the button

Nothing here needs a reflash.

### The settings page

Join the board's WiFi and type `192.168.4.1` into a browser. The board does not announce the page, so
the phone will not prompt you to sign in to the network. Sign in with user `admin` and the page password.

The page has:

- **Status:** the board's two newest status lines, with mode, start count, last restart reason and
  neighbour counts.
- **Log** and **Connections and restarts:** the board's recent console lines, and a shorter list that
  keeps starts, phones joining and leaving, and settings changes. Opening the USB serial port restarts
  the board, so this is the way to read the log without doing that. Both are lost at a restart.
- **Mode:** companion or standalone.
- **Access point:** name, and password (8 to 63 characters, or empty for an open network).
- **HaLow mesh:** the mesh ID and the channel number. Every HaLow device on your network must use the
  same two values, so a board you change cannot hear the others until they are changed too. The channel
  number also sets the channel width (see part 1) and must be one your country allows. If the radio
  refuses the number, the board forgets the saved mesh ID and channel, restarts, and comes back on the
  ones built into its image. The network address range is still built into the image.
- **Settings page:** a new password for the page.
- **Restart** and **erase saved settings.**

Saving restarts the board. A yellow warning stays at the top until both factory passwords are changed.

### Standalone mode

In standalone mode the 2.4 GHz radio is off and there is no settings page. The board is a HaLow
transport node only. Use the button to get back in.

### The button

The user button on the RC32-68 (GPIO0). Nothing happens until you let go.

| Hold, then release | What happens |
|---|---|
| 5 seconds | Bluetooth image only: a new phone can pair for the next two minutes. See part 7. |
| 10 seconds | The board restarts with the access point and settings page on for that one start, using the saved name and password. Saved settings are not changed. |
| 20 seconds | The saved settings are erased, then the same. The board is back to the name and passwords built into its image. Its identities are kept. |

A board with no button wired can set `CONFIG_RNS_BUTTON_GPIO=-1`.

## Part 7: a phone over Bluetooth (the board as an RNode)

A second image makes the board look like an RNode to a phone app. The app needs no change: it pairs
with the board, sets it up as it would a LoRa radio, and its packets go out over HaLow. Tried with
Columba on an iPhone and with Ratspeak on an Android phone. Not tried with Sideband.

### Build

```
RNS_BLE=1 RC_BCF_MBIN=/path/to/bcf_HC01_V2_3V3.mbin ./build.sh
```

Then flash as in part 2. In this image the 2.4 GHz access point and its TCP server stay off, whatever
mode is saved: with both on, the board ran out of internal memory as soon as a phone connected. The
settings page is still there in a setup session (button held 10 seconds), and Bluetooth is off for that
one start.

### Pair

1. Hold the user button 5 seconds and let go. For the next two minutes a new phone can pair. Nothing on
   the board shows this; the log line is `BLE: pairing mode on`.
2. In the app, add an RNode over Bluetooth. The board is named `RNode` plus four characters.
3. PIN `123456`.

A phone that has paired reconnects by itself from then on, with no PIN and no button, including after
the board restarts. A phone that has not paired is refused outside those two minutes.

### Radio settings in the app

The board has no LoRa radio. It stores whatever the app sets and reports the same values back, because
the app checks them. None of them changes anything on the air. What they do change is the speed the app
believes the link has, and the app paces itself and sets its timeouts from that.

Use these. Text, a photo and a voice call were shown with them in Columba on an iPhone:

| Setting | Value |
|---|---|
| Frequency | Any value the app accepts. 923.5 MHz was used. |
| Bandwidth | 125 kHz |
| Spreading factor | 5 |
| Coding rate | 5 (4/5) |
| Transmit power | Any value. Not used. |

With these the app works to 15,625 bit/s. In Ratspeak on Android, 250 kHz with spreading factor 5 and
coding rate 5 (31,250 bit/s) also worked for text, a photo and a call.

What was tried, all on 2026-12-02, one board:

| App | Bandwidth, spreading factor, coding rate | Speed the app assumes | Text | Photo | Voice call |
|---|---|---|---|---|---|
| Columba, iPhone | 125 kHz, 7, 7 | 3,906 bit/s | not tried | delivered | not tried |
| Columba, iPhone | 125 kHz, 5, 5 | 15,625 bit/s | delivered | delivered, highest quality | one short call, good |
| Columba, iPhone | 250 kHz, 7, 5 | 10,937 bit/s | not tried | no result: the HaLow radio had stalled | not tried |
| Columba, iPhone | 500 kHz, 6, 7 | 26,785 bit/s | delivered | the app restarted its Reticulum process, four times of four | not tried |
| Ratspeak, Android | 250 kHz, 5, 5 | 31,250 bit/s | worked | worked | worked |

The Ratspeak row is as reported by the person who ran it; the board's log was not kept for it.

The real rate over Bluetooth and HaLow was well above the assumed speed in every run that worked. A
transfer of about 400 packets finished in under a minute while the app assumed 3,906 bit/s.

### What to expect

- The Bluetooth side is in Reticulum's access point mode. The board does not push the mesh's announces
  to the phone. The app learns a destination when it asks for its path.
- The phone must be within Bluetooth range of the board.
- If messages stop going out while the app still shows the RNode as connected, the HaLow side may have
  stalled (see "Things to know"). The board should restart itself within about two minutes. If it does
  not, power-cycle it.

## Part 8: Heltec HaLow routers (HD01, HT-H7608) on the mesh

These routers run OpenWrt with a Morse Micro radio. In mesh mode they bridge their Ethernet port and their
2.4 GHz access point onto the HaLow mesh, so a computer plugged into one is on the mesh. Done on two HD01s
and one HT-H7608 on 2026-12-27. The commands below are the ones that were run.

A router needs three things: the mesh ID, mesh forwarding off, and a firewall that keeps trusting the mesh
bridge. The channel (43) and the mesh passphrase were already right on all three.

### First: the bridge name

Two layouts were met. Find yours with `uci show wireless | grep "mode='mesh'" -A8 | grep network`.

| Router as found | Network | Bridge |
|---|---|---|
| HD01 with its own address | `lan` | `br-lan` |
| HD01 or HT-H7608 in bridge mode, no address of its own | `ahwlan` | `br-ahwlan` |

### If the router refuses every login

A router in bridge mode asks for an address (DHCP). While nothing answers, its firewall trusts no network
at all: SSH and the web page are refused, pings come back "Destination Port Unreachable", and a Reticulum
node running on the router hears nothing.

Give it an address for a few minutes from the computer cabled to it. This runs only while you watch and
saves nothing:

```
sudo dnsmasq --no-daemon --port=0 --interface=eth0 --bind-interfaces --dhcp-range=10.9.9.200,10.9.9.210,255.255.255.0,10m --dhcp-option=3 --dhcp-option=6 --log-dhcp
```

Watch for a `DHCPACK` line with the router's name, then log in at the address on that line
(`ssh root@10.9.9.2xx`). Leave it running until the steps below are done. The range `.200` to `.210` is
clear of the addresses boards give themselves (`.100` to `.163`).

### The three settings

On the router. Keep a copy first:

```
cp -r /etc/config /root/cfg-before-rns-halow
```

Make the firewall trust the mesh bridge all the time (bridge mode routers; use your bridge name):

```
uci add_list firewall.ahwlan.device='br-ahwlan' && uci commit firewall && /etc/init.d/firewall reload
```

Mesh forwarding off, so Reticulum carries every hop. The ordinary wireless setting is ignored on these
routers; this is the one that works:

```
uci set mesh11sd.mesh_params.mesh_fwding='0' && uci commit mesh11sd
```

The mesh ID, last, because it restarts the radios:

```
uci set wireless.default_radio1.mesh_id='rns-halow' && uci commit wireless && wifi reload
```

Check after about 40 seconds:

```
uci get wireless.default_radio1.mesh_id; iw dev wlan0 get mesh_param mesh_fwding; iw dev wlan0 station dump | grep -E "Station|signal:|plink"
```

Expect `rns-halow`, `0`, and a station line with `ESTAB` for each mesh device in range. `iw dev wlan0 info`
shows "channel 161 (5805 MHz)" on these routers whatever the real channel is; `morse_cli -i wlan0 channel`
shows the real one.

After the firewall change a router can be reached across the mesh at its link-local address, which never
changes: `ssh root@fe80::...%eth0` from a computer on the mesh, with the router's own MAC in the address.

Undo: copy the files back from `/root/cfg-before-rns-halow/config` and restart the router.

### The computer behind the router

A Pi or other Linux computer cabled to the router needs an address in `10.9.9.x` and the Reticulum
interface from part 3. With NetworkManager, adding an address beside the one it has:

```
sudo nmcli con mod "<connection name>" +ipv4.addresses 10.9.9.10/24
sudo nmcli device reapply eth0
```

Pick a number below `.100` or above `.163`, and different on each computer. Then set `forward_ip =
10.9.9.255` in the `[[HaLow UDP]]` block and restart `rnsd`. Reticulum reads its settings only when it starts.

### Shown, and not

- Shown: a board linked by radio to an HD01 and to the HT-H7608 on `rns-halow`; a Reticulum path from a
  computer cabled to one HD01, across the radio, to a board (1 hop); a ping from that computer across the
  radio and a second HD01 to a Pi cabled to it; the HT-H7608 restarting with nothing handing out addresses
  and answering by itself.
- Not shown: Reticulum between the two cabled computers across the radio; a router as a repeater between
  two devices out of each other's range.
- One thing seen and not explained: an HT-H7608 with a computer cabled to it restarted each time a Mac
  joined its 2.4 GHz access point. With the cable out it did not.

## Things to know

- **The HaLow radio sometimes stalls.** The radio chip stops answering; about 90 seconds later the log
  shows `Health check failed`, then `Transmit blocked: 6`, and nothing is received. Seen several times
  on 2026-12-02 on the Bluetooth image. The cause is not known. The board now restarts itself when the
  driver reports it (restart reason `halow-radio-hung`), so it should be back within about two
  minutes of the chip stopping. That restart is built in but has not yet been seen to act on a board.
  A board built before this stays up and deaf until it is power-cycled.
- **The Bluetooth PIN is public** (`123456` unless you change `CONFIG_RNS_BLE_PIN`). Pairing needs the
  button, so it needs the board in hand.
- **The mesh passphrase is fixed and public.** It is compiled into the HaLow library this project uses.
  Any node built from this source can join your mesh. Reticulum still encrypts its own traffic.
- **OpenWrt HaLow routers** needed management frame protection turned off on their mesh interface
  (`ieee80211w=0`) to pass traffic with the boards.
- **Mesh forwarding off (`CONFIG_EXAMPLE_MESH_LEAF=y`).** The board then talks only to radios it hears
  directly, plus broadcasts. It cannot open a TCP link to a host on a router's Ethernet port, so use it
  only with UDP-only settings.
- **Keep the board's own page short.** A long reply sent by the board itself failed over TCP until
  2026-12-02. The cause is patched and passes on a computer, but has not been tried on a board, so the
  build still refuses a page over 400 bytes.
- **Private keys in flash.** With `CONFIG_RNS_STORE_IDENTITY=y` two 64-byte private keys sit in the
  board's flash unencrypted. Anyone who can plug into the board's USB port can read them and pose as that
  node. To wipe them, erase the `nvs` partition (offset 0x9000, size 0x6000). The board makes new ones
  at the next start.
- **Watchdog.** If the Reticulum task stops running for 30 seconds the board restarts itself. Seen to
  fire and bring the board back twice on 2026-12-02, each time behind a stalled HaLow radio.
- **Routers keep their own forwarding switch.** `CONFIG_EXAMPLE_MESH_LEAF=y` only changes the board. On
  the OpenWrt HaLow routers we use, mesh forwarding was turned off with
  `uci set mesh11sd.mesh_params.mesh_fwding=0; uci commit; wifi reload`.

## What has and has not been shown

Shown on 2026-12-02, one board with the Bluetooth image, Columba on an iPhone:

- Pairing with the PIN after the 5 second hold. Reconnecting without it afterwards.
- Text messages delivered to a device four hops away in one to two seconds.
- A 1,054 byte message (a link through the board and a multi-part transfer) delivered in one second.
- A photo at the app's highest quality, and one short voice call, at 125 kHz, spreading factor 5,
  coding rate 5.
- Ratspeak on an Android phone at 250 kHz, spreading factor 5, coding rate 5: text, a photo and a
  voice call, as reported by the person who ran it.
- Not shown: Sideband, a long call, more than one phone at once, range.

Shown on the bench, 2026-11-19, two boards and one Pi, United States, channel 43:

- Two boards exchanging Reticulum traffic over UDP with no server.
- A page fetched from a board that had no link except through another board, with the mesh's own
  forwarding turned off on both.
- With the Pi's interface in access point mode, a healthy board returned its page in 16 of 18 tries.

Shown on 2026-11-29, one board with the access point on:

- A phone joined to the board's 2.4 GHz access point exchanged messages with a phone on the internet,
  through the board, HaLow, a HaLow router and a Linux host running Python Reticulum.
- The board's identities loaded unchanged after a restart.

Shown on 2026-12-01:

- The settings page on a phone: sign-in, the status box and the log page.
- Three boards from the same source each came up with their own access point name.

Shown on 2026-12-25, two boards:

- The 10 second button hold bringing up the access point and settings page, on a standalone board and on
  a board with the Bluetooth image.
- A new mesh ID saved from the settings page on both. They restarted on it, linked to each other and
  passed Reticulum packets over UDP, with their identities unchanged.

Not shown:

- Range. Not tested yet.
- Switching mode from the settings page, and the 20 second erase. Neither has been tried on a board yet.
- A channel number changed from the settings page, and the fallback when the radio refuses one.
- A board that started with no HaLow peer in range (new in 0.3.3) picking up a peer that arrives later.
  The start itself was seen on one Bluetooth board on 2026-12-26: Bluetooth was advertising about 11
  seconds after power on with no peer.
- Whether routes through a board survive its restart.
- Three or more boards in a line.
- Any country or channel other than the one above.
- Running for weeks.
- Power draw. Nothing has been measured.
