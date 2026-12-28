# Self-hosting a server

One program does everything online play needs: accounts, friends, invitations and lobbies, player
progress, avatars. It is the one the community server runs on Cloudflare (`server/cloudflare/`), started by
`selfhost/serve.mjs` on a machine of your own with [workerd](https://github.com/cloudflare/workerd), the
open-source program that Cloudflare runs such code with.

- **One TCP port, 31313 unless you choose another. No UDP port.**
- One CPU core and 512 MB of memory are enough for a group of friends.
- Matches run between the players' PCs. The server only introduces them.
- Everybody who plays on it needs the same launcher version, 0.9.0 or later.

Copy `server/cloudflare/` to the machine, with `git clone` or any other way, and pick one of the two set-ups.
A server from before launcher 0.9.0 (shadNet, `backend.py` and `relay.py`, five ports) is replaced by this
one: see [Moving from an older server](#moving-from-an-older-server).

## With Docker, on Linux

```
cd server/cloudflare/selfhost
docker compose up -d --build
docker compose ps          # "healthy" after half a minute
docker compose logs -f
```

Docker Compose 2.24 or later (`docker compose version`), as root or with `sudo`.

It starts again by itself after a crash or a reboot. The data is in the Docker volume `fzh_data`.

- Settings: copy `server.env.example` to `server.env`, change what you need, run `docker compose up -d` again.
- Another port for the players: `PUBLIC_PORT=40001 docker compose up -d`, or a line `PUBLIC_PORT=40001` in a
  file named `.env` next to `docker-compose.yml`.
- A newer version: replace `server/cloudflare/`, then `docker compose up -d --build`.
- Docker publishes the port past `ufw`: the provider's network firewall is the real gate.

Docker Desktop on Windows or macOS is not for this: it hides the players' addresses, so all of them look like
one and share its limits. Use the set-up below there.

## Without Docker, on Linux or Windows

Needs [Node.js](https://nodejs.org) 22.13 or later, and on Linux glibc 2.35 or later (Debian 12, Ubuntu 22.04).

```
cd server/cloudflare
npm ci --omit=dev
node selfhost/serve.mjs
```

It runs until Ctrl+C and starts the server again if that stops. Settings go in `selfhost/server.env`
(`server.env.example` explains them), the data is in `selfhost/data/` unless `DATA_DIR` says otherwise. On
Windows allow `workerd.exe` when the firewall asks.

To have Linux run it, put the folder in `/opt/fzh/server/cloudflare`, make a user `fzh` who owns it, and use
the unit that comes with it:

```
sudo useradd --system --create-home fzh
sudo chown -R fzh:fzh /opt/fzh
sudo cp selfhost/fzh-server.service /etc/systemd/system/
sudo systemctl enable --now fzh-server
journalctl -u fzh-server -f
```

The data is then readable by `fzh` alone: run the commands of this guide that touch it with `sudo`.

## Network

Open the TCP port inbound: in the provider's network firewall, or on your router towards the machine. Check
from outside with a browser: `http://<your address>:31313/status` answers `{"ok":true,...}`.

Players turn on "Use a private server" in the launcher's Advanced screen and enter the address: `play.example.org`,
or `play.example.org:40001` when the port is not 31313. A server on a Cloudflare account of your own
([releasing.md](releasing.md#the-community-server) has the commands), or behind a proxy on port 80, is
`ws://play.example.org`.

Behind a reverse proxy the server sees the proxy's address instead of the players'. Name the header that holds
theirs in `PROXY_HEADER`, and the proxy must pass WebSocket connections on `/shadnet` through. The header counts
only from a proxy on 127.0.0.1 or ::1, or on an address in `TRUSTED_PROXIES`. With Docker the proxy's address is
the one of the network's gateway, which this command tells:

```
docker network inspect fzh_default --format '{{(index .IPAM.Config 0).Gateway}}'
```

When the log says that the header "does not count", all players still look like one. There is no HTTPS: launcher
and game speak plain HTTP and WebSocket.

With Docker the server is reached over IPv4 only: give its name an A record and no AAAA record.

## Moving from an older server

Accounts, passwords, friends, progress, purchases and avatars move; players keep their recovery codes. Play
grants and open sessions do not.

1. Stop the old server, so that nothing changes meanwhile: `docker compose -p fzh down` with Docker,
   `kill $(cat $FZH_ROOT/run/*.pid)` without. Keep a copy of its data folder: `/srv/fzh` with Docker,
   `$FZH_ROOT/data` without.
2. Start the new one as above. On port 31313 players keep the address they have; so they do if the new port is
   the old server's first one, for an address with five ports. The ports and relays after it no longer count.
3. Send it the old data at once, before anybody registers.

   With Docker:

   ```
   sudo docker compose cp /srv/fzh/shadnet/db server:/tmp/old-db
   sudo docker compose cp /srv/fzh/backend server:/tmp/old-backend
   sudo docker compose exec -u root server node tools/import.mjs --url http://127.0.0.1:31313 \
     --key-file /data/operator-key.txt --db /tmp/old-db/shadnet.db --backend /tmp/old-backend
   ```

   Without:

   ```
   node tools/import.mjs --url http://127.0.0.1:31313 --key-file selfhost/data/operator-key.txt \
     --db <old data>/shadnet/db/shadnet.db --backend <old data>/backend
   ```

   It says how many rows it added. Sending them again adds nothing twice, and `--dry-run` only counts. When
   somebody has registered on the new server first and took an old account's number or name, it sends nothing
   and says so: delete the new server's data (`docker compose down -v`, or the `data` folder) and start it again.
4. Close the ports the old server used (UDP 31314 and 31316, TCP 31315 and 1338) and tell your players to
   update their launcher.

## Accounts

- Players create their account in the launcher: they choose an Online ID and get a recovery code, nothing
  else. The launcher turns the code into the account's password; the server never sees the code, so a lost one
  cannot be recovered and a leaked one cannot be revoked.
- Before each game start the launcher gets a one-time code and hands it back to the server. Only then does the
  game sign in for that account, and only from that player's address, for `SESSION_HOURS`.
- Limits count per address. Players behind one public address (a household, a provider that shares addresses)
  share those for registering: three accounts a day unless `REGISTER_PER_DAY` says otherwise.
- With `REGISTRATION=closed` nobody registers, and who has an account plays on.
- Every account owns the paid content the game files can load, as PSN entitlements.

## When players cannot reach each other

Each player's emulator looks for a direct way to the others. Two whose routers do not allow one go through a
third player who can reach both. When nobody can, a server with a key for it opens a room for the two on
PurrNet's hosted relay ([PurrRelay](https://github.com/PurrNet/PurrRelay)), which is free for registered projects
under fair use. Without the key, two players with NAT Type 3 cannot play together while nobody else is online.

It needs the project's **public** key, the one that starts with `pk_pub_`: `HOSTED_RELAY_KEY` in `server.env`, on
Cloudflare `npx wrangler secret put HOSTED_RELAY_KEY`. The private key is not used. `HOSTED_RELAY_URL` names
another PurrBalancer than PurrNet's, for instance your own.

Rooms are opened only for players of one game room whose emulators found no other way, and left soon after
there is a better one. In an hour there are at most 600, 60 for a player and 20 for the same two. What goes
through is encrypted between the two players. With the operator flag `hostedRelay` off no more are opened;
those in use go on until their players part.

## Backups

```
docker compose exec server node selfhost/backup.mjs /data/backup.sqlite    # with Docker
docker compose cp server:/data/backup.sqlite .
docker compose exec server rm /data/backup.sqlite

node selfhost/backup.mjs backup.sqlite                                     # without
```

One file with everything, made while the server runs. It holds password hashes and tokens: keep it private.

To go back to it, on this machine or on another where the server is installed:

```
docker compose stop                                                        # with Docker
docker compose cp backup.sqlite server:/data/backup.sqlite
docker compose run --rm -u root server node selfhost/restore.mjs /data/backup.sqlite
docker compose up -d

node selfhost/restore.mjs backup.sqlite                                    # without, the server stopped
```

What was there before is kept in the data folder as `before-<time>`, until you delete it. Node.js may warn that
SQLite is an experimental feature: that is expected.

workerd's authors may change how it keeps data in a later version. The version used here is fixed in
`package-lock.json`: make a backup before you change it.

## Operator flags

The server keeps a few settings that its operator changes while it runs, with the operator's key as bearer
(`operator-key.txt`; on Cloudflare the secret `IMPORT_KEY`): `GET /admin/v1/flags` answers all of them,
`PUT /admin/v1/flags` with a JSON object of the ones to change answers all of them again, and the change applies
from the next request on.

| Flag | Value | What it does |
| --- | --- | --- |
| `doubleXp` | `true` or `false` (`false`) | Every player owns the game's double-XP entitlement `FWXP01`; the game doubles XP and shows it. |
| `doubleCoins` | `true` or `false` (`false`) | The server doubles the Coins players gain; the game shows the normal amount. |
| `privateRewards` | `0` to `1` (`1`) | Share of the XP and Coins of a private match that players keep: `0.5` halves them, `0` takes them away. Matches in a public session, as solo training is, keep all of it. |
| `hostedRelay` | `true` or `false` (`true`) | Whether rooms are opened on the hosted relay, on a server that has a key for it. |
| `minVersion` | `"x.y.z"` or `""` (`""`) | The oldest launcher that may sign in, and so the oldest game: a launcher starts the game with its own version. Anyone below it is told to update; a launcher that is connected is told at once, a match in progress goes on. Launchers up to 0.8.0 send no version and are below any minimum. Raise it only when the version it asks for can be downloaded. |

`privateRewards` applies to the results a host posts while it belongs to a private match session
(the game's NP session of type `owner-bind`; its squad session is always private and does not
count). The game posts such results only with the launcher's mod pak, which turns on its
`bEnableStatsInAllModes`. Fractions are rounded down, and `doubleCoins` doubles what the rate
leaves.

## Accounts off the leaderboard

An account that was given its experience and coins can be kept off the game's leaderboard, so that it shows real
play only. With the operator's key as bearer: `PUT /admin/v1/accounts/<Online ID>/leaderboard` with
`{"hidden": true}`. Those below move up, nobody else sees the account there, and it goes on seeing its own numbers
with rank 0. A game that is running reads the leaderboard again only after a restart.

`{"hidden": false}` lets it back on and drops the scores it had: set the profile right first
(`PUT /admin/v1/accounts/<Online ID>/player`). The account comes back with the totals of its record at the next
lobby. `GET /admin/v1/accounts/<Online ID>` tells whether an account is hidden.

The flag is the column `leaderboard_hidden` of the table `account`. On Cloudflare it can be set in the dashboard
too (Durable Objects, `Hub`, Data Studio), and applies at once:

```sql
UPDATE account SET leaderboard_hidden=1 WHERE username='<Online ID>' COLLATE NOCASE;
```

To let an account back on from there, remove its scores as well:

```sql
DELETE FROM score WHERE user_id=(SELECT user_id FROM account WHERE username='<Online ID>' COLLATE NOCASE);
UPDATE account SET leaderboard_hidden=0 WHERE username='<Online ID>' COLLATE NOCASE;
```

## What the leaderboard shows

The seven boards of the game show the totals of each player's record, whatever number a game sends: at the end of a
match the host sends the totals of everybody in it under its own name. They follow the record when the results of
a match arrive, and at the player's next lobby.

Boards written before servers did this may hold somebody else's totals. They are set right by themselves as people
play. To do it at once, run `server/cloudflare/tools/leaderboard-check.sql` in the dashboard's Data Studio: it
changes nothing and lists each row that is off, with what it says now and what it would say. Then
`leaderboard-fix.sql` makes those changes. While the server is awake it goes on showing a board it has in memory
until that board changes or the server has slept, which takes some seconds of silence.

## A player's earlier profile

A game that signs in but cannot read its player's profile (loadouts, looks, options; not experience and coins) goes
on with a new player's and saves it. The server does not store a new player's profile over a real one until the
player's next login, when the game reads the real one again. If that login saves a new player's again, or if any
save loses much of the profile, it is stored and the earlier profile is kept, one for each player. It stays for at least
30 days if it holds more than the one that replaced it.

To put it back, with the player's game closed, run this in the dashboard's Data Studio (Durable Objects, `Hub`).
Nothing restarts and no key is needed:

```sql
UPDATE backend_player SET data=json_set(data, '$.userPrefs', k.user_prefs)
FROM backend_prefs_previous AS k
WHERE k.unique_net_id=backend_player.unique_net_id
  AND backend_player.unique_net_id=(SELECT CAST(user_id AS TEXT) FROM account WHERE username='<Online ID>' COLLATE NOCASE);
```

Who has one, and from when:

```sql
SELECT a.username, k.kept_at, length(k.user_prefs) AS kept, length(json_extract(p.data, '$.userPrefs')) AS now
FROM backend_prefs_previous AS k JOIN backend_player AS p USING(unique_net_id)
  LEFT JOIN account AS a ON a.user_id=CAST(k.unique_net_id AS INTEGER);
```

## Shared shader list

The shared shader list (docs/launcher-contract.md, "Shared shader list") is on while `SHADER_LIST_KEY` is set
(`node tools/shader-list-key.mjs` makes a pair; docs/releasing.md, "Shared shader list key"). The launcher
accepts a list only when it is signed with the key the launcher was built with, so a server of your own has one
only for launchers built with its public key (`PUBLIC_KEY` in `launcher/src-tauri/src/sharedlist.rs`). Released
launchers prepare the list they ship, and nothing waits. Without the key every `/shaders/` path answers `404`.
With it, `GET /admin/v1/shaders` counts what is stored, pending and published per game and cache format;
`DELETE /admin/v1/shaders/<game>/<format>/<file>` removes a file and keeps it out; `PUT` and
`DELETE /admin/v1/shaders/bans/<Online ID>` ban and unban an account's files. These take the operator's key.

## Security

- Nothing between players and server is encrypted: launcher and game speak plain HTTP and WebSocket. The
  password travels in clear once at registration and at each sign-in. Someone who can read a player's traffic
  can take over the account. What players send each other in a match is encrypted.
- Stored secrets: salted password hashes and, in clear, each account's token. The request log leaves out
  passwords, codes, tokens and the game's keys, and every body of `/account/` requests.
- `operator-key.txt` opens everything under `/admin/v1/`: import, flags, accounts, shaders. To change it, delete
  the file and start the server again.
- The game sends nothing the server can verify, so the server relies on the launcher's play grant: signing the
  game in as someone else needs that player's password, or sharing a public address with them while their grant
  is active. Still open: the match host reports every player's result, so any player with a session can add
  bounded amounts (at most 100,000 per stat and report) to the stats of a player with an active session whose
  `playerStatsId` they know, which every match partner learns; and anyone may read avatars and the game's
  constant data (catalogue, tuning).
- With `GAME_LOGIN=open` anyone who knows a player's account id (a small number) can sign in as that player and
  change their progress.
- Shared shader list: a file is published only when two accounts sent the same bytes, so one account cannot
  publish alone; two that agree can. The emulator checks every key and rebuilds the shaders from the player's own
  game files, and the launcher checks the list's signature.
