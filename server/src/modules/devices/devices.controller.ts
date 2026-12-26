import type { Request, Response } from 'express';

import { identity } from '../../middleware/authenticate.js';
import { commandBody, updateDeviceBody } from './devices.schema.js';
import type { DevicesService } from './devices.service.js';

const idOf = (req: Request) => String(req.params.id);

export const devicesController = (devices: DevicesService) => ({
  list: async (_req: Request, res: Response) => {
    res.json({ devices: await devices.list(identity(res).userId) });
  },
  find: async (req: Request, res: Response) => {
    res.json(await devices.find(identity(res).userId, idOf(req)));
  },
  update: async (req: Request, res: Response) => {
    res.json(await devices.update(identity(res).userId, idOf(req), updateDeviceBody.parse(req.body)));
  },
  remove: async (req: Request, res: Response) => {
    await devices.remove(identity(res).userId, idOf(req));
    res.status(204).end();
  },
  command: async (req: Request, res: Response) => {
    await devices.command(identity(res).userId, idOf(req), commandBody.parse(req.body));
    res.status(202).end();
  },
});
