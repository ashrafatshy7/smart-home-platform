import { z } from 'zod';

import { deviceId } from '../../shared/schemas.js';

// From the app.
export const bindTokenBody = z.object({ deviceId });

// From the controller itself.
export const bindBody = z.object({
  deviceId,
  deviceKey: z.string().regex(/^[0-9a-f]{64}$/),
  bindToken: z.string().min(20).max(100),
  name: z.string().trim().max(48).default(''),
  type: z.string().max(40).default('dual_shutter'),
  channels: z.number().int().min(1).max(8).default(2),
  firmware: z.string().max(20).default(''),
});
export type BindRequest = z.infer<typeof bindBody>;
