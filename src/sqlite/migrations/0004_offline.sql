ALTER TABLE messages ADD COLUMN offline INTEGER NOT NULL DEFAULT 0;
CREATE INDEX ix_messages_offline ON messages (archive, seq) WHERE offline = 1;
