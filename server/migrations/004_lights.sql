-- A controller can also have lights, and more channels than before. The same limit
-- is in src/shared/schemas.ts.
ALTER TABLE devices
  DROP CONSTRAINT devices_channels_check,
  ADD CONSTRAINT devices_channels_check CHECK (channels BETWEEN 1 AND 32),
  ALTER COLUMN type SET DEFAULT 'smart_home';
