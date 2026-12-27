// Fields that several modules accept.
import { z } from 'zod';

export const name = z.string().trim().min(1).max(48);
export const icon = z.string().regex(/^[a-z]{1,20}$/);
export const deviceId = z.string().regex(/^C6-[0-9A-F]{8}$/);
// A channel is a shutter or a light. Its number is its own on the controller, not its
// place in the list. The database has the same limit (devices.channels).
export const MAX_CHANNELS = 32;
export const channelNumber = z.number().int().min(1).max(MAX_CHANNELS);
