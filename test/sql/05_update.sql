-- 0.1.0 -> 0.2.0, and a Friday the 13th
SET someone.intensity = 0;
DROP EXTENSION pg_someone;
CREATE EXTENSION pg_someone VERSION '0.1.0';
INSERT INTO someone.graves (relname) VALUES ('public.old_friend');

-- the new library on the old schema: still remembers drops, knows the date
SET someone.intensity = 1;
SET someone.only_interactive = off;
SET someone.seed = 1;
SET someone.debug_date = '2026-11-13';
SET someone.debug_force = 'date';
CREATE TABLE short_lived (x int);
SET someone.debug_force = 'nothing';
DROP TABLE short_lived;
SET someone.intensity = 0;

ALTER EXTENSION pg_someone UPDATE TO '0.2.0';
SELECT extversion FROM pg_extension WHERE extname = 'pg_someone';
SELECT relname, epitaph FROM someone.graves ORDER BY relname;
SELECT count(*) AS dossier_rows FROM someone.you;
