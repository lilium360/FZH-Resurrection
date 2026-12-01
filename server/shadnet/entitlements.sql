-- Paid content of Firewall Zero Hour that the game files can load, owned by every account: the
-- DLC contractors Nash (CONTNA), Jag (CONTJG), Node (CONTNO), Ruby (CONTRB) and Lynx (CONTLX),
-- and the Operation Dark Web pass (OPDKWB), which unlocks Kane and Proxy. The game matches these
-- six-letter ids; the sixteen-character store ids (CONTNA0000000000) unlock nothing.
-- Run on shadNet's database (apply_entitlements.py, or the Docker entrypoint) at every start: a
-- trigger grants them to accounts created later, the INSERT to the accounts already there.

DROP TRIGGER IF EXISTS fzh_paid_content;

CREATE TRIGGER fzh_paid_content AFTER INSERT ON account
BEGIN
    INSERT OR IGNORE INTO entitlement (user_id, title_id, label, active_date, granted_by, granted_at)
    SELECT NEW.user_id, '', label, 0, 'fzh', CAST(strftime('%s', 'now') AS INTEGER)
    FROM (SELECT 'CONTNA' AS label UNION ALL SELECT 'CONTJG' UNION ALL SELECT 'CONTNO'
          UNION ALL SELECT 'CONTRB' UNION ALL SELECT 'CONTLX' UNION ALL SELECT 'OPDKWB');
END;

INSERT OR IGNORE INTO entitlement (user_id, title_id, label, active_date, granted_by, granted_at)
SELECT account.user_id, '', paid.label, 0, 'fzh', CAST(strftime('%s', 'now') AS INTEGER)
FROM account,
     (SELECT 'CONTNA' AS label UNION ALL SELECT 'CONTJG' UNION ALL SELECT 'CONTNO'
      UNION ALL SELECT 'CONTRB' UNION ALL SELECT 'CONTLX' UNION ALL SELECT 'OPDKWB') AS paid;
