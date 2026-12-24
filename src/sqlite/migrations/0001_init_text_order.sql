CREATE TABLE order_clock (
  id       INTEGER PRIMARY KEY CHECK (id = 1),
  next_seq INTEGER NOT NULL
);
INSERT INTO order_clock (id, next_seq) VALUES (1, 1);

CREATE TABLE messages (
  seq      TEXT PRIMARY KEY NOT NULL CHECK (length(seq) = 20),
  uid      TEXT NOT NULL UNIQUE CHECK (length(uid) = 36),
  archive  TEXT NOT NULL,
  ts       INTEGER NOT NULL,
  with_jid TEXT NOT NULL,
  kind     TEXT NOT NULL DEFAULT 'chat' CHECK (kind IN ('chat','groupchat')),
  body     TEXT,
  stanza   BLOB,
  origin_archive TEXT,
  origin_uid     TEXT,
  CHECK ((origin_archive IS NULL) = (origin_uid IS NULL))
);
CREATE INDEX ix_messages_archive_seq  ON messages (archive, seq);
CREATE INDEX ix_messages_archive_ts   ON messages (archive, ts);
CREATE INDEX ix_messages_archive_with ON messages (archive, with_jid, seq);
CREATE INDEX ix_messages_archive_kind ON messages (archive, kind, seq);
CREATE INDEX ix_messages_origin       ON messages (origin_archive, origin_uid) WHERE origin_uid IS NOT NULL;
CREATE TRIGGER trg_messages_ts_monotonic
BEFORE INSERT ON messages
FOR EACH ROW
WHEN NEW.ts < (SELECT COALESCE(MAX(ts), 0) FROM messages WHERE archive = NEW.archive)
BEGIN
  SELECT RAISE(ABORT, 'ts must be non-decreasing per archive');
END;

CREATE TABLE rooms (
  jid                TEXT PRIMARY KEY,
  generation         INTEGER NOT NULL CHECK (generation >= 1),
  state              TEXT NOT NULL CHECK (state IN ('locked','active')),
  subject            TEXT,
  subject_changed_ts INTEGER,
  created_ts         INTEGER NOT NULL,
  config_deadline_ts INTEGER
);

CREATE TABLE room_generations (
  jid        TEXT PRIMARY KEY,
  generation INTEGER NOT NULL CHECK (generation >= 1)
);

CREATE TABLE room_config (
  room  TEXT NOT NULL REFERENCES rooms(jid) ON DELETE CASCADE,
  var   TEXT NOT NULL,
  value TEXT NOT NULL,
  PRIMARY KEY (room, var)
);

CREATE TABLE room_affiliations (
  room          TEXT NOT NULL REFERENCES rooms(jid) ON DELETE CASCADE,
  jid           TEXT NOT NULL,
  affiliation   TEXT NOT NULL CHECK (affiliation IN ('owner','admin','member','outcast')),
  reserved_nick TEXT,
  PRIMARY KEY (room, jid)
);

CREATE TABLE room_roles (
  room TEXT NOT NULL REFERENCES rooms(jid) ON DELETE CASCADE,
  jid  TEXT NOT NULL,
  role TEXT NOT NULL CHECK (role IN ('moderator','participant','visitor')),
  PRIMARY KEY (room, jid)
);
