#!/usr/bin/env python3
"""Runs entitlements.sql on shadNet's database once shadNet has created its tables: every
account, existing or created later, owns the paid content the game files can load.

  python3 apply_entitlements.py <shadnet db/shadnet.db> [entitlements.sql]

Safe to run at every start and while shadNet runs.
"""
import os, sqlite3, sys, time

WAIT_SECONDS = 60


def main(argv):
    if not argv or len(argv) > 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    db_path = argv[0]
    sql_path = argv[1] if len(argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "entitlements.sql")
    with open(sql_path, encoding="utf-8") as f:
        script = f.read()
    deadline = time.monotonic() + WAIT_SECONDS
    while True:
        if os.path.isfile(db_path) and os.path.getsize(db_path) > 0:
            db = sqlite3.connect(db_path, timeout=10)
            try:
                if db.execute("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'entitlement'").fetchone() \
                        and db.execute("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'account'").fetchone():
                    db.executescript(script)
                    owned = db.execute("SELECT COUNT(DISTINCT user_id) FROM entitlement WHERE granted_by = 'fzh'").fetchone()[0]
                    print("entitlements.sql applied: %d accounts own the paid content." % owned)
                    return 0
            finally:
                db.close()
        if time.monotonic() > deadline:
            print("entitlements.sql not applied: %s has no shadNet tables after %d s." % (db_path, WAIT_SECONDS),
                  file=sys.stderr)
            return 1
        time.sleep(1)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
