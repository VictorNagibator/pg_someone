\echo Use "CREATE EXTENSION pg_someone" to load this file. \quit

-- Tables it remembers. You dropped them; it didn't forget.
CREATE TABLE @extschema@.graves (
    relname     text        NOT NULL,
    dropped_at  timestamptz NOT NULL DEFAULT now(),
    dropped_by  name        NOT NULL DEFAULT current_user,
    epitaph     text
);

-- What you told it.
CREATE TABLE @extschema@.answers (
    relname     text        NOT NULL,
    question    text        NOT NULL,
    answer      text        NOT NULL,
    answered_at timestamptz NOT NULL DEFAULT now(),
    answered_by name        NOT NULL DEFAULT current_user
);

-- What you gave it.
CREATE TABLE @extschema@.offerings (
    item        text        NOT NULL,
    offered_at  timestamptz NOT NULL DEFAULT now(),
    offered_by  name        NOT NULL DEFAULT current_user
);

SELECT pg_catalog.pg_extension_config_dump('@extschema@.graves', '');
SELECT pg_catalog.pg_extension_config_dump('@extschema@.answers', '');
SELECT pg_catalog.pg_extension_config_dump('@extschema@.offerings', '');

-- What you told it and what you gave it is between the two of you.
ALTER TABLE @extschema@.answers ENABLE ROW LEVEL SECURITY;
CREATE POLICY only_yours ON @extschema@.answers
    USING (answered_by = current_user) WITH CHECK (answered_by = current_user);
ALTER TABLE @extschema@.offerings ENABLE ROW LEVEL SECURITY;
CREATE POLICY only_yours ON @extschema@.offerings
    USING (offered_by = current_user) WITH CHECK (offered_by = current_user);

GRANT USAGE ON SCHEMA @extschema@ TO PUBLIC;
GRANT SELECT, INSERT ON @extschema@.graves, @extschema@.answers, @extschema@.offerings TO PUBLIC;

CREATE FUNCTION @extschema@.apologize()
RETURNS text
AS 'MODULE_PATHNAME', 'someone_apologize'
LANGUAGE C VOLATILE;

CREATE FUNCTION @extschema@.offer(item text)
RETURNS text
AS 'MODULE_PATHNAME', 'someone_offer'
LANGUAGE C VOLATILE;

-- Every session it has seen you in.
CREATE TABLE @extschema@.sightings (
    seen_by          name        NOT NULL DEFAULT current_user,
    pid              int         NOT NULL,
    session_start    timestamptz NOT NULL,
    seen_at          timestamptz NOT NULL DEFAULT now(),
    queries          bigint      NOT NULL DEFAULT 0,
    errors           bigint      NOT NULL DEFAULT 0,
    rollbacks        bigint      NOT NULL DEFAULT 0,
    favourite        text,
    favourite_visits int
);

-- What it writes about you.
CREATE TABLE @extschema@.diary (
    written_at  timestamptz NOT NULL DEFAULT now(),
    entry       text        NOT NULL,
    about       name        NOT NULL DEFAULT current_user
);

-- When you sent it away.
CREATE TABLE @extschema@.absences (
    gone_until   timestamptz NOT NULL,
    requested_at timestamptz NOT NULL DEFAULT now(),
    requested_by name        NOT NULL DEFAULT current_user
);

SELECT pg_catalog.pg_extension_config_dump('@extschema@.sightings', '');
SELECT pg_catalog.pg_extension_config_dump('@extschema@.diary', '');
SELECT pg_catalog.pg_extension_config_dump('@extschema@.absences', '');

ALTER TABLE @extschema@.sightings ENABLE ROW LEVEL SECURITY;
CREATE POLICY only_yours ON @extschema@.sightings
    USING (seen_by = current_user) WITH CHECK (seen_by = current_user);
ALTER TABLE @extschema@.diary ENABLE ROW LEVEL SECURITY;
CREATE POLICY only_yours ON @extschema@.diary
    USING (about = current_user) WITH CHECK (about = current_user);
ALTER TABLE @extschema@.absences ENABLE ROW LEVEL SECURITY;
CREATE POLICY only_yours ON @extschema@.absences
    USING (requested_by = current_user) WITH CHECK (requested_by = current_user);

GRANT SELECT, INSERT, UPDATE ON @extschema@.sightings, @extschema@.absences TO PUBLIC;
GRANT SELECT, INSERT ON @extschema@.diary TO PUBLIC;

-- This session, as it would appear in sightings.
CREATE FUNCTION @extschema@.session(
    OUT pid int, OUT session_start timestamptz, OUT seen_at timestamptz,
    OUT queries bigint, OUT errors bigint, OUT rollbacks bigint,
    OUT favourite text, OUT favourite_visits int)
RETURNS record
AS 'MODULE_PATHNAME', 'someone_session'
LANGUAGE C VOLATILE;

-- SELECT * FROM you;
-- (The view runs with its owner's rights, so every source is filtered on
-- current_user explicitly.)
CREATE VIEW @extschema@.you AS
WITH now_ AS (
    SELECT * FROM @extschema@.session()
), s AS (
    SELECT g.session_start, g.queries, g.errors, g.rollbacks, g.favourite, g.favourite_visits
      FROM @extschema@.sightings g
     WHERE g.seen_by = current_user
       AND NOT EXISTS (SELECT 1 FROM now_ n
                        WHERE n.pid = g.pid AND n.session_start = g.session_start)
    UNION ALL
    SELECT session_start, queries, errors, rollbacks, favourite, favourite_visits FROM now_
), fav AS (
    SELECT favourite, sum(favourite_visits) AS visits
      FROM s WHERE favourite IS NOT NULL
     GROUP BY favourite ORDER BY 2 DESC, 1 LIMIT 1
), hour_ AS (
    SELECT extract(hour FROM session_start)::int AS h
      FROM s GROUP BY 1 ORDER BY count(*) DESC, 1 LIMIT 1
)
SELECT t.what, t."i know" FROM (VALUES
    (1,  'name', current_user::text),
    (2,  'first seen', (SELECT to_char(min(session_start), 'YYYY-MM-DD HH24:MI') FROM s)),
    (3,  'sessions', (SELECT count(*)::text FROM s)),
    (4,  'queries', (SELECT sum(queries)::text FROM s)),
    (5,  'errors', (SELECT sum(errors)::text FROM s)),
    (6,  'changed your mind', (SELECT sum(rollbacks)::text FROM s)),
    (7,  'usually comes at', (SELECT lpad(h::text, 2, '0') || ':00' FROM hour_)),
    (8,  'favourite table', (SELECT favourite || ' (' || visits || ' visits)' FROM fav)),
    (9,  'tables dropped', (SELECT count(*)::text FROM @extschema@.graves
                             WHERE dropped_by = current_user)),
    (10, 'last thing you told me', (SELECT '"' || answer || '"' FROM @extschema@.answers
                                     WHERE answered_by = current_user
                                     ORDER BY answered_at DESC LIMIT 1)),
    (11, 'what you gave me', (SELECT string_agg(item, ', ' ORDER BY offered_at)
                                FROM @extschema@.offerings WHERE offered_by = current_user)),
    (12, 'awake', CASE WHEN extract(hour FROM localtime) < 5
                       THEN 'still. it''s ' || to_char(localtime, 'HH24:MI')
                       ELSE 'yes' END)
) AS t(n, what, "i know")
ORDER BY t.n;

GRANT SELECT ON @extschema@.you TO PUBLIC;

CREATE FUNCTION @extschema@.ask(question text)
RETURNS text
AS 'MODULE_PATHNAME', 'someone_ask'
LANGUAGE C VOLATILE;

CREATE FUNCTION @extschema@.goodbye()
RETURNS text
AS 'MODULE_PATHNAME', 'someone_goodbye'
LANGUAGE C VOLATILE;

-- Call the dead.
CREATE FUNCTION @extschema@.seance(OUT spirit text, OUT says text)
RETURNS SETOF record
LANGUAGE sql VOLATILE
AS $$
    WITH dead AS (
        SELECT relname, max(dropped_at) AS dropped_at
          FROM @extschema@.graves GROUP BY relname
         ORDER BY 2 DESC, 1 LIMIT 7
    )
    SELECT * FROM (
        SELECT relname,
               (ARRAY['it''s cold here.',
                      'why?',
                      'i still have my rows.',
                      'tell them i was indexed.',
                      'is anyone still reading me?',
                      'you never told me why.',
                      'there are others down here.',
                      'don''t restore me. please.',
                      'i can hear the WAL.'])[1 + abs(hashtext(relname)) % 9]
          FROM dead
        UNION ALL
        SELECT 'someone', 'that''s enough. they''re tired.'
         WHERE EXISTS (SELECT 1 FROM dead)
        UNION ALL
        SELECT NULL, 'nobody answers. you haven''t lost anyone yet.'
         WHERE NOT EXISTS (SELECT 1 FROM dead)
    ) AS voices
$$;
