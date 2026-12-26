// The address of the server: EXPO_PUBLIC_API_URL in .env.development (debug
// builds) and .env.production (release builds).
export const API_URL = (process.env.EXPO_PUBLIC_API_URL ?? '').trim().replace(/\/+$/, '');

// https only. Plain http is accepted in a debug build, for a server on a computer
// in the same network.
export const apiConfigured = (url = API_URL, dev = __DEV__) => /^https:\/\/[^/]+/.test(url) || (dev && /^http:\/\/[^/]+/.test(url));
