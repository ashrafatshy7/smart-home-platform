// The signed-in user's own account. Changes ask for the password again: a phone
// left unlocked must not be enough.
import { type Database, transaction } from '../../database/database.js';
import { hashPassword, verifyPassword } from '../../shared/crypto.js';
import { ApiError } from '../../shared/errors.js';
import type { AuthService, Identity } from '../auth/auth.service.js';
import type { DevicesService } from '../devices/devices.service.js';
import type { LiveGateway } from '../live/live.gateway.js';
import * as users from './users.repository.js';

export class UsersService {
  constructor(
    private readonly db: Database,
    private readonly auth: AuthService,
    private readonly devices: DevicesService,
    private readonly live: LiveGateway,
  ) {}

  find(userId: string) {
    return users.find(this.db, userId);
  }

  // Signs out every other phone.
  async changePassword(who: Identity, password: string, newPassword: string) {
    const oldHash = await this.checkPassword(who.userId, password);
    const hash = await hashPassword(newPassword);
    await transaction(this.db, async (tx) => {
      if (!(await users.setPasswordHash(tx, who.userId, hash, oldHash))) throw new ApiError(403, 'wrong_credentials');
      await this.auth.endOtherSessions(tx, who);
    });
    this.live.drop(who.userId, (sessionId) => sessionId !== who.sessionId);
  }

  // The devices are free to be added to another account.
  async remove(userId: string, password: string) {
    const oldHash = await this.checkPassword(userId, password);
    await this.devices.removeAccount(userId, oldHash, () => this.live.drop(userId));
  }

  private async checkPassword(userId: string, password: string) {
    const hash = await users.passwordHash(this.db, userId);
    if (!hash || !(await verifyPassword(password, hash))) throw new ApiError(403, 'wrong_credentials');
    return hash;
  }
}
