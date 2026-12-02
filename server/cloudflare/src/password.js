import { hashPassword as sha256Chain } from "./sha256chain.js";

export const HASH_ITERATIONS = 100000;
export const SALT_BYTES = 64;
export const TOKEN_LENGTH = 16;

const encoder = new TextEncoder();
const TOKEN_CHARS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

// Database::HashPassword: an empty password or salt yields an empty hash, which never matches.
export function hashPassword(password, salt) {
    if (password.length === 0 || salt.length === 0) {
        return new Uint8Array(0);
    }
    return sha256Chain(encoder.encode(password), salt, HASH_ITERATIONS);
}

export function generateSalt() {
    return crypto.getRandomValues(new Uint8Array(SALT_BYTES));
}

export function randomAlphanumeric(length) {
    // 62 symbols: reject bytes >= 248 so every symbol is equally likely.
    let token = "";
    while (token.length < length) {
        for (const b of crypto.getRandomValues(new Uint8Array(length))) {
            if (b < 248 && token.length < length) {
                token += TOKEN_CHARS[b % 62];
            }
        }
    }
    return token;
}

export function generateToken() {
    return randomAlphanumeric(TOKEN_LENGTH);
}

export function constantTimeEqual(a, b) {
    if (a.length !== b.length) {
        return false;
    }
    let diff = 0;
    for (let i = 0; i < a.length; i++) {
        diff |= a[i] ^ b[i];
    }
    return diff === 0;
}
