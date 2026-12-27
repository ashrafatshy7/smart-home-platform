import type { Request, Response } from 'express';

import { identity } from '../../middleware/authenticate.js';
import { commandBody, updateDeviceBody } from './devices.schema.js';
import type { DevicesService } from './devices.service.js';

const idOf = (req: Request) => String(req.params.id);

export const devicesController = (devices: DevicesService) => ({
  home: async (_req: Request, res: Response) => {
    res.set('Cache-Control', 'no-store').json(await devices.home(identity(res)));
  },
  list: async (_req: Request, res: Response) => {
    res.json({ devices: await devices.list(identity(res)) });
  },
  find: async (req: Request, res: Response) => {
    res.json(await devices.find(identity(res), idOf(req)));
  },
  update: async (req: Request, res: Response) => {
    res.json(await devices.update(identity(res).userId, idOf(req), updateDeviceBody.parse(req.body)));
  },
  remove: async (req: Request, res: Response) => {
    await devices.remove(identity(res).userId, idOf(req));
    res.status(204).end();
  },
  command: async (req: Request, res: Response) => {
    const id = idOf(req);
    const commandId = await devices.command(identity(res), id, commandBody.parse(req.body), res.locals.arrival, () => res.destroyed);
    res.set('X-Command-Id', commandId).location(`/v1/devices/${id}/commands/${commandId}`).status(202).end();
  },
  status: async (req: Request, res: Response) => {
    res.set('Cache-Control', 'no-store').json(await devices.status(identity(res), idOf(req), String(req.params.commandId)));
  },
});
