-- answers and offerings are private to each user; graves are shared
CREATE EXTENSION IF NOT EXISTS pg_someone;
SET someone.intensity = 0;
INSERT INTO someone.answers (relname, question, answer)
    VALUES ('public.secret', 'why do you keep public.secret?', 'superuser business');
INSERT INTO someone.graves (relname) VALUES ('public.shared_grave');

CREATE ROLE someone_alice;
SET ROLE someone_alice;
SELECT count(*) AS visible_answers FROM someone.answers;
INSERT INTO someone.answers (relname, question, answer) VALUES ('public.t', 'q', 'mine');
SELECT relname, answer FROM someone.answers;
-- can't put words in someone else's mouth
INSERT INTO someone.answers (relname, question, answer, answered_by)
    VALUES ('public.t', 'q', 'not mine', 'postgres');
SELECT someone.offer('a coin') IS NOT NULL AS offered;
SELECT item FROM someone.offerings;
SELECT relname FROM someone.graves WHERE relname = 'public.shared_grave';
RESET ROLE;

SELECT answered_by = 'someone_alice' AS alice, answer FROM someone.answers ORDER BY answered_at;
DELETE FROM someone.answers WHERE answered_by = 'someone_alice';
DELETE FROM someone.offerings WHERE offered_by = 'someone_alice';
DROP ROLE someone_alice;
