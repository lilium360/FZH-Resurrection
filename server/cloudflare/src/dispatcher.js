import { ErrorType } from "./protocol.js";

// A handler returns { error, body?, close? }. `close` asks the hub to close the socket after the
// reply, as shadNet does after Terminate and Delete.
export function reply(error, body = null, close = false) {
    return { error, body, close };
}

export class Dispatcher {
    // `onComIdCommand(context)` runs before every handler registered with `comId`, as shadNet's
    // dispatcher does for commands that start with a communication id.
    constructor({ onComIdCommand = null } = {}) {
        this.handlers = new Map();
        this.onComIdCommand = onComIdCommand;
    }

    register(command, handler, { beforeLogin = false, comId = false } = {}) {
        this.handlers.set(command, { handler, beforeLogin, comId });
        return this;
    }

    // Same gate as ClientSession::DispatchCommand: before login only the commands marked
    // `beforeLogin` run, everything else is Unauthorized; after login an unknown command is Invalid.
    dispatch(command, context) {
        const entry = this.handlers.get(command);
        if (!context.session.authenticated && !entry?.beforeLogin) {
            return reply(ErrorType.Unauthorized);
        }
        if (!entry) {
            return reply(ErrorType.Invalid);
        }
        if (entry.comId && this.onComIdCommand) {
            this.onComIdCommand(context);
        }
        return entry.handler(context);
    }
}
