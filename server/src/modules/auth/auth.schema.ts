import { z } from 'zod';

import { currentPassword, email, newPassword } from '../users/users.schema.js';

const clientName = z.string().max(60).default(''); // of the phone

export const registerBody = z.object({ email, password: newPassword, clientName });
export const loginBody = z.object({ email, password: currentPassword, clientName });
export const refreshBody = z.object({ refreshToken: z.string().min(20).max(100) });
export const accessClaims = z.object({ sid: z.uuid(), sub: z.uuid(), exp: z.number().int().positive() });
const token = z.string().regex(/^[a-zA-Z0-9_-]{43}$/);
export const verifyEmailBody = z.strictObject({ token });
export const forgotPasswordBody = z.strictObject({ email });
export const resetPasswordBody = z.strictObject({ token, newPassword });
export type Login = z.infer<typeof loginBody>;
