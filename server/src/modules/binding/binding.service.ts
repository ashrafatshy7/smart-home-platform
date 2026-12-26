// How a controller joins an account:
//   1. The app, connected to it at home, asks for a token and hands it over there.
//   2. The controller calls this server with that token and its own secret, and
//      gets its own access to the MQTT broker.
import type { Config } from '../../config/config.js';
import { type Database, transaction } from '../../database/database.js';
import type { BrokerAdmin } from '../../mqtt/brokerAdmin.js';
import { baseTopic } from '../../mqtt/topics.js';
import { randomToken, sameHash, sha256 } from '../../shared/crypto.js';
import { ApiError } from '../../shared/errors.js';
import * as devices from '../devices/devices.repository.js';
import type { LiveGateway } from '../live/live.gateway.js';
import * as tokens from './binding.repository.js';
import type { BindRequest } from './binding.schema.js';

const TOKEN_MIN = 10;

export class BindingService {
  constructor(
    private readonly db: Database,
    private readonly broker: BrokerAdmin,
    private readonly live: LiveGateway,
    private readonly c: Config,
  ) {}

  async createToken(userId: string, deviceId: string) {
    const bindToken = randomToken();
    await tokens.insertToken(this.db, sha256(bindToken), userId, deviceId, TOKEN_MIN);
    return { bindToken, expiresInS: TOKEN_MIN * 60 };
  }

  async bind(b: BindRequest) {
    // Used up whatever happens next, so a token never gets a second try.
    const userId = await tokens.useToken(this.db, sha256(b.bindToken), b.deviceId);
    if (!userId) throw new ApiError(403, 'bad_bind_token');

    const keyHash = sha256(b.deviceKey);
    const password = randomToken();
    await transaction(this.db, async (tx) => {
      if (this.c.allowUnregisteredDevices) await devices.register(tx, b.deviceId, keyHash);
      const d = await devices.lock(tx, b.deviceId);
      if (!d || !sameHash(d.keyHash, keyHash)) throw new ApiError(403, 'unknown_device');
      if (d.ownerId && d.ownerId !== userId) throw new ApiError(409, 'already_owned');
      await devices.setOwner(tx, b.deviceId, userId, b);
      // The device's revision may start again (new flash): forget the old state.
      await devices.deleteState(tx, [b.deviceId]);
      await this.broker.putDevice(b.deviceId, password); // fails: nothing is changed
    });
    this.live.changed(userId);
    return {
      mqtt: { url: this.c.MQTT_URL, clientId: b.deviceId, username: b.deviceId, password, baseTopic: baseTopic(b.deviceId) },
    };
  }

  async cleanUp() {
    await tokens.deleteExpired(this.db);
  }
}
