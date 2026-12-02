// ClientSession::BuildWebApiPushPayload: the WebApiPushEvent body, without an outer size prefix.
const encoder = new TextEncoder();

export const WebApiDataType = Object.freeze({
    Friend: "np:service:friendlist:friend",
    Block: "np:service:blocklist",
    OnlineStatus: "np:service:presence:onlineStatus",
    GameTitleInfo: "np:service:presence:gameTitleInfo",
});

export function webApiPushPayload({
    serviceName = "",
    serviceLabel = 0,
    dataType,
    data = new Uint8Array(0),
    fromNpid = "",
    toNpid = "",
    extd = [],
    fromAccountId = 0,
    toAccountId = 0,
}) {
    const parts = [];
    const u32 = (v) => {
        const b = new Uint8Array(4);
        new DataView(b.buffer).setUint32(0, v >>> 0, true);
        parts.push(b);
    };
    const blob = (bytes) => {
        u32(bytes.length);
        parts.push(bytes);
    };
    const text = (s) => blob(encoder.encode(s));
    const u64 = (v) => {
        const b = new Uint8Array(8);
        new DataView(b.buffer).setBigUint64(0, BigInt.asUintN(64, BigInt(v)), true);
        parts.push(b);
    };

    text(serviceName);
    u32(serviceLabel);
    text(dataType);
    blob(data);
    text(fromNpid);
    text(toNpid);
    u32(extd.length);
    for (const [key, value] of extd) {
        text(key);
        text(value);
    }
    u64(fromAccountId);
    u64(toAccountId);

    const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
    let offset = 0;
    for (const p of parts) {
        out.set(p, offset);
        offset += p.length;
    }
    return out;
}

// FriendExtd in cmd_friend.cpp. QJsonObject sorts its keys, which the literal order below matches.
export function friendExtd(friendNpid, friendAccountId, event) {
    return [
        ["trigger", JSON.stringify({ event, friend: friendNpid })],
        ["additionalTrigger", JSON.stringify({ event, friendAccountId: String(friendAccountId) })],
    ];
}
