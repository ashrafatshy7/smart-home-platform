-- Only a verified mailbox can be used to recover an account. Each new
-- request supersedes its previous token. The application stores hashes only.
ALTER TABLE users
  ADD COLUMN email_verified_at timestamptz,
  ADD COLUMN verification_hash bytea,
  ADD COLUMN verification_expires_at timestamptz,
  ADD COLUMN reset_hash bytea,
  ADD COLUMN reset_expires_at timestamptz;
CREATE UNIQUE INDEX users_reset_token ON users (reset_hash) WHERE reset_hash IS NOT NULL;
