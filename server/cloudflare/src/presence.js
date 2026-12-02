import { notifyUser } from "./notify.js";
import { encodeProto, shadnet, u64 } from "./proto.js";
import { Notification } from "./protocol.js";
import { socketsOfUser } from "./session.js";
import { WebApiDataType, webApiPushPayload } from "./webapi.js";

// shadNet's NotifyFriendStatus timestamp: milliseconds since the epoch times 1,000,000.
const friendStatusTimestamp = () => u64(BigInt(Date.now()) * 1000000n);

// Mutual friends of `userId` that are online, as { userId, npid }.
export function onlineFriends(hub, userId) {
    return hub.db.getRelationships(userId).friends.filter((f) => socketsOfUser(hub.ctx, f.userId).length > 0);
}

// FriendStatus plus the WebApi onlineStatus push to every online friend, unless the user appears
// offline (RegisterOnline and CleanupOnDisconnect).
function announce(hub, session, online) {
    if (session.appearOffline) {
        return;
    }
    const friends = onlineFriends(hub, session.userId);
    if (friends.length === 0) {
        return;
    }
    const status = encodeProto(shadnet.NotifyFriendStatus, {
        npid: session.npid,
        online,
        timestamp: friendStatusTimestamp(),
    });
    for (const f of friends) {
        notifyUser(hub, f.userId, Notification.FriendStatus, status);
        notifyUser(
            hub,
            f.userId,
            Notification.WebApiPushEvent,
            webApiPushPayload({
                dataType: WebApiDataType.OnlineStatus,
                fromNpid: session.npid,
                toNpid: f.npid,
                fromAccountId: session.userId,
                toAccountId: f.userId,
            }),
        );
    }
}

export function onSessionOnline(hub, session) {
    announce(hub, session, true);
}

export function onSessionOffline(hub, session) {
    announce(hub, session, false);
}
