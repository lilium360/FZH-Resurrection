// ShadNetTimestamp: microseconds since 0001-01-01, as a BigInt (it does not fit a Number).
const UNIX_TO_CE_US = 62135596800000000n;

let last = 0n;

// The Workers clock only moves between I/O events, so two commands can read the same time.
// Each call returns a later value than the one before, which keeps "recorded first, ranked
// first" among equal scores; an eviction takes long enough for the clock to pass the last value.
export function shadnetTimestamp() {
    const now = BigInt(Date.now()) * 1000n + UNIX_TO_CE_US;
    last = now > last ? now : last + 1n;
    return last;
}

export const unixSeconds = () => Math.floor(Date.now() / 1000);
