// The scoreboards.cfg we run (shadnet/server/scoreboards.cfg), converted. Each entry sets the
// listed boards of a communication id. shadNet writes these into score_table at start, so they
// override whatever a board was created with.
export const UpdateMode = Object.freeze({ Normal: 0, Force: 1 });
export const SortMode = Object.freeze({ Descending: 0, Ascending: 1 });

export const scoreboardsConfig = [
    // Sonic Mania
    {
        comId: "NPWR12997_00",
        boardIds: [1, 6],
        rankLimit: 100,
        updateMode: UpdateMode.Normal,
        sortMode: SortMode.Ascending,
        uploadNumLimit: 10,
        uploadSizeLimit: 6000000,
    },
    // Gravity Rush Remastered
    {
        comId: "NPWR07915_00",
        boardIds: [1, 3, 4, 5, 7, 9, 11, 12, 15, 16, 17, 18, 20, 23, 24, 25],
        rankLimit: 100,
        updateMode: UpdateMode.Normal,
        sortMode: SortMode.Ascending,
        uploadNumLimit: 10,
        uploadSizeLimit: 6000000,
    },
];

// ScoreBoardConfig defaults, for boards created on first access.
export const DEFAULT_BOARD = Object.freeze({
    rankLimit: 100,
    updateMode: UpdateMode.Normal,
    sortMode: SortMode.Descending,
    uploadNumLimit: 10,
    uploadSizeLimit: 6000000,
});

// The game's own boards, by board id ([LeaderboardsPS4] of its settings), and what each shows of a
// player's record: what the game itself adds up for them (0x38C1F80 of the 1.83, with the names of
// its DefaultPlayerStats.ini). tools/leaderboard-check.sql and -fix.sql say the same in SQL.
export const GAME_COM_ID = "NPWR14216_00";

const wins = (stat) => stat("MatchWin") + stat("PVECoopWin") + stat("PVESoloWin");
const GAME_BOARDS = [
    (stat) => stat("Kill"),
    wins,
    (stat) => stat("XP"),
    (stat) => stat("Death"),
    (stat) => stat("MatchComplete") + stat("PVEMatchComplete") - wins(stat),
    (stat) => stat("Assist"),
    (stat) => stat("Revive"),
];
export const GAME_BOARD_IDS = Object.freeze(GAME_BOARDS.map((_, id) => id));

export const isGameBoard = (comId, boardId) => comId === GAME_COM_ID && boardId < GAME_BOARDS.length;

export function gameTotal(record, boardId) {
    const total = GAME_BOARDS[boardId]((name) => (Number.isFinite(record[name]) ? Math.trunc(record[name]) : 0));
    return BigInt(Math.min(Math.max(total, 0), Number.MAX_SAFE_INTEGER));
}

// The configured settings of a board, or null. A later entry wins, as later lines do in shadNet.
export function configuredBoard(comId, boardId, config = scoreboardsConfig) {
    let found = null;
    for (const e of config) {
        if (e.comId === comId && e.boardIds.includes(boardId)) {
            const { rankLimit, updateMode, sortMode, uploadNumLimit, uploadSizeLimit } = e;
            found = { rankLimit, updateMode, sortMode, uploadNumLimit, uploadSizeLimit };
        }
    }
    return found;
}
