/*
 * pg_someone — there is someone else in your database.
 */
#ifndef PG_SOMEONE_H
#define PG_SOMEONE_H

#include "postgres.h"

#include "compat.h"
#include "lib/stringinfo.h"
#include "nodes/parsenodes.h"
#include "nodes/pg_list.h"
#include "tcop/dest.h"
#include "utils/timestamp.h"

#define SOMEONE_SCHEMA		"someone"
#define SOMEONE_MAX_ANSWER	200
#define SOMEONE_MAX_NAME	(NAMEDATALEN * 2 + 8)

/* GUCs (pg_someone.c) */
extern int	someone_intensity;
extern bool someone_allow_rewrite;
extern bool someone_only_interactive;
extern int	someone_seed;
extern char *someone_debug_force;
extern char *someone_debug_clock;
extern bool someone_allow_refusal;
extern bool someone_phantom;
extern char *someone_phantom_database;
extern bool someone_phantom_log;
extern char *someone_debug_date;

typedef enum AnswerState
{
	ANSWER_NONE,
	ANSWER_GIVEN,
	ANSWER_IGNORED,
} AnswerState;

/* Everything it knows about the current session. */
typedef struct SomeoneSession
{
	uint64		n_queries;		/* top-level statements seen */
	bool		said;			/* already spoke during this statement */

	/* question / answer */
	bool		question_pending;
	char		question_rel[SOMEONE_MAX_NAME];
	char		question_text[256];
	int			questions_asked;
	AnswerState answer_state;
	char		answer[SOMEONE_MAX_ANSWER + 1];
	int			unanswered;

	/* rewrites */
	int64		limit_kept;		/* LIMIT we lowered to, or -1 */

	/* moods */
	TimestampTz appeased_until;
	int			apologies;
	bool		saw_333;
	bool		permit_drop;	/* forgiven: the next refused DROP may pass */

	/* presence: what it keeps track of between statements and sessions */
	bool		started;		/* session-start memory loaded */
	TimestampTz last_activity;	/* end of the last top-level statement */
	int64		pause_secs;		/* pending: you were away this long */
	int64		return_secs;	/* pending: since your last session; -1 none */
	bool		first_meeting;	/* pending: it has never seen you before */
	TimestampTz first_seen;		/* your first session ever, 0 if unknown */
	TimestampTz last_flush;		/* last write to someone.sightings */
	int64		errors;
	int64		rollbacks;
	int			rollback_streak;	/* ROLLBACKs since the last COMMIT */
	bool		mind_pending;
	int			others;			/* other client sessions, -1 unknown */
	TimestampTz last_company_check;
	int			company_change; /* pending: +1 someone came, -1 left */
	bool		saw_date;
	bool		diary_done;
	TimestampTz gone_until;		/* someone.goodbye() */
	bool		was_gone;
} SomeoneSession;

/* splitmix64: small, fast, and the same on every PostgreSQL version. */
typedef struct SomeoneRng
{
	uint64		state;
} SomeoneRng;

static inline uint64
someone_rng_next(SomeoneRng *rng)
{
	uint64		z = (rng->state += UINT64CONST(0x9E3779B97F4A7C15));

	z = (z ^ (z >> 30)) * UINT64CONST(0xBF58476D1CE4E5B9);
	z = (z ^ (z >> 27)) * UINT64CONST(0x94D049BB133111EB);
	return z ^ (z >> 31);
}

static inline void
someone_rng_seed(SomeoneRng *rng, uint64 seed)
{
	rng->state = seed;
}

/* Uniform in [0, 1). */
static inline double
someone_rng_double(SomeoneRng *rng)
{
	return (someone_rng_next(rng) >> 11) * (1.0 / (double) (UINT64CONST(1) << 53));
}

/* Uniform in [lo, hi]; the modulo bias is irrelevant at these sizes. */
static inline uint64
someone_rng_range(SomeoneRng *rng, uint64 lo, uint64 hi)
{
	return lo + someone_rng_next(rng) % (hi - lo + 1);
}

extern SomeoneSession someone;
extern SomeoneRng someone_rng;
extern bool someone_busy;		/* we are running our own SPI */

/* pg_someone.c */
extern bool someone_active(void);
extern bool someone_active_cached(void);
extern double someone_chance(void);
extern bool someone_roll(double p);
extern bool someone_forced(const char *what);
extern bool someone_any_forced(void);
extern void someone_clock(int *hour, int *minute);
extern void someone_today(int *year, int *month, int *day, int *wday);
extern bool someone_gone(void);
extern Oid	someone_schema_oid(void);

/* voice.c */
extern void someone_say(const char *msg, const char *detail, const char *hint);
extern void someone_sayf(const char *hint, const char *fmt,...) pg_attribute_printf(2, 3);
extern char *someone_corrupt(const char *s);
extern const char *someone_pick(const char *const *lines, int n);
#define SOMEONE_PICK(arr) someone_pick((arr), lengthof(arr))

/* hooks.c */
extern void someone_install_hooks(void);
extern bool someone_favourite(char *buf, size_t len, int *visits);
extern char *someone_epitaph(Oid relid);

/* explain.c */
extern DestReceiver *someone_explain_dest(DestReceiver *inner, List *options);

/* memory.c */
extern void someone_listen(const char *source);
extern void someone_speak(void);
extern void someone_bury(List *names);
extern bool someone_cares_about(const char *qualname);
extern void someone_format_age(StringInfo buf, int64 secs);

typedef void (*someone_spi_fn) (void *arg);
extern bool someone_with_spi(someone_spi_fn fn, void *arg);
extern char *someone_spi_value(uint64 row, int col);

/* Doomed table, as remembered in someone.graves. */
typedef struct SomeoneGrave
{
	char	   *name;
	char	   *epitaph;
} SomeoneGrave;

/* presence.c */
extern void someone_arrive(void);
extern bool someone_events(void);
extern bool someone_try_diary(void);
extern void someone_note_vacuum(VacuumStmt *stmt);
extern void someone_note_transaction(TransactionStmt *stmt);
extern void someone_come_back(void);

/* phantom.c */
extern void someone_phantom_register(void);

#endif							/* PG_SOMEONE_H */
