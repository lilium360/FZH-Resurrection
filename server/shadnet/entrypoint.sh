#!/bin/sh
# shadNet works in the folder of its executable, so it runs from /data to keep its
# configuration, database and logs in the volume.
set -e
cd /data
cp -f /opt/shadnet/shadnet /data/shadnet
for f in worlds.cfg scoreboards.cfg clientversions.cfg; do
    [ -f "$f" ] || cp "/opt/shadnet/defaults/$f" "$f"
done
# Without shadnet.cfg shadNet would start with registration open to anyone.
if [ ! -f shadnet.cfg ]; then
    echo "/data/shadnet.cfg is missing: run server/docker/install.sh first." >&2
    exit 1
fi
# entitlements.sql (paid content for every account) needs the tables shadNet creates on its first
# start, so it runs beside shadNet; it is safe to run while shadNet runs.
(
    for _ in $(seq 1 60); do
        if [ -s db/shadnet.db ] && [ "$(sqlite3 db/shadnet.db "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name IN ('account', 'entitlement')" 2>/dev/null)" = 2 ]; then
            sqlite3 -cmd ".timeout 10000" db/shadnet.db < /opt/shadnet/entitlements.sql \
                && echo "entitlements.sql applied." && exit 0
            break
        fi
        sleep 1
    done
    echo "entitlements.sql not applied." >&2
) &
exec /data/shadnet "$@"
