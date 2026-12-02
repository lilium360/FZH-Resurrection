// backend.py's settings, from the Worker's vars. The registration key is not needed: accounts
// are created in the Hub itself.

const int = (text, fallback) => {
    const n = Number.parseInt(text ?? "", 10);
    return Number.isFinite(n) ? n : fallback;
};

export const normalizedName = (name) => name.toLowerCase().replaceAll("_", "").replaceAll("-", "");

export function backendConfig(env) {
    const hours = Number.parseFloat(env.SESSION_HOURS ?? "");
    return {
        gameLogin: env.GAME_LOGIN === "open" ? "open" : "grant",
        sessionSeconds: Math.trunc((Number.isFinite(hours) ? hours : 12) * 3600),
        registration: env.REGISTRATION !== "closed",
        registerPerDay: int(env.REGISTER_PER_DAY, 3),
        registerCooldown: int(env.REGISTER_COOLDOWN, 60),
        registerGlobalPerHour: int(env.REGISTER_GLOBAL_PER_HOUR, 30),
        reserved: new Set(
            (env.RESERVED_NAMES ?? "")
                .split(",")
                .map((n) => n.trim())
                .filter((n) => n !== "")
                .map(normalizedName),
        ),
        relayList: env.RELAY_LIST ?? "",
        requestLogEntries: int(env.REQUEST_LOG_ENTRIES, 1000),
    };
}
