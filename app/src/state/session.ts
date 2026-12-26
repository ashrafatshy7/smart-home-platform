// Whether somebody is signed in, for the screens. The tokens are in secure storage
// and only the cloud client sees them.
import { create } from 'zustand';

type SessionState = {
  status: 'loading' | 'in' | 'out';
  email: string;
  ended: boolean; // signed out by the server (the password was changed, or removed elsewhere)
  server: 'connecting' | 'online' | 'offline';
};

export const useSession = create<SessionState>()(() => ({ status: 'loading', email: '', ended: false, server: 'connecting' }));
