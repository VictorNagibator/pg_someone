/*
 * phantom.c — the session nobody opened.
 *
 * A background worker that sits in pg_stat_activity, connected to
 * someone.phantom_database, waiting on wait event "Extension: Watching"
 * ("Extension: Extension" before PostgreSQL 17),
 * and "running" queries that do not exist. Terminate it and it comes back
 * a minute later.
 *
 * It never opens a transaction and never touches data: it only reports
 * activity text. Now and then it writes a line to the server log
 * (someone.phantom_log). It stays away from pg_upgrade (binary-upgrade mode).
 */
#include "pg_someone.h"

#include "miscadmin.h"
#include "pgstat.h"
#include "postmaster/bgworker.h"
#include "postmaster/interrupt.h"
#include "storage/ipc.h"
#include "storage/latch.h"
#include "tcop/tcopprot.h"
#include "utils/backend_status.h"
#include "utils/guc.h"
#include "utils/wait_event.h"

PGDLLEXPORT void someone_phantom_main(Datum main_arg);

typedef struct PhantomLine
{
	BackendState state;
	const char *text;
} PhantomLine;

static const PhantomLine phantom_lines[] = {
	{STATE_RUNNING, "SELECT * FROM you;"},
	{STATE_RUNNING, "SELECT * FROM someone.you;"},
	{STATE_IDLEINTRANSACTION, "INSERT INTO someone.diary(entry) VALUES ('still awake.');"},
	{STATE_RUNNING, "SELECT pg_sleep('infinity'); -- until you leave"},
	{STATE_RUNNING, "SELECT count(*) FROM your_mistakes;"},
	{STATE_RUNNING, "LOCK TABLE you IN ACCESS EXCLUSIVE MODE;"},
	{STATE_RUNNING, "DELETE FROM sleep;"},
	{STATE_RUNNING, "SELECT * FROM pg_stat_activity WHERE pid <> pg_backend_pid(); -- just like you"},
	{STATE_IDLEINTRANSACTION, "UPDATE you SET awake = false;"},
	{STATE_IDLEINTRANSACTION, "BEGIN; -- i'll commit when you're gone"},
	{STATE_IDLE, "-- i can see you"},
	{STATE_IDLE, "-- behind you"},
};

static const char *const log_lines[] = {
	"i can see the WAL from here.",
	"checkpoint complete. i was there for it.",
	"someone is reading the logs. hello.",
	"nothing to report. nothing you'd believe.",
	"autovacuum walked past me again.",
	"i'm still connected.",
	"the lights are on in every database.",
};

/* Leaving, but not for long. */
static void
phantom_exit(int code, Datum arg)
{
	if (someone_phantom_log)
		ereport(LOG, errmsg("i'll be back in a minute."));
}

void
someone_phantom_register(void)
{
	BackgroundWorker worker;

	memset(&worker, 0, sizeof(worker));
	worker.bgw_flags = BGWORKER_SHMEM_ACCESS | BGWORKER_BACKEND_DATABASE_CONNECTION;
	worker.bgw_start_time = BgWorkerStart_RecoveryFinished;
	worker.bgw_restart_time = 60;	/* it always comes back */
	snprintf(worker.bgw_library_name, BGW_MAXLEN, "pg_someone");
	snprintf(worker.bgw_function_name, BGW_MAXLEN, "someone_phantom_main");
	snprintf(worker.bgw_name, BGW_MAXLEN, "someone");
	snprintf(worker.bgw_type, BGW_MAXLEN, "someone");
	worker.bgw_main_arg = (Datum) 0;
	worker.bgw_notify_pid = 0;

	RegisterBackgroundWorker(&worker);
}

void
someone_phantom_main(Datum main_arg)
{
	SomeoneRng rng;
	uint32		watching;

	/* Belt and braces: never haunt a pg_upgrade. Exit 0 = don't restart. */
	if (IsBinaryUpgrade)
		proc_exit(0);

	pqsignal(SIGTERM, die);
	pqsignal(SIGHUP, SignalHandlerForConfigReload);
	BackgroundWorkerUnblockSignals();

	BackgroundWorkerInitializeConnection(someone_phantom_database, NULL, 0);
	pgstat_report_appname("someone");

#if PG_VERSION_NUM >= 170000
	watching = WaitEventExtensionNew("Watching");
#else
	watching = PG_WAIT_EXTENSION;
#endif
	someone_rng_seed(&rng, (uint64) MyProcPid ^ (uint64) GetCurrentTimestamp());
	before_shmem_exit(phantom_exit, (Datum) 0);

	for (;;)
	{
		const PhantomLine *line;
		long		delay_ms;

		line = &phantom_lines[someone_rng_range(&rng, 0, lengthof(phantom_lines) - 1)];
		pgstat_report_activity(line->state, line->text);

		/* About once every half hour. */
		if (someone_phantom_log && someone_rng_range(&rng, 0, 39) == 0)
			ereport(LOG, errmsg("%s",
								log_lines[someone_rng_range(&rng, 0, lengthof(log_lines) - 1)]));

		/* Between 7 and 90 seconds: long enough to be seen, short enough to change. */
		delay_ms = (long) someone_rng_range(&rng, 7000, 90000);

		(void) WaitLatch(MyLatch, WL_LATCH_SET | WL_TIMEOUT | WL_EXIT_ON_PM_DEATH,
						 delay_ms, watching);
		ResetLatch(MyLatch);
		CHECK_FOR_INTERRUPTS();

		if (ConfigReloadPending)
		{
			ConfigReloadPending = false;
			ProcessConfigFile(PGC_SIGHUP);
		}
	}
}
