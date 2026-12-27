import type { Request, Response } from 'express';

import { identity } from '../../middleware/authenticate.js';
import { forgotPasswordBody, loginBody, refreshBody, registerBody, resetPasswordBody, verifyEmailBody } from './auth.schema.js';
import type { AuthService } from './auth.service.js';

export const authController = (auth: AuthService) => ({
  register: async (req: Request, res: Response) => {
    res.status(201).json(await auth.register(registerBody.parse(req.body)));
  },
  login: async (req: Request, res: Response) => {
    res.json(await auth.login(loginBody.parse(req.body)));
  },
  refresh: async (req: Request, res: Response) => {
    res.json(await auth.refresh(refreshBody.parse(req.body).refreshToken));
  },
  logout: async (_req: Request, res: Response) => {
    await auth.logout(identity(res));
    res.status(204).end();
  },
  requestVerification: async (_req: Request, res: Response) => {
    await auth.requestVerification(identity(res).userId);
    res.status(202).end();
  },
  verifyEmail: async (req: Request, res: Response) => {
    await auth.verifyEmail(identity(res).userId, verifyEmailBody.parse(req.body).token);
    res.status(204).end();
  },
  forgotPassword: (req: Request, res: Response) => {
    auth.forgotPassword(forgotPasswordBody.parse(req.body).email);
    res.status(202).end();
  },
  resetPassword: async (req: Request, res: Response) => {
    const { token, newPassword } = resetPasswordBody.parse(req.body);
    await auth.resetPassword(token, newPassword);
    res.status(204).end();
  },
});
