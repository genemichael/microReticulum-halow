# Setup: an RC32-68 Reticulum transport node on HaLow, with a Raspberry Pi gateway

This sets up two things:

1. One or more Heltec RC32-68 boards as Reticulum transport nodes that talk to each other over a HaLow mesh.
2. A Raspberry Pi running Python Reticulum that joins the same HaLow network, so the boards can reach the
   rest of your Reticulum network through it.

All values in this guide are examples. Use your own.

Status: bench experiment. This arrangement was run on two boards and one Pi on 2026-11-19. See "What has
and has not been shown" at the end.

## How it fits together

- The boards and your HaLow routers form one 802.11s mesh. Every node must use the same mesh name, country
  and channel.
- Each board runs Reticulum with a UDP interface on port 4242. A packet goes out as a broadcast to the
  whole subnet and also straight to each neighbor the board has heard recently.
- The Pi sits on the same IP subnet (for example on Ethernet behind a HaLow router) and runs a Reticulum
  `UDPInterface` on the same port.
- No server address is configured on the boards. A board talks to whatever it hears.

## Part 1: choose your radio and network values

Write these down first. Every HaLow device on your network must agree on the first three.

| Value | Example | Where it comes from |
|---|---|---|
| Country code | `US` | Two letters. Sets the legal channels and power limit. |
| S1G channel | `43` | Sets both frequency and bandwidth. See the table below. |
| Mesh name (mesh ID) | `my-mesh` | Your choice. Same on every node. |
| IPv4 subnet prefix | `10.9.9.` | Your choice. A /24. Must be the subnet your Pi is on. |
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
| `CONFIG_RNS_UDP_UNICAST` | Also send each packet straight to each neighbor, which the radio retries. Leave on. |
| `CONFIG_RNS_PATH_TABLE_MAX` | Most destinations to remember. About 1 KB of memory each. |
| `CONFIG_EXAMPLE_MESH_LEAF` | Optional. `y` turns off the mesh's own forwarding on this board, so Reticulum carries every hop. See the note below before using it. |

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

A status line follows every 10 seconds. `udp_nbrs` is the number of neighbors it can hear and `udp_rx`
should climb when anything else is on the network.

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

The board gets a new hash every time it restarts, because it stores nothing.

## Things to know

- **The mesh passphrase is fixed and public.** It is compiled into the HaLow library this project uses.
  Any node built from this source can join your mesh. Reticulum still encrypts its own traffic.
- **OpenWrt HaLow routers** needed management frame protection turned off on their mesh interface
  (`ieee80211w=0`) to pass traffic with the boards.
- **Mesh forwarding off (`CONFIG_EXAMPLE_MESH_LEAF=y`).** The board then talks only to radios it hears
  directly, plus broadcasts. It cannot open a TCP link to a host on a router's Ethernet port, so use it
  only with UDP-only settings.
- **Replies longer than one packet do not work** from this node to Python Reticulum. Keep pages short.

## What has and has not been shown

Shown on the bench, 2026-11-19, two boards and one Pi, United States, channel 43:

- Two boards exchanging Reticulum traffic over UDP with no server.
- A page fetched from a board that had no link except through another board, with the mesh's own
  forwarding turned off on both.
- With the Pi's interface in access point mode, a healthy board returned its page in 16 of 18 tries.

Not shown:

- Three or more boards in a line.
- Any country or channel other than the one above.
- Phones or other clients on the UDP interface.
- Running for days.
- Power draw.
