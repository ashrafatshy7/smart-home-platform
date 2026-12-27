import { Router } from 'express';

import { authenticate, identity, signedClaims } from '../middleware/authenticate.js';
import { rateLimit } from '../middleware/rateLimit.js';
import { bindingController } from '../modules/binding/binding.controller.js';
import { devicesController } from '../modules/devices/devices.controller.js';
import type { Services } from './index.js';

export function devicesRoutes({ devices, binding, auth }: Services): Router {
  const r = Router();
  const c = devicesController(devices);
  const perUser = (limit: number) => rateLimit({ minutes: 1, limit, key: (_req, res) => identity(res).userId });
  const commands = perUser(120);
  const stops = perUser(120);
  const signed = signedClaims(auth);

  r.get('/', signed, c.list);
  r.get('/:id', signed, c.find);
  r.post('/:id/commands', signed, (req, res, next) => (req.body?.action === 'stop' ? stops : commands)(req, res, next), c.command);
  r.get('/:id/commands/:commandId', signed, perUser(300), c.status);

  r.use(authenticate(auth));
  r.post('/bind-token', perUser(120), bindingController(binding).createToken);
  r.patch('/:id', c.update);
  r.delete('/:id', c.remove);
  return r;
}
