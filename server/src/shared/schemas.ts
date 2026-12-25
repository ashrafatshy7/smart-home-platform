// Fields that several modules accept.
import { z } from 'zod';

export const name = z.string().trim().min(1).max(48);
export const icon = z.string().regex(/^[a-z]{1,20}$/);
export const deviceId = z.string().regex(/^C6-[0-9A-F]{8}$/);
