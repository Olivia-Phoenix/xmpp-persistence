CREATE TABLE mam_prefs (
  owner        TEXT PRIMARY KEY,
  default_pref TEXT NOT NULL CHECK (default_pref IN ('always','never','roster'))
);

CREATE TABLE mam_pref_jids (
  owner TEXT NOT NULL,
  list  TEXT NOT NULL CHECK (list IN ('always','never')),
  jid   TEXT NOT NULL,
  PRIMARY KEY (owner, list, jid),
  FOREIGN KEY (owner) REFERENCES mam_prefs(owner) ON DELETE CASCADE
);

ALTER TABLE messages ADD COLUMN hidden INTEGER NOT NULL DEFAULT 0;
