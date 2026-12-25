import { z } from 'zod';

import { icon, name } from '../../shared/schemas.js';

const channel = z.union([z.number().int().min(1).max(8), z.literal('all')]);

export const updateDeviceBody = z.strictObject({ name, icon, favorite: z.boolean(), roomId: z.uuid().nullable() }).partial();
export const commandBody = z.union([
  z.strictObject({ channel, action: z.enum(['open', 'close', 'stop']) }),
  z.strictObject({ channel, action: z.literal('position'), position: z.number().min(0).max(100) }),
]);
export type DeviceChanges = z.infer<typeof updateDeviceBody>;
export type Command = z.infer<typeof commandBody>;
