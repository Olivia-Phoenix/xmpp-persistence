CREATE TABLE room_generations_v2 (
  jid        TEXT    NOT NULL,
  generation INTEGER NOT NULL CHECK (generation >= 1),
  PRIMARY KEY (jid, generation)
);

WITH RECURSIVE issued(jid, gen, hi) AS (
  SELECT jid, 1, generation FROM room_generations
  UNION ALL
  SELECT jid, gen + 1, hi FROM issued WHERE gen < hi
)
INSERT INTO room_generations_v2 (jid, generation)
SELECT jid, gen FROM issued;

DROP TABLE room_generations;
ALTER TABLE room_generations_v2 RENAME TO room_generations;
