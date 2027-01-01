<p align="center">
  <img src="docs/images/fzh-banner.jpg" alt="FZH Resurrection">
</p>

<p align="center">
  <a href="https://discord.gg/uuPp7hKHTm"><img src="https://img.shields.io/badge/Join%20the%20Discord-FZH%3A%20Resurrection-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Join the Discord"></a>
  <br>Setup help, find players, release news
</p>

# FZH Resurrection

**Firewall Zero Hour (PS4, CUSA11182 v1.83) running on a PC VR headset, with online multiplayer
on a community server or one you host yourself.**

The emulator is a modified [shadPS4](https://github.com/shadps4-emu/shadPS4), built from the
[Farpoint PC VR fork](https://github.com/evertec82/Farpoint), that renders to the headset through
OpenXR. A Windows launcher handles game setup, accounts, friends and updates. The community server
runs on Cloudflare's free plan; anyone can host a private server on a PC or Linux machine with
Docker or Node.js.

> **No game files are included.** Each player needs their own legally obtained dump of the game.
> This project is not affiliated with or endorsed by First Contact Entertainment or Sony
> Interactive Entertainment. Firewall Zero Hour, PlayStation and PlayStation VR are trademarks of
> their respective owners, named only to identify the game this software runs. All other
> trademarks and copyrights belong to their respective owners.

<p align="center">
  <a href="#how-you-can-help">How you can help</a> ·
  <a href="#status">Status</a> ·
  <a href="#what-you-need">What you need</a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#how-to-play">How to play</a> ·
  <a href="#online">Online</a> ·
  <a href="#classic-controls">Classic controls</a> ·
  <a href="#hosting-a-server">Hosting a server</a> ·
  <a href="#building-from-source">Building from source</a> ·
  <a href="#repository-layout">Repository layout</a> ·
  <a href="#credits-and-licence">Credits</a>
</p>

## How you can help

When two players cannot connect directly, their traffic goes through another player who can reach both of them. Every player's emulator serves as a relay from its P2P port while in a match, and the server keeps the list of available relays. When no direct connection works and no other player online can carry their traffic, a server whose operator set a relay key opens a hosted relay for them. The community server has one.

The most useful thing you can do is play with an open NAT. The launcher's Advanced screen shows your NAT type in PlayStation wording: Type 1 (open) or Type 2 (moderate) means other players can reach you and your connection can carry traffic for those who cannot connect directly; Type 3 (strict) means you depend on another reachable player or on the hosted relay. The emulator asks your router to forward UDP port 3658 (PCP, NAT-PMP, UPnP) while the game runs; forwarding by hand is only needed when the router refuses. Under the NAT type the launcher shows whether this PC is good for hosting a lobby (Type 1 and 2) or hosting goes through a relay (Type 3).

For setup help and finding players, join the [Discord server](https://discord.gg/uuPp7hKHTm). For bug reports and suggestions, use [Issues](https://github.com/lilium360/FZH-Resurrection/issues) or [Discussions](https://github.com/lilium360/FZH-Resurrection/discussions).

## Status

This is an early release. Only the European release (CUSA11182) with update 1.83 is supported.
The launcher rejects the USA release (CUSA09831) and other update versions.

## What you need

- Your own, legally obtained dump of Firewall Zero Hour: the base game (CUSA11182) and update
  1.83, as PKG files or an extracted folder. When installing from PKG files the launcher extracts
  the game, which takes about 60.1 GB of disk space.
- A PC VR headset with an OpenXR runtime. The game is played with the headset's controllers.
- 64-bit Windows.

## Quick start

1. Download the installer from
   [Releases](https://github.com/lilium360/FZH-Resurrection/releases) and run it. No
   administrator rights are needed.
2. The setup assistant asks for your game folder. If you have PKG files, the launcher extracts
   them (about 60.1 GB). Your dump is never modified: the launcher keeps its own files in its
   data folder.
3. Create your account: choose a user name (Online ID) and save the recovery code the launcher
   shows. The code is shown once and cannot be recovered.
4. Play. On the first launch Windows may ask whether the emulator can use networks: choose Allow,
   at least for private networks, so other players can connect to you directly.

The launcher checks for updates when it starts and from About > Check for updates, and installs
them itself. All players on a server must use the same version: when the server requires a newer
one, the launcher downloads it and PLAY stays off until the player restarts to install. Before
the first match the launcher prepares shaders on your PC from your game files; it takes a few
minutes the first time and after some launcher updates, uses about 2 GB on disk and needs 3 GB of
free space. PLAY waits until it finishes. Registered players also contribute and receive a shared
list of entries found by others (shader identifiers and pipeline settings only, no game code or
personal data).

## How to play

The game uses your headset's controllers and shows their buttons, not PlayStation ones. There are
two ways to play: the full VR controls, described here and on by default, and the
[classic controls](#classic-controls). The Controllers screen shows what each button does.

**Weapons and equipment.** Take weapons and equipment from your body: the rifle is at your chest,
the pistol at your hip, equipment at the two sides of your chest, and magazines and shells at
your free hand's hip. Reload by hand: drop the magazine with B (Y if left-handed) or pull it out,
grab a new one, push it in, and work the charging handle, slide or pump. Small signs beside the gun guide you through the first
five reloads of each kind. The tutorial uses written signs in place of voices.

**Actions.** Squeeze nearby doors, access points, laptops, teammates and objects with the free
hand's grip and keep holding where the game asks. The A button does no action in a match.

**Invitations.** Hold A for half a second to open the last unanswered invitation. A accepts and
B declines. With the gun in the left hand, invitations use X and Y instead. The Menu button
opens only the game's pause menu.

**Settings.** On the Controllers screen you choose the gun hand, the walking stick, the walk
direction and the rifle calibration. The Mods screen has the "Full VR controls" switch and, with
it on, "Hands and equipment only", which hides your body from your own view: hands, weapons and
equipment stay visible and other players still see all of you.

Every gun except the revolvers can be racked at any time: pull the charging handle, slide or
pump and the round in the chamber goes back to your reserve. The revolver's cylinder opens with
the magazine button and one round fills it.

## Online

- **Accounts.** You choose a user name (Online ID) and nothing else: no email, no password. The
  launcher shows a recovery code once. That code is the only way to sign in on another PC or after
  reinstalling. It cannot be shown again, reset or changed, and the server never sees it.
- **Friends.** Add friends and accept or decline requests in the launcher, by Online ID.
- **Matches.** Public matchmaking and private lobbies run on the server. Friends are invited from
  inside the headset: the + button in the main menu adds them to your squad, INVITE in the lobby
  invites them to that lobby, and the squad follows its leader into matches.
- **Connections.** Matches run directly between players. When players cannot reach each other,
  their traffic goes through another player who can reach both of them, or through a hosted
  relay when no player can carry their traffic, if the server has a relay key.
- **Stability.** A brief drop of the connection to the server (up to 45 seconds) no longer removes
  players from a lobby or match. Matches end when the host leaves.

Accounts belong to the server they were created on. To play on a different server, turn on
"Use a private server" in the launcher's Advanced screen and enter the address.

## Classic controls

With the classic controls both hands stay on the gun and a button reloads, as in the original game.
Turn off "Full VR controls" on the launcher's Mods screen and save: it applies the next time the
game starts. The gun is in the right hand.

| Action | Button |
| --- | --- |
| Fire | Right trigger |
| Reload | B |
| Interact | A |
| Primary, secondary equipment | Left grip, left trigger |
| Switch weapon | Y |
| Crouch | X |
| Wrist tablet | Right grip |
| Weapon attachments | Right grip held + right stick |
| Sprint, melee | Left stick click, right stick click |
| Open an invitation | A held for half a second, with nothing to use in front of you |

Every button can be changed on the Controllers screen, where "Restore defaults" brings these back.

## Hosting a server

A private server is one program: accounts, friends, lobbies, player progress and avatars on one
TCP port. Anyone can run one, with Docker or with Node.js 22.13 or later. One CPU core and 512 MB
of memory are enough for a group of friends.
See [docs/self-hosting.md](docs/self-hosting.md).

## Building from source

Requirements and instructions are in [docs/building.md](docs/building.md) and
[emulator/README.md](emulator/README.md). In short: Visual Studio 2022 or later with the C++
tools, LLVM 19 or later, Node.js 20 or later and Rust.

```
git clone --recurse-submodules https://github.com/lilium360/FZH-Resurrection
cd FZH-Resurrection
powershell -ExecutionPolicy Bypass -File emulator\build.ps1 -LlvmDir C:\path\to\LLVM
cd launcher
npm ci
npm run tauri build -- --config "{\"bundle\":{\"createUpdaterArtifacts\":false}}"
```

The installer ends up in `launcher/src-tauri/target/release/bundle/nsis/`. A build without
`FZH_DEFAULT_SERVER` defaults to `127.0.0.1`;
[docs/building.md](docs/building.md) explains how to set a different server, and
[docs/testing.md](docs/testing.md) how to run one locally. The update signature and key are
described in [docs/releasing.md](docs/releasing.md).

## Repository layout

| Folder | Contents |
|---|---|
| `emulator/` | Modified shadPS4: OpenXR rendering, the shadNet network stack, peer-to-peer play with relay fallback, the in-headset invitation banner |
| `launcher/` | Windows launcher (Tauri 2, TypeScript and Rust): game installation and setup, settings, accounts, friends, updates |
| `server/` | Server (Cloudflare Worker and Durable Object, or standalone with Docker or Node.js) |
| `patches/` | Emulator patches for the game executable (update 1.83) |
| `tools/` | Test scripts, scripted inputs, mod file reference implementation |
| `docs/` | [Building](docs/building.md), [self-hosting](docs/self-hosting.md), [testing](docs/testing.md), [releasing](docs/releasing.md), [launcher contract](docs/launcher-contract.md) |

## Credits and licence

The emulator is based on [shadPS4](https://github.com/shadps4-emu/shadPS4), through the
[Farpoint PC VR fork](https://github.com/evertec82/Farpoint) (itself derived from AstroQuest and
shadps4-arm64). Online play uses [shadNet](https://github.com/shadps4-emu/shadNet)'s protocol; the server is a
port of shadNet to Cloudflare Workers (GPL).

When no other way works, two players connect through a hosted relay on [PurrNet](https://purrnet.dev)'s
[PurrRelay](https://github.com/PurrNet/PurrRelay) (MIT). The emulator speaks the relay protocol of
[LiteNetLib](https://github.com/RevenantX/LiteNetLib) (MIT); neither project's code is in this repository.

FZH Resurrection is licensed under the GNU General Public License, version 2 or (at your option)
any later version ([LICENSE](LICENSE)). Components and their licences are listed in
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
