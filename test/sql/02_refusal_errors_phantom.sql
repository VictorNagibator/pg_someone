CREATE EXTENSION IF NOT EXISTS pg_someone;
SET someone.only_interactive = off;
SET someone.seed = 7;
SET someone.debug_force = 'refuse';

CREATE TABLE precious (id int);
INSERT INTO precious VALUES (1), (2), (3);

-- refusal is off by default
CREATE TABLE t1 (x int);
DROP TABLE t1;

SET someone.allow_refusal = on;
CREATE TABLE t2 (x int);
DROP TABLE t2;
TRUNCATE precious;
-- forgiven once
SELECT someone.apologize();
DROP TABLE t2;
TRUNCATE precious;
SELECT count(*) FROM precious;

-- attached because you told it about the table
SET someone.debug_force = 'nothing';
INSERT INTO someone.answers (relname, question, answer)
    VALUES ('public.precious', 'why do you keep public.precious?', 'reasons');
DROP TABLE precious;
DELETE FROM someone.answers;

-- attached because you keep looking at it
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
SELECT count(*) FROM precious;
DROP TABLE precious;
SELECT someone.offer('milk');
DROP TABLE precious;
SET someone.allow_refusal = off;

-- errors get a hint
SET someone.debug_force = 'error';
SELEC 1;
SELECT * FROM nowhere;
SELECT nope FROM pg_class;
SELECT 1 / 0;
-- an existing hint is left alone
SELECT relnam FROM pg_class;
-- and nothing happens when it's gone
SET someone.intensity = 0;
SELEC 2;
SET someone.intensity = 1;

-- the session nobody opened
DO $$
BEGIN
    FOR i IN 1 .. 100 LOOP
        EXIT WHEN EXISTS (SELECT 1 FROM pg_stat_activity
                          WHERE backend_type = 'someone' AND wait_event = 'Watching');
        PERFORM pg_sleep(0.1);
    END LOOP;
END $$;
SELECT backend_type, application_name, datname, wait_event_type, wait_event,
       query <> '' AS doing_something
FROM pg_stat_activity WHERE backend_type = 'someone';
