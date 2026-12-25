CREATE TABLE users (
  id            uuid PRIMARY KEY DEFAULT gen_random_uuid(),
  email         text NOT NULL,
  password_hash text NOT NULL,
  created_at    timestamptz NOT NULL DEFAULT now()
);
CREATE UNIQUE INDEX users_email ON users (lower(email));

-- One row per signed-in phone.
CREATE TABLE sessions (
  id          uuid PRIMARY KEY DEFAULT gen_random_uuid(),
  user_id     uuid NOT NULL REFERENCES users ON DELETE CASCADE,
  client_name text NOT NULL DEFAULT '',
  created_at  timestamptz NOT NULL DEFAULT now(),
  revoked_at  timestamptz
);
CREATE INDEX sessions_user ON sessions (user_id);

-- Refresh tokens are stored as SHA-256 only and used once each (rotation).
CREATE TABLE refresh_tokens (
  token_hash bytea PRIMARY KEY,
  session_id uuid NOT NULL REFERENCES sessions ON DELETE CASCADE,
  expires_at timestamptz NOT NULL,
  used_at    timestamptz
);
CREATE INDEX refresh_tokens_session ON refresh_tokens (session_id);

CREATE TABLE rooms (
  id       uuid PRIMARY KEY DEFAULT gen_random_uuid(),
  user_id  uuid NOT NULL REFERENCES users ON DELETE CASCADE,
  name     text NOT NULL,
  icon     text NOT NULL DEFAULT 'home',
  position integer NOT NULL DEFAULT 0
);
CREATE INDEX rooms_user ON rooms (user_id);

-- owner_id is the one place that says who may reach a device.
CREATE TABLE devices (
  id         text PRIMARY KEY CHECK (id ~ '^C6-[0-9A-F]{8}$'),
  key_hash   bytea NOT NULL,          -- SHA-256 of the device's own secret
  owner_id   uuid REFERENCES users ON DELETE SET NULL,
  room_id    uuid REFERENCES rooms ON DELETE SET NULL,
  name       text NOT NULL DEFAULT '',
  icon       text NOT NULL DEFAULT 'blinds',
  favorite   boolean NOT NULL DEFAULT true,
  type       text NOT NULL DEFAULT 'dual_shutter',
  channels   smallint NOT NULL DEFAULT 2 CHECK (channels BETWEEN 1 AND 8),
  firmware   text NOT NULL DEFAULT '',
  bound_at   timestamptz,
  created_at timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX devices_owner ON devices (owner_id);

CREATE TABLE device_state (
  device_id  text PRIMARY KEY REFERENCES devices ON DELETE CASCADE,
  online     boolean NOT NULL DEFAULT false,
  rev        bigint NOT NULL DEFAULT -1,   -- the device's own revision, only grows
  state      jsonb,
  updated_at timestamptz NOT NULL DEFAULT now()
);

-- One-time permission to add one device to one account (valid for minutes).
CREATE TABLE bind_tokens (
  token_hash bytea PRIMARY KEY,
  user_id    uuid NOT NULL REFERENCES users ON DELETE CASCADE,
  expires_at timestamptz NOT NULL,
  used_at    timestamptz
);
