import type { Request, Response } from 'express';

import { identity } from '../../middleware/authenticate.js';
import { changePasswordBody, deleteAccountBody } from './users.schema.js';
import type { UsersService } from './users.service.js';

export const usersController = (users: UsersService) => ({
  me: async (_req: Request, res: Response) => {
    res.json(await users.find(identity(res).userId));
  },
  changePassword: async (req: Request, res: Response) => {
    const { password, newPassword } = changePasswordBody.parse(req.body);
    await users.changePassword(identity(res), password, newPassword);
    res.status(204).end();
  },
  remove: async (req: Request, res: Response) => {
    const { password } = deleteAccountBody.parse(req.body);
    await users.remove(identity(res).userId, password);
    res.status(204).end();
  },
});
