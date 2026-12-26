import type { Request, Response } from 'express';

import { identity } from '../../middleware/authenticate.js';
import { loginBody, refreshBody, registerBody } from './auth.schema.js';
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
});
