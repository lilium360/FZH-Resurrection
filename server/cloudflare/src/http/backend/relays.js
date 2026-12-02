// GET /status/v1/relays. backend.py probed each relay over UDP once a minute; a Worker cannot send
// UDP, so the list comes from configuration and its online state is unknown (null). A source is
// { reply() } returning the answer, or null when the server publishes no relay list; another
// source (one fed by the relays themselves, say) can take the static one's place.

const MAX_RELAYS = 64;
const MAX_TEXT = 64;

const text = (entry, key) => (typeof entry[key] === "string" ? Array.from(entry[key]).slice(0, MAX_TEXT).join("") : "");

// RelayWatch.read: the entries of a relays.json list that have an address, the rest dropped. A
// list that cannot be read is an empty one, as backend.py's before its first good read.
export function parseRelayList(raw) {
    let entries;
    try {
        entries = JSON.parse(raw);
    } catch {
        return [];
    }
    return (Array.isArray(entries) ? entries : [])
        .filter((e) => e !== null && typeof e === "object" && !Array.isArray(e) && typeof e.address === "string" && e.address !== "")
        .slice(0, MAX_RELAYS)
        .map((e) => ({ address: e.address, region: text(e, "region"), location: text(e, "location"), operator: text(e, "operator") }));
}

export function staticRelaySource(raw) {
    const relays = raw === "" ? null : parseRelayList(raw);
    return {
        reply() {
            if (relays === null) return null;
            return {
                checkedAt: null,
                relays: relays.map((r) => ({ region: r.region, location: r.location, operator: r.operator, online: null })),
            };
        },
    };
}
