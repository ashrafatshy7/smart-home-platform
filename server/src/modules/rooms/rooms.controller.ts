import type { Request, Response } from 'express';

import { identity } from '../../middleware/authenticate.js';
import { notFound } from '../../shared/errors.js';
import { createRoomBody, roomId, updateRoomBody } from './rooms.schema.js';
import type { RoomsService } from './rooms.service.js';

function idOf(req: Request) {
  const id = roomId.safeParse(req.params.id);
  if (!id.success) throw notFound();
  return id.data;
}

export const roomsController = (rooms: RoomsService) => ({
  list: async (_req: Request, res: Response) => {
    res.json({ rooms: await rooms.list(identity(res).userId) });
  },
  create: async (req: Request, res: Response) => {
    res.status(201).json(await rooms.create(identity(res).userId, createRoomBody.parse(req.body)));
  },
  update: async (req: Request, res: Response) => {
    res.json(await rooms.update(identity(res).userId, idOf(req), updateRoomBody.parse(req.body)));
  },
  remove: async (req: Request, res: Response) => {
    await rooms.remove(identity(res).userId, idOf(req));
    res.status(204).end();
  },
});
