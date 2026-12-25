import { z } from 'zod';

import { icon, name } from '../../shared/schemas.js';

const position = z.number().int().min(0).max(1000);

export const roomId = z.uuid();
export const createRoomBody = z.strictObject({ name, icon: icon.default('home'), position: position.default(0) });
export const updateRoomBody = z.strictObject({ name, icon, position }).partial();
export type NewRoom = z.infer<typeof createRoomBody>;
export type RoomChanges = z.infer<typeof updateRoomBody>;
