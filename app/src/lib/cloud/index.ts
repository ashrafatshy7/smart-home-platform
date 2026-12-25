// The app's one client of the server.
import { sessionStore } from '../../state/secure';
import { CloudClient } from './client';
import { API_URL } from './config';

let onSignedOut = () => {};
export const whenSignedOut = (fn: () => void) => void (onSignedOut = fn);
export const cloud = new CloudClient(API_URL, sessionStore, { onSignedOut: () => onSignedOut() });
