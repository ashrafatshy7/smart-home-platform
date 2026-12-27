// How a controller joins an account:
//   1. The app, connected to it at home, asks for a token and hands it over there.
//   2. The controller calls this server with that token and its own secret, and
//      gets its own access to the MQTT broker.
import type { Config } from '../../config/config.js';
import type { Database } from '../../database/database.js';
import { baseTopic } from '../../mqtt/topics.js';
import { randomToken, sha256 } from '../../shared/crypto.js';
import { ApiError } from '../../shared/errors.js';
import type { LiveGateway } from '../live/live.gateway.js';
import type { Provisioning } from './binding.provisioning.js';
import * as tokens from './binding.repository.js';
import type { BindRequest } from './binding.schema.js';

const TOKEN_MIN = 10;

export class BindingService {
  constructor(
    private readonly db: Database,
    private readonly provisioning: Provisioning,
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

    const password = await this.provisioning.bind(userId, b, this.c.allowUnregisteredDevices);
    this.live.changed(userId, { event: 'device.added', deviceId: b.deviceId });
    return {
      mqtt: { url: this.c.MQTT_URL, clientId: b.deviceId, username: b.deviceId, password, baseTopic: baseTopic(b.deviceId) },
    };
  }

  async cleanUp() {
    await tokens.deleteExpired(this.db);
  }
}
