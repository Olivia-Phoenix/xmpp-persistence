CREATE TABLE roster_items (
  owner         TEXT NOT NULL,
  contact       TEXT NOT NULL,
  name          TEXT,
  subscription  TEXT NOT NULL DEFAULT 'none'
                CHECK (subscription IN ('none','to','from','both')),
  ask_subscribe INTEGER NOT NULL DEFAULT 0 CHECK (ask_subscribe IN (0, 1)),
  PRIMARY KEY (owner, contact)
);

CREATE TABLE roster_groups (
  owner   TEXT NOT NULL,
  contact TEXT NOT NULL,
  grp     TEXT NOT NULL,
  PRIMARY KEY (owner, contact, grp),
  FOREIGN KEY (owner, contact) REFERENCES roster_items(owner, contact)
    ON DELETE CASCADE
);

CREATE TABLE roster_pending_in (
  owner   TEXT NOT NULL,
  contact TEXT NOT NULL,
  PRIMARY KEY (owner, contact)
);
