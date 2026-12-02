import { answerWithoutHub } from "./http/index.js";

export { Hub } from "./hub.js";

// Every player must reach the same object: presence and "already logged in" are per object.
const HUB_NAME = "shadnet";

export default {
    async fetch(request, env) {
        const url = new URL(request.url);
        const hub = () => env.HUB.get(env.HUB.idFromName(HUB_NAME));
        if (url.pathname === "/shadnet") {
            if (request.method === "GET" && request.headers.get("Upgrade")?.toLowerCase() === "websocket") {
                return hub().fetch(request);
            }
            return new Response("Not found", { status: 404 });
        }
        return (await answerWithoutHub(request, url)) ?? hub().fetch(request);
    },
};
