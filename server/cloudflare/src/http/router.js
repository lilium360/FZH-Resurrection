import { percentDecode } from "./query.js";

// QHttpServer routing: rules are tried in the order they were added, "<arg>" takes one non-empty
// path segment, and a rule without a method takes any method.
export class Router {
    constructor() {
        this.rules = [];
    }

    add(method, pattern, handler) {
        this.rules.push({ method, segments: pattern.split("/"), handler });
        return this;
    }

    // { handler, args } for the first rule that takes the request; null when none does, and
    // `pathKnown` tells whether some rule had the path.
    match(method, path) {
        const segments = path.split("/");
        let pathKnown = false;
        for (const rule of this.rules) {
            const args = matchSegments(rule.segments, segments);
            if (!args) continue;
            pathKnown = true;
            if (rule.method === null || rule.method === method) return { handler: rule.handler, args, pathKnown };
        }
        return { handler: null, args: [], pathKnown };
    }
}

function matchSegments(pattern, segments) {
    if (pattern.length !== segments.length) return null;
    const args = [];
    for (let i = 0; i < pattern.length; i++) {
        if (pattern[i] === "<arg>") {
            if (segments[i] === "") return null;
            args.push(percentDecode(segments[i]));
        } else if (pattern[i] !== segments[i]) {
            return null;
        }
    }
    return args;
}
