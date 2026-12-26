import type { Database } from '../../database/database.js';
import { ApiError, notFound } from '../../shared/errors.js';
import type { LiveGateway } from '../live/live.gateway.js';
import * as rooms from './rooms.repository.js';
import type { NewRoom, RoomChanges } from './rooms.schema.js';

const MAX_ROOMS = 100;

export class RoomsService {
  constructor(
    private readonly db: Database,
    private readonly live: LiveGateway,
  ) {}

  list(userId: string) {
    return rooms.list(this.db, userId);
  }

  async create(userId: string, r: NewRoom) {
    const room = await rooms.insert(this.db, userId, r, MAX_ROOMS);
    if (!room) throw new ApiError(409, 'too_many_rooms');
    this.live.changed(userId);
    return room;
  }

  async update(userId: string, id: string, changes: RoomChanges) {
    const room = await rooms.update(this.db, userId, id, changes);
    if (!room) throw notFound();
    this.live.changed(userId);
    return room;
  }

  async remove(userId: string, id: string) {
    if (!(await rooms.remove(this.db, userId, id))) throw notFound();
    this.live.changed(userId);
  }
}
