# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/).

## [0.2.0] — unreleased

### Added
- `SELECT * FROM someone.you;` — the query the phantom has been running now works: what it knows about you (first meeting, sessions, queries, errors, favourite table, usual hour, what you told it and gave it). Backed by `someone.sightings`, one row per session, and `someone.session()`.
- `EXPLAIN` (text format) sometimes shows one more node: `Someone Scan on you`.
- `someone.diary`: at most one entry a day about what you did.
- Returns and pauses: it notices how long you were away, between sessions and within one.
- It notices repeated `ROLLBACK`s, other sessions connecting and leaving, `VACUUM` / `VACUUM FULL` / `ANALYZE`.
- Special days: Friday the 13th, Halloween, New Year's Eve and Day, February 29, and the anniversary of your first session.
- Epitaphs for dropped tables (`someone.graves.epitaph`), used when it remembers them.
- `someone.ask(text)`, `someone.goodbye()` (24 hours of silence) and `someone.seance()`.
- The phantom writes to the server log now and then, and when it is terminated; `someone.phantom_log` turns that off.
- `someone.debug_date` for tests.

### Upgrading
- `ALTER EXTENSION pg_someone UPDATE;` (`sql/pg_someone--0.1.0--0.2.0.sql`).

## [0.1.0] — 2026-12-01

First release. Supports PostgreSQL 14 – 19.

### Added
- Whispers: ambient `NOTICE`s that grow more frequent over a session and at night; a special message at 3:33.
- Remarks about your tables (dead rows, untouched, empty, row counts) and comments on repeated visits.
- Questions about your tables, answered in the next statement's SQL comment; answers are remembered and contradictions noticed.
- Memory of dropped tables (`someone.graves`).
- Look-alike letter corruption of its messages in long sessions.
- Hints added to your errors (syntax errors, missing tables/columns, division by zero, cancels, deadlocks…).
- Phantom session: a background worker in `pg_stat_activity` with fake queries that comes back after being terminated. It stays away from `pg_upgrade`.
- Opt-in `SELECT` rewrites (`someone.allow_rewrite`): `LIMIT n` returns `n-1` rows, an extra `someone` column.
- Opt-in refusal to `DROP TABLE` / `TRUNCATE` tables it is attached to (`someone.allow_refusal`).
- `someone.apologize()` and `someone.offer(text)`.
- Row-level security: each user only sees their own answers and offerings.

[0.2.0]: https://github.com/VictorNagibator/pg_someone/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/VictorNagibator/pg_someone/releases/tag/v0.1.0
