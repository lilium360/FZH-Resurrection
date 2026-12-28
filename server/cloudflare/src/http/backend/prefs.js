import { nowIso } from "./store.js";

// The game's profile (userPrefs): the base64 of its saved properties, where it leaves out those that
// are as a new player's. When the game signs in but cannot read the profile, it goes on with a new
// player's and saves that over the real one. So a save that loses much of what is stored is looked at
// twice; any other one costs no row more.

export const Loss = Object.freeze({ None: 0, Some: 1, All: 2 });

const MUCH_SMALLER = 0.75;
const KEEP_OLDER_MS = 30 * 86400 * 1000;
const REFUSED_LATELY = 7 * 86400;

function propertiesOf(prefs) {
    try {
        return atob(prefs);
    } catch {
        return "";
    }
}

// All: what is left is a new player's, which has no loadouts. The game never takes them away.
export function lossOf(stored, sent) {
    if (typeof stored !== "string" || sent.length >= stored.length) return Loss.None;
    const [before, after] = [propertiesOf(stored), propertiesOf(sent)];
    const lost = (name) => before.includes(`${name}\0`) && !after.includes(`${name}\0`);
    if (sent === "" || lost("CustomLoadouts")) return Loss.All;
    return lost("bHasCompletedTutorial") || sent.length < stored.length * MUCH_SMALLER ? Loss.Some : Loss.None;
}

// Whether `sent` is to be stored in place of the player's profile, which is kept aside if so.
//
// A new player's profile is refused, and with it what the same login saves after it: at the next
// login the game reads the real one. If that login sends a new player's again, the game cannot read
// what is stored, and refusing would leave the player unable to save for good: it is stored.
export function takesPrefs(backend, player, sent) {
    const loss = lossOf(player.userPrefs, sent);
    if (loss === Loss.None) return true;
    const login = backend.login(player.objectId);
    const kept = backend.previousPrefs(player.uniqueNetId);
    const refusedAt = kept?.refusedLogin ?? null;
    if (refusedAt !== null && refusedAt === login) return false;
    const refuse = loss === Loss.All && (refusedAt === null || login - refusedAt > REFUSED_LATELY);
    // What was kept before stays if it holds more than what is replaced now: the player may not have
    // asked for it yet.
    const older = kept !== null && lossOf(kept.prefs, player.userPrefs) !== Loss.None && Date.now() - Date.parse(kept.keptAt) < KEEP_OLDER_MS;
    if (refuse || !older) {
        const copy = older ? kept : { prefs: player.userPrefs, keptAt: nowIso() };
        backend.keepPrefs(player.uniqueNetId, { ...copy, refusedLogin: refuse ? login : refusedAt });
    }
    console.warn(`profile of ${player.objectId}: ${sent.length} bytes over ${player.userPrefs.length}, ${refuse ? "refused" : "stored, the earlier one is kept"}`);
    return !refuse;
}
