// The worlds.cfg we run (shadnet/server/worlds.cfg), converted. `groups` maps a title id, as the
// client reports it at login, to a shared matching key; a title id not listed is its own key.
// `worlds` declares, in file order, the worlds GetWorldInfoList returns for a key. A key with no
// declared worlds gets the worlds of its live rooms, or world 1.
export const worldsConfig = {
    groups: {
        CUSA00207: "bloodborne",
        CUSA00208: "bloodborne",
        CUSA00299: "bloodborne",
        CUSA00900: "bloodborne",
        CUSA01363: "bloodborne",
        CUSA03014: "bloodborne",
        CUSA03023: "bloodborne",
        CUSA03173: "bloodborne",
        CUSA03179: "bloodborne",
    },
    worlds: [{ group: "bloodborne", worldId: 1, serverId: 1, lobbies: 0, maxLobbyMembers: 0 }],
};

export function matchingKeyFor(titleId, config = worldsConfig) {
    return Object.hasOwn(config.groups, titleId) ? config.groups[titleId] : titleId;
}

export function worldsOf(key, config = worldsConfig) {
    return config.worlds.filter((w) => w.group === key);
}
