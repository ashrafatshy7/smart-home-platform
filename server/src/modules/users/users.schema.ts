import { z } from 'zod';

export const email = z.string().trim().toLowerCase().pipe(z.email().max(254));
export const newPassword = z.string().min(10).max(128);
export const currentPassword = z.string().max(128);

export const changePasswordBody = z.object({ password: currentPassword, newPassword });
export const deleteAccountBody = z.object({ password: currentPassword });
