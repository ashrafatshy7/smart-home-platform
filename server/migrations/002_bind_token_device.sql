-- A bind token is made for one device. Seen by somebody else on its way through
-- the home network, it is worth nothing for any other device.
DELETE FROM bind_tokens;
ALTER TABLE bind_tokens ADD COLUMN device_id text NOT NULL;
