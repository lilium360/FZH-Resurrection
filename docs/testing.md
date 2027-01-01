# Testing

## Unit checks

See [building.md](building.md): `npm run typecheck`, `npm run check:i18n`, `npm test` and
`cargo test --lib` in `launcher/`. `emulator\build.ps1` also builds and runs `vr_checks`
(`emulator/tests/vr/`), checks of the VR helpers that need no headset; the build fails when one
fails. The pak tests compare the Rust output byte for byte with golden
files written by `tools/modpak.py` (`launcher/src-tauri/tests/fixtures/`); regenerate them with:

```
python tools/modpak.py pack launcher/src-tauri/tests/fixtures/pak-src launcher/src-tauri/tests/fixtures/reference.pak
python tools/modpak.py mod --ini-dir launcher/src-tauri/tests/fixtures/pak-src --out launcher/src-tauri/tests/fixtures/mod-reference.pak <lines of mod-inputs.txt>
```

The controller icons of the mod pak are checked against a real dump by hand: with
`FZH_MOD_GAME_PAK` set to the dump's `firewall-ps4.pak` and `FZH_MOD_OUT` to a file,
`cargo test --lib live_icons -- --ignored` writes the mod pak with the icons of the full VR
mode's layout (`FZH_MOD_ICONS` for another). `python tools/controller-icons.py --sheet <png>` redraws the icons
and shows them all in one picture; commit the `controller-icons.bin` it writes.

The tests of the emulator's network core (sockets, the P2P transport and its relays, the wire
format, how a join is judged) are in `emulator/tests/network/`, most of them upstream's. They have
their own build folder and need no game:

```
powershell -ExecutionPolicy Bypass -File emulator\test-net.ps1 [-Filter "P2PTransport.*"]
```

## A local server

On the same PC, in `server/cloudflare` after `npm ci` ([self-hosting.md](self-hosting.md) has the rest):

```
set ADDRESS=127.0.0.1
node selfhost/serve.mjs
```

Its tests: `npm test`, which runs those of the code in Cloudflare's test runtime and then those of the server as
a whole (`selfhost/test/`).

The launcher uses `127.0.0.1` when built without `FZH_DEFAULT_SERVER`, or as a private server.

## Runs without the launcher UI

The tools in `tools/` use the launcher's data folder (`FZH_DATA_DIR`, default
`%LOCALAPPDATA%\com.fzh-resurrection.launcher`): choose the game folder and sign in once in the
launcher, start the game once from it, then:

```
powershell -ExecutionPolicy Bypass -File tools\run.ps1 [-VR] [-Aim] [-Seconds 120] [-InputScript tools\input\login.txt]
powershell -ExecutionPolicy Bypass -File tools\test-run.ps1 -Name login1 -Seconds 110 -InputScript tools\input\login.txt [-Aim]
powershell -ExecutionPolicy Bypass -File tools\warmup-cache.ps1
```

`test-run.ps1` keeps `shad_log.txt` and the screenshots in `test-runs\<name>\` and prints the exit,
the first crash line and, with `-BackendLog`, the backend requests of the run.

The emulator is `emulator\build\win\shadps4.exe` unless `-Emulator` or `FZH_EMULATOR` says otherwise.

### Input scripts

One step per line: `<start seconds> <hold seconds> <input>...`, times from emulator start; `#`
starts a comment. Inputs: button names (`cross`, `circle`, `square`, `triangle`, `up`, `down`,
`left`, `right`, `l1`, `r1`, `l2`, `r2`, `l3`, `r3`, `options`, `touchpad`), sticks (`lx=`, `ly=`,
`rx=`, `ry=`, 0..255, 128 centred), `worn=1` (headset on), `padrot=yaw,pitch,roll` (controller
direction in degrees, kept until changed), `pad=x,y,z,yaw,pitch,roll` (its place too, metres from
the resting head), `offhand=x,y,z,yaw,pitch,roll` (the headset's other controller). The emulator's
`src/input/scripted_input.h` lists the rest. With `FZH_LIVE_INPUT=<file>`, `run.ps1` passes a script
the emulator re-reads whenever it changes, to drive a running game.

| Script | What it does |
|---|---|
| `login.txt` | LOGIN on the title screen |
| `solo.txt` | LOGIN, TRAINING > SOLO (no network needed) |
| `public-match-first.txt`, `public-match-second.txt` | a public TRAINING match between two instances; the second picks PUBLIC later and finds the first one's room |
| `public-contract-first.txt`, `public-contract-second.txt` | the same for CONTRACTS, players against players |
| `private-lobby.txt` | LOGIN, TRAINING > PRIVATE |
| `contractors.txt` | LOGIN, the CONTRACTOR tab, then page by page to the DLC contractors |
| `invite-host.txt`, `invite-host-slow.txt`, `invite-guest.txt` | invitation between two instances (below) |
| `warmup.txt` | the shader cache warm-up, also bundled with the launcher |

The menu positions assume the pad is still while a screen loads: the game takes the pad's pose at
that moment as its reference.

## Two instances on one PC

Each instance needs its own shadNet account and P2P port. `run.ps1 -Instance 2` uses
`<data>\run2\user`: on first use it copies instance 1's `config.json` and `host_overrides.json`;
copy `users.json` there yourself and change `shadnet_npid` / `shadnet_password` to a second
account. `p2p_port` is set to 3657 + instance number. The second instance picks PUBLIC later and
finds the first one's room; when the match starts follows the game's own lobby rules (the mod pak
changes them only for the warm-up):

```
start powershell -File tools\test-run.ps1 -Name pub1 -Instance 1 -Seconds 300 -InputScript tools\input\public-match-first.txt
start powershell -File tools\test-run.ps1 -Name pub2 -Instance 2 -Seconds 300 -InputScript tools\input\public-match-second.txt
```

Invitations: the two accounts must be friends. Set `SHADPS4_DBG_INVITE_AUTO=<seconds>` for both
runs: the invitation dialog then picks the first friend and sends, and the invitee's prompt is
accepted, that many seconds after they appear; `SHADPS4_DBG_INVITE_TO=<online id>` makes the
dialog pick that friend instead of the first. Run `invite-host-slow.txt` for the host when both
instances start together (the guest must be in the main menu first) and `invite-guest.txt` for
the guest.

## The invitation bench

`node tools/bench/bench.mjs --cycles 20` measures how often an invitation join holds. It starts
the server of `server/cloudflare` locally (`selfhost/serve.mjs`), a simulated internet, a host instance that
opens a private lobby and, once per cycle, a guest instance that accepts the host's invitation;
after `--watch` seconds the guest's log is read and the guest is stopped. Both instances must have
been set up once with `tools\run.ps1 -Instance <n>` (3 and 4 unless `--host` / `--guest` say
otherwise); their `config.json`, `users.json` and `host_overrides.json` are pointed at the local
server and at two accounts made for the run, and put back at the end.

On one PC everything arrives at once and there is no router in between, so all that the emulators
send each other goes through `shadps4_net_lab` (`emulator/tests/network/net_lab.cpp`, built by
`test-net.ps1`), with `SHADPS4_P2P_TEST_NET`. Every player has a home behind a router; only loopback
addresses are used.

- `--delay`, `--jitter` (ms, one way) and `--loss` (%) are the distance between two homes;
  `--guest-loss` is what leaves the guest's on top;
- `--host-router` and `--guest-router` say who the routers let in: `open` anybody, `full-cone` anybody
  once a port was used, `restricted` the addresses written to, `port-restricted` those and their ports
  (most homes, and what both have unless said otherwise), `symmetric` the same with another public
  port for each destination. A symmetric router and a port-restricted or symmetric one never meet
  without a relay;
- `--v6` gives both homes IPv6 as well;
- `--relays 2` puts two more players online who serve a relay, every other one behind a router that
  has to be asked to let somebody in; `--relay` is one of them and two symmetric routers;
- `--hosted <folder>` adds the hosted relay, which the server opens a room on for two players that nothing
  else brings together: with two symmetric routers and no `--relays` it is the only way. It is PurrNet's own,
  running on this PC. Build it once from a checkout of https://github.com/PurrNet/PurrRelay with
  `node tools/bench/purrlay/build.mjs <checkout> <folder>`, which needs the .NET 10 desktop runtime and Visual
  Studio's C# compiler, no SDK. The `ways` and `others` columns call it `hosted` and `h`;
- `--players 4` has four players without a game enter the lobby 12 seconds after the invitation, behind
  routers of every kind. They are signed in like anybody and use the emulator's own network code. The
  `others` column says how each reaches the host and the guest: `d` directly, `r` through a relay, `-`
  not at all;
- `--notify-delay` (ms) holds back the server's notifications to the other players
  (`TEST_NOTIFY_DELAY_MS`, a variable of the Worker meant for local runs only). The game goes another
  way into a lobby when the host's message is some 60 to 90 ms late, so try both 0 and 120;
- `--server-delay` (ms, each way) puts the two players that far from the server.

`<out>\results.txt` has one row per cycle: the result (`ok`, `failed: <the game's message>`, `game
connection closed`, `joined, no character`: a connection that holds, but the lobby gave the guest
neither a panel, nor hands, nor a voice; ...), how many times the game opened its connection, the times
from the accept to the room and to the first game packet, the `ways` the guest used to reach the host,
in order, and the longest `silence` after the trouble, as the guest and as the host heard it. A game that
loads a level stops for about four seconds and is silent too: only a silence on both sides is the
network's. The rest of the row is what each side's log says of the game's P2P port: datagrams dropped, the fullest the receive queue got, the
longest a datagram waited to be read, packets sent in the busiest 10 seconds (the game sends in step
with its frames), and the memory, handles and age in cycles of the host. `<out>\cycle-NN\` keeps the
guest's log and the host's lines of that cycle; every line starts with the time of day, and the
first 64 datagrams of each P2P socket are listed (`socket N datagram K of the first 64`), so the two
can be read side by side. A cycle takes about two minutes, most of it the guest starting.

Things go wrong on request, 25 seconds after the invitation unless said otherwise:

- `--break way`: nothing passes between the two homes any more; `--break router`: the guest's router
  starts again and gives out other ports; `--break relay`: the relay in use goes off the net;
  `--break hosted`: the hosted one starts again and has forgotten everything;
  `--break line --break-for 5`: the guest's line is dead for 5 seconds;
- `--cut-host 20` cuts the host off the server for 20 seconds; `--cut-guest 5` does it to the guest;
- `--restart-server` stops the local server and starts it again with its data, as when a new version is
  published;
- `--ghost` lets a fake player nobody can reach enter the lobby 15 seconds after the invitation;
- `--mute-stun 12` keeps the host's public address from the server until 12 seconds after the
  invitation (with `--restart-host-every 1`);
- `--stay` keeps the guest running: it leaves with the lobby's EXIT and accepts the next invitation
  from its menu, instead of being stopped (which is what a crash looks like to the host);
- `--restart-host-every 40` starts the host afresh now and then, to tell what grows with its age
  from what grows with the run.

`--real-net` leaves the simulated internet out: the two games use the PC's own addresses, its router and a
public STUN server, as at a player's home. They are in the same home then and find each other there.

`--mode contracts` does all this in CONTRACTS, players against players, instead of TRAINING, all against the
bots. Try both: the host checks more there. It gives a team only to who asked for a place with the right
account number, and puts everybody else out with "Your connection to the host has been lost". Who has no
preference goes to the side with more players until that has four, so two are always on the same one: with
`--versus` the guest changes side in the private lobby and the host presses START.

`--second 5` invites another real guest, instance 5, after the first. The host counts the places that are
asked for as well as the players that are there, which shows only as a lobby fills up. With `--second-again` it
leaves, or is put out, and is invited once more. Three games need 24 GB of memory free, page file included.

The calibration panel of the headset is played without one with `SHADPS4_DBG_GRIP_PANEL=1` and an input
script: `l3 r3` on one line presses both sticks (let go within a second they reset the view, held they open
the panel), `lx=`, `ly=`, `cross` and `circle` play it, and the gun of `pad=` moves with it.
`SHADPS4_XR_GRIP_FILE` names the file it saves to, and `SHADPS4_DBG_INVITE_DUMP=<folder>` writes the panel as
the headset shows it.

`--scenario match` plays a match instead: the two meet in a public lobby, and what goes wrong
(`--break`, `--cut-host`, `--cut-guest`, `--restart-server`) does so `--cut-at` seconds after both reached the
title. It needs a `--data` folder whose mod pak starts a match with two players after a short
countdown, with junctions (`mklink /J`) named `run3`, `run4` and `game\CUSA11182` to the launcher's
own folders; remove those with `rmdir` before deleting the folder, or what they point to goes with it:

```
python tools\modpak.py mod 2 20 "[SystemSettings]FCDebug.Session.PVPPlayers=2" --server=127.0.0.1 --out <folder>\game\CUSA11182-mods\firewall\content\paks\zz-fzh-mod_P.pak
```

2 is for TRAINING, `PVPPlayers` for CONTRACTS, which waits for eight otherwise.

Nobody moves the players, and after a few minutes the game removes them for being idle: keep
`--cut-at` and `--watch` short. With `--moving` they take a few steps to and fro and shoot: the enemies
come, the mission often ends sooner than the game removes them, and they are back in the lobby for the
next one.
With `--friends` the two do not meet by chance: the guest joins the host's squad in the menu, and follows it
into the public match that the host picks.
`--talking` has both speak, with noise in place of what the microphone hears. `--rejoins 2` has the guest
enter the lobby twice and disappear before the match, to see what the host keeps of players who left.
`SHADPS4_SHOT_SECONDS=30,200` in the environment makes both emulators save a picture every 30 seconds
from the 200th on, in `<data>\run<N>\user\screenshots`.

`--emulator <exe>` runs another build and `--server <folder>` another checkout's server, to compare
two under the same conditions or to try an old one with a new one. Leave the PC alone
meanwhile.

### What the game sends

`--record` keeps every P2P datagram of both games in `<out>\host-1.p2p`, `guest-1.p2p` and so on, one file
per start of the emulator (`SHADPS4_P2P_RECORD=<file>` does it without the bench). They hold what the two
games tell each other, names and voices included: do not hand them around.

`node tools/bench/traffic.mjs <file>` adds them up by port and, for the game's own connection, by channel:
Unreal gives each actor that both sides know a channel, and the reader names it after what it says when it
opens. `--every 5` shows how it goes over time, `--received` the other direction, `--dump <channel>` what
a channel carried.

That is how the lobby's traffic was understood. The host keeps everybody's equipment in one text, 1.7 KB
or more for each player who ever joined, and sends it whole, over several packets. Unreal drops a packet
that arrives after a newer one, so on a line that mixes packets up the text never arrived whole and was sent
again and again: 45 KB/s, all the game allows itself, for as long as the lobby lasted. The emulator puts
packets back in order (`emulator/src/core/net/p2p_order.h`), and a lobby at rest takes 1 KB/s. The
`ReportTraffic` lines of the log say how many packets a line lost and how many were put back in order.

## When the connection to the server drops

The server keeps the place of a player whose connection drops for 45 seconds
(`server/cloudflare/src/connections.js`): the others are not told, and the emulator gets back in with
a token, without a word to the game. The log says so:

```
Connection dropped at 20:17:30, the server keeps our place for 45 s
Session resumed at 20:17:31, 640 ms after the drop, attempt 2
Room 2 after the interruption: 0 events missed
```

`Connection not resumed after ...` is the end of it: the game is told that the player signed out, the
emulator signs in anew, starts the game's matching contexts on the server again and ends the rooms
the game believed to be in. The bench's `resumed ms` column has how long each interruption lasted, the
guest's first, then the host's.

## How players reach each other

The title and everything above the transport know a player by an address made of the account's number,
`100.64.x.y:3658`, the same on every PC. What really leads there is found and kept by
`emulator/src/core/net/p2p_links.h`: the server gives each pair a key and each other's addresses
(`server/cloudflare/src/contacts.js`), all of them are tried at once together with the relays that other
players serve, and the best one that answers is used. It is asked all along; when it stops answering,
the next best takes its place. Everything is sealed with the pair's key, so a relay can neither read nor
change what it carries. The log says which way is in use:

```
P2P player 2: direct, 203.0.113.2:3661 (59 ms), found after 505 ms
P2P player 2: now relay of player 4, 203.0.113.50:3658 (122 ms) (the other stopped answering)
P2P player 2: no way answers any more
```

When nothing answers for a moment, the server opens a room for the two on a hosted relay, PurrNet's
(`server/cloudflare/src/hostedrooms.js`, `core/net/p2p_room.h` and, for its protocol, `core/net/lite_net.h`).
It is the last way in every sense: used while no other answers, left 20 seconds after another does.
`tests/network/fake_room_relay.h` stands in for it in the unit tests; the bench runs the real one:

```
Nothing leads to player 2: the server is asked for the hosted relay
P2P player 2: a room on the hosted relay at 198.51.100.20:8793
P2P player 2: hosted relay, 198.51.100.20:8793 (118 ms), found after 3420 ms
P2P player 2: leaving the room on the hosted relay, there is a better way
```

When no way is left the game has little time: the engine closes a connection once 256 of its reliable
bunches wait to be confirmed, and a guest's game sends one a frame, so at 120 frames per second a dead
line ended the match after two seconds. `Connection::Hold` (`core/net/unreal_connection.h`) slows the
guest's game down once half of them are gone, until the line is back and what was lost has been sent again
and confirmed. That lasts for as long as the engine waits for a silent host, about fifteen seconds:

```
P2P game connection with 100.64.0.1:3658 vport 7777 (socket 16): the host is silent, the game is slowed down so as not to give up
P2P game connection with 100.64.0.1:3658 vport 7777 (socket 16): the host is back, the game runs at full speed again
```

The router is asked to forward the P2P port while the game runs (`net_upnp.cpp`: PCP, NAT-PMP, then UPnP).
A provider that shares one public address among several homes leaves each of them only some of the
ports, and its router refuses 3658: the port a STUN server sees and those next to it are asked for then.
The forwarding has an end, is renewed before it, and is taken back when the game is closed. The bench
never asks the real router. On a real network the log says:

```
UPNP: the router forwards UDP port 23043 to 3661
UPNP: removed UDP port mapping 23043
```

`tests/network/test_p2p_links.cpp` tries this over the simulated internet in a time of its own: every
pair of routers, ways that die, routers that change ports, eight players at once, in a few seconds.

## Reading how a game connection ended

Each game connection (Unreal's, P2P port 7777) writes to the log when it ends, on both PCs:

```
P2P game connection with 100.64.0.2:3658 vport 7777 (socket 16) ended, close packet seen: closed by the
peer's game 2310 ms after it opened, 0 ms ago; opened by us ...; last control message sent Join (9), ...
  before it, -2400 ms: joined room 2
  before it, -30 ms: room 2: destroyed, member 0 '', cause 5
  datagram -35 ms received 9 bytes CLOSE [...]
```

`closed by this player's game` / `closed by the peer's game` is read from the packet that closes the
connection; `not closed by either side` means that one side went silent. The game opens the
connection twice in every join and closes the first one itself within a few hundred milliseconds
(or about 4.5 seconds, when its main thread is busy): that one is no failure. The guest's log also
has one `Join report` line per join, which is what the server counts (`joinReportStats` of the
Worker's `Status` entrypoint, table `join_report`).

The headset presentations can be tested without one: `SHADPS4_DBG_INVITE_BANNER=1` shows the
friend picker in place of the invitation dialog's window, `SHADPS4_DBG_MSG_BANNER=1` shows the
game's message dialogs as the banner's panel in place of their window (`2`: with the names of the
headset's buttons); both are drawn on the PC window as well. The question a host gets when the window is
closed is always that panel: the window names Enter and Esc, the headset its own buttons. Scripted pad input drives them: `up` / `down` (or `ly=`) move the picker's
highlight, `cross` checks a friend or, on the last row, sends, `circle` closes; on a message
`cross` is the first choice and `circle` the other. With `SHADPS4_DBG_INVITE_AUTO` the picker
checks the friends named in `SHADPS4_DBG_INVITE_TO` (several, separated by commas; else the first
one) and sends 1.5 s later. Scripted `cross` / `circle` also answer the window's message dialog,
without the switch. `SHADPS4_DBG_INVITE_DUMP=<folder>` writes the headset's picture of the
banner, the picker (at each change) and the message panel as PNG files there.
