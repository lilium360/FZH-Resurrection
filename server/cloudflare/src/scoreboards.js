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
