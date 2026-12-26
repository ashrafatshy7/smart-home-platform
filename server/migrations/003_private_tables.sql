-- Only this server may read these tables. A Supabase project can also offer its
-- tables directly to the internet (the Data API, roles anon and authenticated).
-- We do not use that. Should it ever be switched on, it finds nothing here: row
-- level security without any policy shows no rows. The server itself is the owner
-- of the tables, which is not affected.
ALTER TABLE users          ENABLE ROW LEVEL SECURITY;
ALTER TABLE sessions       ENABLE ROW LEVEL SECURITY;
ALTER TABLE refresh_tokens ENABLE ROW LEVEL SECURITY;
ALTER TABLE rooms          ENABLE ROW LEVEL SECURITY;
ALTER TABLE devices        ENABLE ROW LEVEL SECURITY;
ALTER TABLE device_state   ENABLE ROW LEVEL SECURITY;
ALTER TABLE bind_tokens    ENABLE ROW LEVEL SECURITY;
ALTER TABLE migrations     ENABLE ROW LEVEL SECURITY;

DO $$
DECLARE r text;
BEGIN
  FOR r IN SELECT rolname FROM pg_roles WHERE rolname IN ('anon', 'authenticated') LOOP
    EXECUTE format('REVOKE ALL ON ALL TABLES IN SCHEMA public FROM %I', r);
    EXECUTE format('ALTER DEFAULT PRIVILEGES IN SCHEMA public REVOKE ALL ON TABLES FROM %I', r);
  END LOOP;
END $$;
