import type { Request, Response } from 'express';

import { identity } from '../../middleware/authenticate.js';
import { bindBody, bindTokenBody } from './binding.schema.js';
import type { BindingService } from './binding.service.js';

export const bindingController = (binding: BindingService) => ({
  createToken: async (req: Request, res: Response) => {
    res.status(201).json(await binding.createToken(identity(res).userId, bindTokenBody.parse(req.body).deviceId));
  },
  bind: async (req: Request, res: Response) => {
    res.status(201).json(await binding.bind(bindBody.parse(req.body)));
  },
});
