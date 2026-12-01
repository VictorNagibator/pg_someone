# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/).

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

[0.1.0]: https://github.com/VictorNagibator/pg_someone/releases/tag/v0.1.0
