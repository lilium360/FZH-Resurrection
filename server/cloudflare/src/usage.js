import { notifyUser } from "./notify.js";
import { latin1 } from "./payload.js";
import { onlineFriends } from "./presence.js";
import { Notification } from "./protocol.js";
import { getSession, setSession, socketsOfUser } from "./session.js";
import { WebApiDataType, webApiPushPayload } from "./webapi.js";

// What shadNet's dispatcher does before any command that starts with a communication id: the
// title name from login is recorded for it, and the session's current game (usageClientGame)
// moves to it, which friends in that game learn through a gameTitleInfo push.

const IN_GAME_PRESENCE = "inGamePresence";

// Online friends of the session's user that are in the same game.
export function sameGameFriends(hub, session) {
    if (!session.comId) return [];
    return onlineFriends(hub, session.userId).filter((f) =>
        socketsOfUser(hub.connections, f.userId).some((ws) => getSession(ws).comId === session.comId),
    );
}

// The body-less trigger after which friends fetch the title info again.
export function pushGameTitleInfo(hub, session, friend) {
    notifyUser(
        hub,
        friend.userId,
        Notification.WebApiPushEvent,
        webApiPushPayload({
            serviceName: IN_GAME_PRESENCE,
            dataType: WebApiDataType.GameTitleInfo,
            fromNpid: session.npid,
            toNpid: friend.npid,
            fromAccountId: session.userId,
            toAccountId: friend.userId,
        }),
    );
}

export function touchGame({ hub, ws, session, reader }) {
    const raw = reader.peek(12);
    if (!raw) return;
    const comId = latin1(raw);
    if (session.titleName) hub.db.setTitleName(comId, session.titleName);
    if (session.comId === comId) return;
    session.comId = comId;
    setSession(ws, session);
    if (session.appearOffline) return;
    for (const f of sameGameFriends(hub, session)) pushGameTitleInfo(hub, session, f);
}
