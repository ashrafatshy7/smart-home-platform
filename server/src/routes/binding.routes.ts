import { Router } from 'express';

import { rateLimit } from '../middleware/rateLimit.js';
import { bindingController } from '../modules/binding/binding.controller.js';
import type { Services } from './index.js';

export function bindingRoutes({ binding }: Services): Router {
  const r = Router();
  r.post('/', rateLimit({ minutes: 1, limit: 20 }), bindingController(binding).bind);
  return r;
}
