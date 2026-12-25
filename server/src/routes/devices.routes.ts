import { Router } from 'express';

import { identity } from '../middleware/authenticate.js';
import { rateLimit } from '../middleware/rateLimit.js';
import { bindingController } from '../modules/binding/binding.controller.js';
import { devicesController } from '../modules/devices/devices.controller.js';
import type { Services } from './index.js';

export function devicesRoutes({ devices, binding }: Services): Router {
  const r = Router();
  const c = devicesController(devices);
  const perUser = rateLimit({ minutes: 1, limit: 120, key: (_req, res) => identity(res).userId });

  r.get('/', c.list);
  r.post('/bind-token', perUser, bindingController(binding).createToken);
  r.get('/:id', c.find);
  r.patch('/:id', c.update);
  r.delete('/:id', c.remove);
  r.post('/:id/commands', perUser, c.command);
  return r;
}
