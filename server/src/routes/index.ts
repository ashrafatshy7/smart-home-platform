// Every address of the server, below /v1.
import { Router } from 'express';

import { authenticate, signedClaims } from '../middleware/authenticate.js';
import type { AuthService } from '../modules/auth/auth.service.js';
import type { BindingService } from '../modules/binding/binding.service.js';
import { devicesController } from '../modules/devices/devices.controller.js';
import type { DevicesService } from '../modules/devices/devices.service.js';
import type { RoomsService } from '../modules/rooms/rooms.service.js';
import type { UsersService } from '../modules/users/users.service.js';
import { authRoutes } from './auth.routes.js';
import { bindingRoutes } from './binding.routes.js';
import { devicesRoutes } from './devices.routes.js';
import { roomsRoutes } from './rooms.routes.js';
import { usersRoutes } from './users.routes.js';

export type Services = {
  auth: AuthService;
  users: UsersService;
  devices: DevicesService;
  rooms: RoomsService;
  binding: BindingService;
};

export function routes(s: Services): Router {
  const r = Router();
  r.use('/auth', authRoutes(s));
  r.use('/bind', bindingRoutes(s)); // called by controllers
  // These routers combine session checks with their read and command queries.
  r.get('/home', signedClaims(s.auth), devicesController(s.devices).home);
  r.use('/devices', devicesRoutes(s));
  r.use('/rooms', roomsRoutes(s));

  r.use(authenticate(s.auth)); // everything below needs a signed-in user
  r.use('/me', usersRoutes(s));
  return r;
}
