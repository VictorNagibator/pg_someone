/*
 * pg_someone — there is someone else in your database.
 */
#ifndef PG_SOMEONE_H
#define PG_SOMEONE_H

#include "postgres.h"

#include "compat.h"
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
extern Oid	someone_schema_oid(void);

/* voice.c */
extern void someone_say(const char *msg, const char *detail, const char *hint);
extern void someone_sayf(const char *hint, const char *fmt,...) pg_attribute_printf(2, 3);
extern char *someone_corrupt(const char *s);
extern const char *someone_pick(const char *const *lines, int n);
#define SOMEONE_PICK(arr) someone_pick((arr), lengthof(arr))

/* hooks.c */
extern void someone_install_hooks(void);
extern char *someone_epitaph(Oid relid);

/* explain.c */
extern DestReceiver *someone_explain_dest(DestReceiver *inner, List *options);

/* memory.c */
extern void someone_listen(const char *source);
extern void someone_speak(void);
extern void someone_bury(List *names);
extern bool someone_cares_about(const char *qualname);
/* Doomed table, as remembered in someone.graves. */
typedef struct SomeoneGrave
{
	char	   *name;
	char	   *epitaph;
} SomeoneGrave;


/* phantom.c */
extern void someone_phantom_register(void);

#endif							/* PG_SOMEONE_H */
