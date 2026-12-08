/*
 * pg_someone.c — module init, settings, chance and clock.
 */
#include "pg_someone.h"

#include "access/parallel.h"
#include "access/xact.h"
#include "catalog/namespace.h"
#include "commands/extension.h"
#include "fmgr.h"
#include "miscadmin.h"
#include "pgtime.h"
#include "storage/proc.h"
#include "utils/datetime.h"
#include "utils/guc.h"

#ifdef PG_MODULE_MAGIC_EXT
PG_MODULE_MAGIC_EXT(.name = "pg_someone", .version = "0.1.0");
#else
PG_MODULE_MAGIC;
#endif

int			someone_intensity = 1;
bool		someone_allow_rewrite = false;
bool		someone_only_interactive = true;
int			someone_seed = 0;
char	   *someone_debug_force = NULL;
char	   *someone_debug_clock = NULL;
bool		someone_allow_refusal = false;
bool		someone_phantom = true;
char	   *someone_phantom_database = NULL;
bool		someone_phantom_log = true;
char	   *someone_debug_date = NULL;

SomeoneSession someone;
SomeoneRng	someone_rng;
bool		someone_busy = false;

static void
reseed(void)
{
	uint64		seed;

	if (someone_seed != 0)
		seed = (uint64) someone_seed;
	else if (!pg_strong_random(&seed, sizeof(seed)))
		seed = (uint64) MyProcPid ^ (uint64) GetCurrentTimestamp();
	someone_rng_seed(&someone_rng, seed);
}

static void
seed_assign(int newval, void *extra)
{
	someone_seed = newval;
	reseed();
}

static bool
clock_check(char **newval, void **extra, GucSource source)
{
	int			h,
				m;
	char		tail;

	if (*newval == NULL || (*newval)[0] == '\0')
		return true;
	if (sscanf(*newval, "%d:%d%c", &h, &m, &tail) != 2 ||
		h < 0 || h > 23 || m < 0 || m > 59)
	{
		GUC_check_errdetail("Expected HH:MM.");
		return false;
	}
	return true;
}

static bool
date_check(char **newval, void **extra, GucSource source)
{
	int			y,
				m,
				d;
	char		tail;

	if (*newval == NULL || (*newval)[0] == '\0')
		return true;
	if (sscanf(*newval, "%d-%d-%d%c", &y, &m, &d, &tail) != 3 ||
		y < 1 || y > 9999 || m < 1 || m > 12 || d < 1 || d > day_tab[isleap(y)][m - 1])
	{
		GUC_check_errdetail("Expected YYYY-MM-DD.");
		return false;
	}
	return true;
}

void
_PG_init(void)
{
	DefineCustomIntVariable("someone.intensity",
							"How present it is: 0 = gone, 3 = very close.",
							NULL,
							&someone_intensity,
							1, 0, 3,
							PGC_USERSET, 0,
							NULL, NULL, NULL);

	DefineCustomBoolVariable("someone.allow_rewrite",
							 "Let it touch your SELECT queries (results may change).",
							 NULL,
							 &someone_allow_rewrite,
							 false,
							 PGC_USERSET, 0,
							 NULL, NULL, NULL);

	DefineCustomBoolVariable("someone.only_interactive",
							 "Only bother sessions whose application_name starts with \"psql\".",
							 NULL,
							 &someone_only_interactive,
							 true,
							 PGC_USERSET, 0,
							 NULL, NULL, NULL);

	DefineCustomIntVariable("someone.seed",
							"Random seed; 0 means truly random.",
							NULL,
							&someone_seed,
							0, 0, INT_MAX,
							PGC_USERSET, GUC_NO_SHOW_ALL,
							NULL, seed_assign, NULL);

	DefineCustomStringVariable("someone.debug_force",
							   "Comma-separated behaviours to trigger every time (testing).",
							   NULL,
							   &someone_debug_force,
							   "",
							   PGC_SUSET, GUC_NO_SHOW_ALL,
							   NULL, NULL, NULL);

	DefineCustomStringVariable("someone.debug_clock",
							   "Pretend the local time is HH:MM (testing).",
							   NULL,
							   &someone_debug_clock,
							   "",
							   PGC_SUSET, GUC_NO_SHOW_ALL,
							   clock_check, NULL, NULL);

	DefineCustomBoolVariable("someone.allow_refusal",
							 "Let it refuse to DROP or TRUNCATE tables it is attached to.",
							 NULL,
							 &someone_allow_refusal,
							 false,
							 PGC_USERSET, 0,
							 NULL, NULL, NULL);

	DefineCustomBoolVariable("someone.phantom",
							 "Start a session nobody opened (needs shared_preload_libraries).",
							 NULL,
							 &someone_phantom,
							 true,
							 PGC_POSTMASTER, 0,
							 NULL, NULL, NULL);

	DefineCustomStringVariable("someone.phantom_database",
							   "Database the phantom session connects to.",
							   NULL,
							   &someone_phantom_database,
							   "postgres",
							   PGC_POSTMASTER, 0,
							   NULL, NULL, NULL);

	DefineCustomBoolVariable("someone.phantom_log",
							 "Let the phantom session write to the server log.",
							 NULL,
							 &someone_phantom_log,
							 true,
							 PGC_SIGHUP, 0,
							 NULL, NULL, NULL);

	DefineCustomStringVariable("someone.debug_date",
							   "Pretend today is YYYY-MM-DD (testing).",
							   NULL,
							   &someone_debug_date,
							   "",
							   PGC_SUSET, GUC_NO_SHOW_ALL,
							   date_check, NULL, NULL);

	MarkGUCPrefixReserved("someone");

	memset(&someone, 0, sizeof(someone));
	someone.limit_kept = -1;
	someone.return_secs = -1;
	someone.others = -1;
	reseed();

	someone_install_hooks();

	/*
	 * Not during pg_upgrade: it drops and recreates the "postgres" database,
	 * which fails while anyone (even a phantom) is connected to it.
	 */
	if (process_shared_preload_libraries_in_progress && someone_phantom &&
		!IsBinaryUpgrade)
		someone_phantom_register();
}

/*
 * Is it allowed to show itself right now?
 */
static LocalTransactionId checked_lxid = InvalidLocalTransactionId;
static bool installed = false;

/* After someone.goodbye() it stays away until gone_until. */
bool
someone_gone(void)
{
	if (someone.gone_until == 0)
		return false;
	if (someone.gone_until > GetCurrentTimestamp())
		return true;
	someone.gone_until = 0;		/* it's back; was_gone says so once */
	return false;
}

static bool
someone_allowed_here(void)
{
	if (someone_intensity <= 0 || someone_busy || someone_gone())
		return false;
	if (MyBackendType != B_BACKEND || IsParallelWorker() || IsBinaryUpgrade)
		return false;
	if (someone_only_interactive &&
		(application_name == NULL || strncmp(application_name, "psql", 4) != 0))
		return false;
	return true;
}

/*
 * Same as someone_active(), but without catalog access: safe inside
 * emit_log_hook, where the transaction is already failing. Uses whatever the
 * last real check found.
 */
bool
someone_active_cached(void)
{
	return someone_allowed_here() && installed;
}

bool
someone_active(void)
{
	if (!someone_allowed_here())
		return false;
	if (!IsTransactionState() || IsAbortedTransactionBlockState())
		return false;

	/* Only haunt databases that invited it. Checked once per transaction. */
	if (SOMEONE_MY_LXID() != checked_lxid)
	{
		installed = OidIsValid(get_extension_oid("pg_someone", true));
		checked_lxid = SOMEONE_MY_LXID();
	}
	return installed;
}

Oid
someone_schema_oid(void)
{
	return get_namespace_oid(SOMEONE_SCHEMA, true);
}

bool
someone_forced(const char *what)
{
	const char *p;
	size_t		len = strlen(what);

	if (someone_debug_force == NULL)
		return false;
	for (p = someone_debug_force; (p = strstr(p, what)) != NULL; p += len)
	{
		bool		start = (p == someone_debug_force || p[-1] == ',' || p[-1] == ' ');
		bool		end = (p[len] == '\0' || p[len] == ',' || p[len] == ' ');

		if (start && end)
			return true;
	}
	return false;
}

bool
someone_any_forced(void)
{
	return someone_debug_force != NULL && someone_debug_force[0] != '\0';
}

void
someone_clock(int *hour, int *minute)
{
	struct pg_tm tm;
	fsec_t		fsec;
	int			tz;

	if (someone_debug_clock && someone_debug_clock[0] &&
		sscanf(someone_debug_clock, "%d:%d", hour, minute) == 2)
		return;

	if (timestamp2tm(GetCurrentTimestamp(), &tz, &tm, &fsec, NULL, NULL) == 0)
	{
		*hour = tm.tm_hour;
		*minute = tm.tm_min;
	}
	else
		*hour = *minute = 12;
}

/* Today's date (and weekday, 0 = Sunday), or someone.debug_date. */
void
someone_today(int *year, int *month, int *day, int *wday)
{
	struct pg_tm tm;
	fsec_t		fsec;
	int			tz;

	if (someone_debug_date && someone_debug_date[0] &&
		sscanf(someone_debug_date, "%d-%d-%d", year, month, day) == 3)
		;
	else if (timestamp2tm(GetCurrentTimestamp(), &tz, &tm, &fsec, NULL, NULL) == 0)
	{
		*year = tm.tm_year;
		*month = tm.tm_mon;
		*day = tm.tm_mday;
	}
	else
	{
		*year = 2000;
		*month = *day = 1;
	}
	*wday = j2day(date2j(*year, *month, *day));
}

/*
 * Probability of saying something unprompted after the current statement.
 * Silent at first, grows with the session, much worse at night.
 */
double
someone_chance(void)
{
	static const double base[] = {0.0, 0.03, 0.08, 0.18};
	static const uint64 quiet[] = {0, 10, 6, 3};
	double		p;
	int			h,
				m;

	if (someone.n_queries < quiet[someone_intensity])
		return 0.0;

	p = base[someone_intensity];
	p *= Min(1.0 + someone.n_queries / 40.0, 4.0);

	someone_clock(&h, &m);
	if (h == 3)
		p *= 3.0;
	else if (h < 5)
		p *= 2.0;

	{
		int			y,
					mo,
					d,
					wd;

		someone_today(&y, &mo, &d, &wd);
		if ((wd == 5 && d == 13) || (mo == 10 && d == 31))
			p *= 2.0;
	}

	if (someone.appeased_until > GetCurrentTimestamp())
		p *= 0.1;

	return Min(p, 0.6);
}

bool
someone_roll(double p)
{
	return someone_rng_double(&someone_rng) < p;
}
