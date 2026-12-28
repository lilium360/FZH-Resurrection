-- Sets the rows of the game's leaderboard to what the player's record says. Run leaderboard-check.sql
-- first: it lists what this changes. Rows are neither added nor removed, and an account that is kept
-- off the leaderboard stays off it.
WITH record AS (
  SELECT s.user_id, s.board_id, s.score,
         MAX(0, CASE s.board_id
           WHEN 0 THEN CAST(COALESCE(json_extract(p.data,'$.Kill'),0) AS INTEGER)
           WHEN 1 THEN CAST(COALESCE(json_extract(p.data,'$.MatchWin'),0) AS INTEGER) + CAST(COALESCE(json_extract(p.data,'$.PVECoopWin'),0) AS INTEGER) + CAST(COALESCE(json_extract(p.data,'$.PVESoloWin'),0) AS INTEGER)
           WHEN 2 THEN CAST(COALESCE(json_extract(p.data,'$.XP'),0) AS INTEGER)
           WHEN 3 THEN CAST(COALESCE(json_extract(p.data,'$.Death'),0) AS INTEGER)
           WHEN 4 THEN CAST(COALESCE(json_extract(p.data,'$.MatchComplete'),0) AS INTEGER) + CAST(COALESCE(json_extract(p.data,'$.PVEMatchComplete'),0) AS INTEGER)
                       - (CAST(COALESCE(json_extract(p.data,'$.MatchWin'),0) AS INTEGER) + CAST(COALESCE(json_extract(p.data,'$.PVECoopWin'),0) AS INTEGER) + CAST(COALESCE(json_extract(p.data,'$.PVESoloWin'),0) AS INTEGER))
           WHEN 5 THEN CAST(COALESCE(json_extract(p.data,'$.Assist'),0) AS INTEGER)
           WHEN 6 THEN CAST(COALESCE(json_extract(p.data,'$.Revive'),0) AS INTEGER)
         END) AS total
  FROM score s JOIN backend_player p ON p.unique_net_id=CAST(s.user_id AS TEXT)
  WHERE s.communication_id='NPWR14216_00' AND s.board_id BETWEEN 0 AND 6 AND s.character_id=0
)
UPDATE score SET score=record.total
FROM record
WHERE score.communication_id='NPWR14216_00' AND score.character_id=0
  AND score.user_id=record.user_id AND score.board_id=record.board_id AND score.score<>record.total;
