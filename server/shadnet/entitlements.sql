-- Paid content of Firewall Zero Hour that the game files can load, owned by every account: the
-- DLC contractors (CONT..), the Operation passes (OP....), the pre-order items and the skin packs
-- once sold on the PS Store. The game matches these six-letter ids; the sixteen-character store
-- ids (CONTNA0000000000) unlock nothing. These are the first 63 of the "entitlements" list of
-- backend/catalogue.json, the ones that unlock the most, one short of a full answer: the game asks for 64 at a time, and
-- shadNet answers its request for a second page with nothing, which the game repeats without end.
-- Run on shadNet's database (apply_entitlements.py, or the Docker entrypoint) at every start: a
-- trigger grants them to accounts created later, the INSERT to the accounts already there.

CREATE TABLE IF NOT EXISTS fzh_paid_content(label TEXT NOT NULL PRIMARY KEY);

INSERT OR IGNORE INTO fzh_paid_content(label) VALUES
    ('CONTNA'), ('CONTJG'), ('CONTNO'), ('CONTRB'), ('CONTLX'), ('CONTKN'), ('CONTPX'), ('CONTBR'),
    ('CONTSW'), ('CONTSL'), ('CONTNV'), ('CONTSH'), ('OPNTFL'), ('OPDKWB'), ('OPHTLD'), ('OPFRST'),
    ('OPSYND'), ('OPCLOD'), ('OPRBCN'), ('OPECHN'), ('OPRGTD'), ('OPXXXX'), ('OPHMLD'), ('FWCT01'),
    ('FWCS01'), ('FWWS01'), ('FWFP01'), ('FWVP01'), ('FWTK01'), ('SKNCSN'), ('SKNWBA'), ('SKNCBE'),
    ('SKNCAM'), ('SKNCCC'), ('SKNCDC'), ('SKNCFR'), ('SKNCGO'), ('SKNCGR'), ('SKNCHO'), ('SKNCLA'),
    ('SKNCLV'), ('SKNCSP'), ('SKNCAC'), ('SKNCMC'), ('SKNCSS'), ('SKNWAC'), ('SKNWMC'), ('SKNWSS'),
    ('SKNWAM'), ('SKNWBE'), ('SKNWCC'), ('SKNWDC'), ('SKNWFR'), ('SKNWGO'), ('SKNWGR'), ('SKNWHO'),
    ('SKNWLA'), ('SKNWLV'), ('SKNWSN'), ('SKNWSP'), ('SKNCBA'), ('SKNWPG'), ('CSPGRA');

DROP TRIGGER IF EXISTS fzh_paid_content;

CREATE TRIGGER fzh_paid_content AFTER INSERT ON account
BEGIN
    INSERT OR IGNORE INTO entitlement (user_id, title_id, label, active_date, granted_by, granted_at)
    SELECT NEW.user_id, '', label, 0, 'fzh', CAST(strftime('%s', 'now') AS INTEGER) FROM fzh_paid_content;
END;

INSERT OR IGNORE INTO entitlement (user_id, title_id, label, active_date, granted_by, granted_at)
SELECT account.user_id, '', paid.label, 0, 'fzh', CAST(strftime('%s', 'now') AS INTEGER)
FROM account, fzh_paid_content AS paid;
