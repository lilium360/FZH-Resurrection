// Mirrors shadNet's StreamExtractor: reads never throw, they set `error` instead.
export class PayloadReader {
    constructor(bytes) {
        this.bytes = bytes;
        this.pos = 0;
        this.error = false;
    }

    u32() {
        if (this.pos + 4 > this.bytes.length) {
            this.error = true;
            return 0;
        }
        const b = this.bytes;
        const v = (b[this.pos] | (b[this.pos + 1] << 8) | (b[this.pos + 2] << 16) | (b[this.pos + 3] << 24)) >>> 0;
        this.pos += 4;
        return v;
    }

    fixed(n) {
        if (this.pos + n > this.bytes.length) {
            this.error = true;
            return new Uint8Array(0);
        }
        const out = this.bytes.subarray(this.pos, this.pos + n);
        this.pos += n;
        return out;
    }

    // Without consuming; null when fewer than `n` bytes are left.
    peek(n) {
        return this.pos + n > this.bytes.length ? null : this.bytes.subarray(this.pos, this.pos + n);
    }

    blob() {
        const size = this.u32();
        if (this.error) {
            return null;
        }
        if (this.pos + size > this.bytes.length) {
            this.error = true;
            return null;
        }
        const out = this.bytes.subarray(this.pos, this.pos + size);
        this.pos += size;
        return out;
    }

    // NUL-terminated string. Each byte becomes one character (Latin-1), as in shadNet.
    cstring(allowEmpty = false) {
        const end = this.bytes.indexOf(0, this.pos);
        if (end < 0) {
            this.pos = this.bytes.length;
            this.error = true;
            return "";
        }
        let s = "";
        for (let i = this.pos; i < end; i++) {
            s += String.fromCharCode(this.bytes[i]);
        }
        this.pos = end + 1;
        if (!allowEmpty && s.length === 0) {
            this.error = true;
        }
        return s;
    }
}

// QString::fromLatin1: one character per byte, NULs included.
export const latin1 = (bytes) => String.fromCharCode(...bytes);

export function u32le(value) {
    const out = new Uint8Array(4);
    new DataView(out.buffer).setUint32(0, value >>> 0, true);
    return out;
}

export function sizePrefixed(bytes) {
    const out = new Uint8Array(4 + bytes.length);
    new DataView(out.buffer).setUint32(0, bytes.length, true);
    out.set(bytes, 4);
    return out;
}
