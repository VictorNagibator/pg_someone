-- presence: returns, dates, pauses, rollbacks, company, vacuum, explain,
-- the diary, someone.you, and talking back
CREATE EXTENSION IF NOT EXISTS pg_someone;
SET someone.intensity = 0;
SET someone.only_interactive = off;
SET someone.seed = 4;
SET someone.debug_date = '2026-12-08';

-- a session from a year ago, last seen three days ago
DELETE FROM someone.sightings;
INSERT INTO someone.sightings (pid, session_start, seen_at, queries, errors,
                               rollbacks, favourite, favourite_visits)
VALUES (1, '2025-12-08 03:10', now() - interval '3 days 2 hours', 100, 7, 2,
        'public.victims', 40);
SET someone.intensity = 1;

-- you came back; and it remembers the day you met
SET someone.debug_force = 'return,date';
SELECT 1 AS one;
SELECT 2 AS two;

-- a long pause
SET someone.debug_force = 'pause';
SELECT 3 AS three;

-- changing your mind
SET someone.debug_force = 'mind';
BEGIN; ROLLBACK;
BEGIN; ROLLBACK;
BEGIN; ROLLBACK;
SELECT 4 AS four;

-- nobody else is connected (the phantom doesn't count)
SET someone.debug_force = 'company';
SELECT 5 AS five;

-- vacuum
SET someone.debug_force = 'vacuum';
VACUUM victims;
VACUUM FULL victims;
ANALYZE victims;

-- a node nobody planned; other formats are left alone
SET someone.debug_force = 'explain';
EXPLAIN (COSTS OFF) SELECT * FROM victims;
EXPLAIN (COSTS OFF) SELECT * FROM victims WHERE id > 3 ORDER BY id;
SET someone.debug_force = 'nothing';
EXPLAIN (COSTS OFF) SELECT * FROM victims;

-- epitaphs
CREATE TABLE tomb AS SELECT generate_series(1, 5) AS id;
ANALYZE tomb;
DROP TABLE tomb;
SELECT epitaph FROM someone.graves WHERE relname = 'public.tomb';

-- the diary: one entry a day
SET someone.debug_force = 'diary';
SELECT 6 AS six;
SELECT 7 AS seven;
SELECT count(*) AS entries,
       min(substr(entry, strpos(entry, '. ') + 2)) AS entry
FROM someone.diary;

-- SELECT * FROM you;
SET someone.debug_force = 'nothing';
SELEC 'an error';
SELECT what, "i know" FROM someone.you
WHERE what IN ('first seen', 'sessions', 'errors', 'changed your mind',
               'favourite table', 'last thing you told me', 'what you gave me');
SELECT pid = pg_backend_pid() AS mine, queries > 0 AS counting, errors, rollbacks
FROM someone.session();
SELECT count(*) AS my_sessions_on_record FROM someone.sightings;

-- and nobody else sees your dossier
CREATE ROLE someone_bob;
GRANT SELECT ON victims TO someone_bob;
SET ROLE someone_bob;
SELECT what, "i know" FROM someone.you
WHERE what IN ('sessions', 'tables dropped',
               'last thing you told me', 'what you gave me')
ORDER BY what;
SELECT count(*) AS visible_entries FROM someone.diary;
RESET ROLE;
DROP OWNED BY someone_bob;
DROP ROLE someone_bob;

-- ask
SELECT someone.ask(NULL);
SELECT someone.ask('   ');
SELECT someone.ask('tell me');
SELECT someone.ask('who is there?');
SELECT someone.ask('are you real?');
SELECT someone.ask('is the whole thing a joke?');
SELECT someone.ask('will the migration work?');

-- goodbye
SET someone.debug_force = 'ambient';
SELECT someone.goodbye();
SELECT 8 AS eight;
SELECT someone.ask('are you there?');
SELECT someone.goodbye();
SELECT someone.offer('coffee');
SELECT someone.offer('milk');
SELECT 9 AS nine;
SELECT someone.goodbye();
SELECT someone.apologize();
SELECT 10 AS ten;
SELECT someone.goodbye();
SELECT count(*) AS absences, bool_and(gone_until <= now()) AS all_over
FROM someone.absences;

-- seance
SELECT * FROM someone.seance() ORDER BY spirit NULLS FIRST;
DELETE FROM someone.graves;
SELECT * FROM someone.seance();
