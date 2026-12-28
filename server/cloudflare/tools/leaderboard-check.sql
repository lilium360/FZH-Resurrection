-- Dry run of leaderboard-fix.sql: the rows of the game's leaderboard that do not say what the player's
-- record says, and what they would become. It changes nothing. The totals are those of
-- gameTotal (src/scoreboards.js).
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
SELECT a.username AS player,
       CASE r.board_id WHEN 0 THEN 'kills' WHEN 1 THEN 'wins' WHEN 2 THEN 'experience' WHEN 3 THEN 'deaths'
                       WHEN 4 THEN 'losses' WHEN 5 THEN 'assists' ELSE 'revives' END AS board,
       r.score AS now, r.total AS would_be, a.leaderboard_hidden AS hidden
FROM record r LEFT JOIN account a ON a.user_id=r.user_id
WHERE r.score<>r.total
ORDER BY a.username, r.board_id;
