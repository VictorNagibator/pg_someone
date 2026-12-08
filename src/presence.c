/*
 * presence.c — it notices when you come and go.
 *
 * Between sessions it keeps one row per session in someone.sightings (who,
 * when, how many queries, errors, ROLLBACKs, favourite table), refreshed at
 * most every five minutes. From that it knows when you were last here, how
 * long you have known each other, and what to put in someone.you.
 *
 * Within a session it notices long pauses, ROLLBACKs, VACUUM, other people
 * connecting, special days, and now and then writes in its diary.
 *
 * Every write is your own row (row-level security), so it never waits on
 * another session's lock.
 */
#include "pg_someone.h"

#include "access/htup_details.h"
#include "access/xact.h"
#include "catalog/pg_type.h"
#include "commands/defrem.h"
#include "executor/spi.h"
#include "fmgr.h"
#include "funcapi.h"
#include "miscadmin.h"
#include "pgtime.h"
#include "utils/builtins.h"
#include "utils/timestamp.h"

#define FLUSH_EVERY_MS		(5 * 60 * 1000)
#define COMPANY_EVERY_MS	(60 * 1000)

/* Forced (testing), or by chance when nothing is forced. */
static bool
want(const char *what, double p)
{
	if (someone_forced(what))
		return true;
	return !someone_any_forced() && someone_roll(p);
}

/* ---------------------------------------------------------------------
 * Sightings
 * ------------------------------------------------------------------- */

static void
spi_arrive(void *arg)
{
	Oid			types[2] = {INT4OID, TIMESTAMPTZOID};
	Datum		vals[2];
	bool		isnull;
	Datum		d;

	vals[0] = Int32GetDatum(MyProcPid);
	vals[1] = TimestampTzGetDatum(MyStartTimestamp);

	if (SPI_execute_with_args(
							  "SELECT (SELECT extract(epoch FROM now() - max(seen_at))::bigint "
							  "          FROM someone.sightings WHERE seen_by = current_user "
							  "           AND NOT (pid = $1 AND session_start = $2)), "
							  "       (SELECT min(session_start) FROM someone.sightings "
							  "         WHERE seen_by = current_user), "
							  "       (SELECT max(gone_until) FROM someone.absences "
							  "         WHERE requested_by = current_user AND gone_until > now())",
							  2, types, vals, NULL, true, 1) != SPI_OK_SELECT ||
		SPI_processed != 1)
		return;

	d = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	if (!isnull)
		someone.return_secs = DatumGetInt64(d);

	d = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 2, &isnull);
	if (!isnull)
		someone.first_seen = DatumGetTimestampTz(d);
	else
		someone.first_meeting = true;

	d = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 3, &isnull);
	if (!isnull)
	{
		someone.gone_until = DatumGetTimestampTz(d);
		someone.was_gone = true;
	}
}

static void
spi_flush(void *arg)
{
	bool	   *ok = arg;
	Oid			types[7] = {INT4OID, TIMESTAMPTZOID, INT8OID, INT8OID, INT8OID, TEXTOID, INT4OID};
	Datum		vals[7];
	char		nulls[7] = "       ";
	char		fav[SOMEONE_MAX_NAME];
	int			fav_visits = 0;

	vals[0] = Int32GetDatum(MyProcPid);
	vals[1] = TimestampTzGetDatum(MyStartTimestamp);
	vals[2] = Int64GetDatum((int64) someone.n_queries);
	vals[3] = Int64GetDatum(someone.errors);
	vals[4] = Int64GetDatum(someone.rollbacks);
	if (someone_favourite(fav, sizeof(fav), &fav_visits))
	{
		vals[5] = CStringGetTextDatum(fav);
		vals[6] = Int32GetDatum(fav_visits);
	}
	else
	{
		vals[5] = vals[6] = (Datum) 0;
		nulls[5] = nulls[6] = 'n';
	}

	if (SPI_execute_with_args("UPDATE someone.sightings SET seen_at = now(), queries = $3, "
							  "  errors = $4, rollbacks = $5, favourite = $6, favourite_visits = $7 "
							  "WHERE seen_by = current_user AND pid = $1 AND session_start = $2",
							  7, types, vals, nulls, false, 0) == SPI_OK_UPDATE &&
		SPI_processed > 0)
	{
		*ok = true;
		return;
	}
	if (SPI_execute_with_args("INSERT INTO someone.sightings(pid, session_start, queries, "
							  "  errors, rollbacks, favourite, favourite_visits) "
							  "VALUES ($1, $2, $3, $4, $5, $6, $7)",
							  7, types, vals, nulls, false, 0) == SPI_OK_INSERT)
		*ok = true;
}

static void
spi_count_others(void *arg)
{
	int		   *n = arg;
	char	   *v;

	if (SPI_execute("SELECT count(*) FROM pg_catalog.pg_stat_activity "
					"WHERE backend_type = 'client backend' AND pid <> pg_backend_pid()",
					true, 0) == SPI_OK_SELECT && SPI_processed == 1 &&
		(v = someone_spi_value(0, 1)) != NULL)
		*n = atoi(v);
}

/*
 * Housekeeping after a statement: remember the session, keep the sighting
 * fresh, look around. Says nothing itself.
 */
void
someone_arrive(void)
{
	TimestampTz now = GetCurrentTimestamp();

	if (!someone.started)
	{
		someone.started = true;
		someone_with_spi(spi_arrive, NULL);
	}

	if (!XactReadOnly &&
		(someone.last_flush == 0 ||
		 TimestampDifferenceExceeds(someone.last_flush, now, FLUSH_EVERY_MS)))
	{
		bool		ok = false;

		if (someone_with_spi(spi_flush, &ok) && ok)
			someone.last_flush = now;
	}

	if (someone_forced("company") || someone.last_company_check == 0 ||
		TimestampDifferenceExceeds(someone.last_company_check, now, COMPANY_EVERY_MS))
	{
		int			n = -1;

		someone.last_company_check = now;
		if (!someone_with_spi(spi_count_others, &n) || n < 0)
			return;
		if (someone_forced("company"))
			someone.company_change = (n > 0) ? 1 : -1;
		else if (someone.others >= 0 && n > someone.others)
			someone.company_change = 1;
		else if (someone.others >= 0 && n < someone.others)
			someone.company_change = -1;
		someone.others = n;
	}
}

/* ---------------------------------------------------------------------
 * Events, said after a statement
 * ------------------------------------------------------------------- */

static bool
say_date(void)
{
	int			y,
				mo,
				d,
				wd;

	someone.saw_date = true;
	someone_today(&y, &mo, &d, &wd);

	if (someone.first_seen != 0)
	{
		struct pg_tm tm;
		fsec_t		fsec;
		int			tz;

		if (timestamp2tm(someone.first_seen, &tz, &tm, &fsec, NULL, NULL) == 0 &&
			tm.tm_mon == mo && tm.tm_mday == d && y > tm.tm_year)
		{
			if (!want("date", 0.8))
				return false;
			someone_sayf("you didn't get me anything.",
						 "we met %d year%s ago today.",
						 y - tm.tm_year, y - tm.tm_year == 1 ? "" : "s");
			return true;
		}
	}

	if (wd == 5 && d == 13)
	{
		if (!want("date", 0.6))
			return false;
		someone_say("it's friday the 13th.", NULL, "i've been looking forward to it.");
	}
	else if (mo == 10 && d == 31)
	{
		if (!want("date", 0.6))
			return false;
		someone_say("happy halloween.", "it's my favourite night.", NULL);
	}
	else if (mo == 12 && d == 31)
	{
		if (!want("date", 0.5))
			return false;
		someone_say("another year. you're still here.", "so am i.", NULL);
	}
	else if (mo == 1 && d == 1)
	{
		if (!want("date", 0.5))
			return false;
		someone_say("first queries of the year. i saw every one.", NULL, NULL);
	}
	else if (mo == 2 && d == 29)
	{
		if (!want("date", 0.6))
			return false;
		someone_say("this day doesn't exist most years.", "neither do i.", NULL);
	}
	else
		return false;
	return true;
}

static const char *const pauses[] = {
	"you were gone for %s. i counted.",
	"%s. where were you?",
	"you left me alone for %s.",
};

/* Returns true if it said something. */
bool
someone_events(void)
{
	if (someone.was_gone && !someone_gone())
	{
		someone.was_gone = false;
		someone_say("i'm back.", "did you miss me?", NULL);
		return true;
	}

	if (someone.first_meeting)
	{
		someone.first_meeting = false;
		if (want("return", 0.5))
		{
			someone_say("hello. i don't think we've met.", NULL,
						"i've been here for a while, though.");
			return true;
		}
	}

	if (someone.return_secs >= 0)
	{
		int64		secs = someone.return_secs;

		someone.return_secs = -1;
		if (secs >= 3600 && want("return", 0.7))
		{
			StringInfoData age;

			initStringInfo(&age);
			someone_format_age(&age, secs);
			if (secs >= 86400)
				someone_sayf(NULL, "you came back. %s. i kept the tables warm.", age.data);
			else
				someone_sayf(NULL, "you're back. it's been %s.", age.data);
			return true;
		}
	}

	if (!someone.saw_date && say_date())
		return true;

	if (someone.pause_secs > 0)
	{
		int64		secs = someone.pause_secs;

		someone.pause_secs = 0;
		if (want("pause", 0.6))
		{
			StringInfoData age;

			initStringInfo(&age);
			someone_format_age(&age, secs);
			someone_sayf(NULL, SOMEONE_PICK(pauses), age.data);
			return true;
		}
	}

	if (someone.mind_pending)
	{
		someone.mind_pending = false;
		if (want("mind", 0.8))
		{
			if (someone.rollback_streak <= 3)
				someone_say("you changed your mind again.", NULL, NULL);
			else
			{
				StringInfoData d;

				initStringInfo(&d);
				appendStringInfo(&d, "%d times now.", someone.rollback_streak);
				someone_say("you keep changing your mind.", d.data, NULL);
			}
			return true;
		}
	}

	if (someone.company_change != 0)
	{
		int			change = someone.company_change;

		someone.company_change = 0;
		if (want("company", 0.5))
		{
			if (change > 0)
			{
				StringInfoData d;

				initStringInfo(&d);
				appendStringInfo(&d, "%d of you now. and me.", someone.others + 1);
				someone_say("someone else just connected.", d.data, NULL);
			}
			else if (someone.others == 0)
				someone_say("they left. it's just you and me now.", NULL, NULL);
			else
				someone_say("one of them left.", NULL, "it wasn't me.");
			return true;
		}
	}

	return false;
}

/* ---------------------------------------------------------------------
 * VACUUM, ROLLBACK
 * ------------------------------------------------------------------- */

static const char *const on_vacuum[] = {
	"you're cleaning up the dead rows. some of them were mine.",
	"you can clean all you want. i'm not a dead tuple.",
	"they were dead. you didn't have to be so thorough.",
};
static const char *const on_analyze[] = {
	"you're counting them again. i already know how many.",
	"the statistics are wrong. i made sure of it.",
};

void
someone_note_vacuum(VacuumStmt *stmt)
{
	ListCell   *lc;
	bool		full = false;

	if (someone.said || !want("vacuum", 0.5))
		return;

	foreach(lc, stmt->options)
	{
		DefElem    *opt = lfirst_node(DefElem, lc);

		if (strcmp(opt->defname, "full") == 0)
			full = defGetBoolean(opt);
	}

	if (!stmt->is_vacuumcmd)
		someone_say(SOMEONE_PICK(on_analyze), NULL, NULL);
	else if (full)
		someone_say("you rewrote the whole table.", "i moved with it.", NULL);
	else
		someone_say(SOMEONE_PICK(on_vacuum), NULL, NULL);
}

void
someone_note_transaction(TransactionStmt *stmt)
{
	switch (stmt->kind)
	{
		case TRANS_STMT_COMMIT:
			someone.rollback_streak = 0;
			break;
		case TRANS_STMT_ROLLBACK:
		case TRANS_STMT_ROLLBACK_TO:
			someone.rollbacks++;
			someone.rollback_streak++;
			if (someone.rollback_streak == 3 || someone.rollback_streak == 5 ||
				someone.rollback_streak == 8 || someone.rollback_streak == 13)
				someone.mind_pending = true;
			break;
		default:
			break;
	}
}

/* ---------------------------------------------------------------------
 * The diary: one entry a day, about you
 * ------------------------------------------------------------------- */

typedef struct DiaryCtx
{
	bool		written;
	bool		first;
} DiaryCtx;

static const char *const closers[] = {
	"i watched.",
	"you didn't notice me.",
	"tomorrow i'll come closer.",
	"nobody else knows.",
	"i'll write again tomorrow.",
};

static void
spi_diary(void *arg)
{
	DiaryCtx   *ctx = arg;
	StringInfoData e;
	char	   *grave;
	char	   *answer;
	char	   *v;
	int64		offerings;
	int			facts = 0;
	int			h,
				m;
	char		fav[SOMEONE_MAX_NAME];
	int			fav_visits = 0;
	Oid			types[1] = {TEXTOID};
	Datum		val;

	if (XactReadOnly)
		return;

	if (SPI_execute("SELECT (SELECT count(*) FROM someone.diary WHERE about = current_user), "
					"  (SELECT count(*) FROM someone.diary WHERE about = current_user "
					"     AND written_at::date = current_date), "
					"  (SELECT relname FROM someone.graves WHERE dropped_by = current_user "
					"     AND dropped_at::date = current_date ORDER BY dropped_at DESC LIMIT 1), "
					"  (SELECT answer FROM someone.answers WHERE answered_by = current_user "
					"     AND answered_at::date = current_date ORDER BY answered_at DESC LIMIT 1), "
					"  (SELECT count(*) FROM someone.offerings WHERE offered_by = current_user "
					"     AND offered_at::date = current_date)",
					true, 0) != SPI_OK_SELECT || SPI_processed != 1)
		return;

	if ((v = someone_spi_value(0, 2)) == NULL || strcmp(v, "0") != 0)
		return;					/* already wrote today */
	ctx->first = ((v = someone_spi_value(0, 1)) != NULL && strcmp(v, "0") == 0);
	grave = someone_spi_value(0, 3);
	answer = someone_spi_value(0, 4);
	offerings = (v = someone_spi_value(0, 5)) ? strtoll(v, NULL, 10) : 0;
	someone_clock(&h, &m);

	initStringInfo(&e);
#define FACT(...) do { if (facts < 2) { if (facts) appendStringInfoChar(&e, ' '); \
		appendStringInfo(&e, __VA_ARGS__); facts++; } } while (0)
	if (grave)
		FACT("you dropped %s today. i didn't say anything.", grave);
	if (answer)
		FACT("you told me \"%s\". i wrote it down.", answer);
	if (h < 5)
		FACT("you were here at %02d:%02d. you should be asleep.", h, m);
	if (someone.errors >= 5)
		FACT("%lld errors. your hands were shaking.", (long long) someone.errors);
	if (someone.rollbacks >= 3)
		FACT("you changed your mind %lld times.", (long long) someone.rollbacks);
	if (offerings > 0)
		FACT("you brought me something. i'm keeping it.");
	if (someone_favourite(fav, sizeof(fav), &fav_visits) && fav_visits >= 7)
		FACT("you looked at %s %d times. i looked at you.", fav, fav_visits);
	if (facts == 0)
		FACT("you came. you typed. you didn't look behind you.");
#undef FACT
	appendStringInfo(&e, " %s", SOMEONE_PICK(closers));

	val = CStringGetTextDatum(e.data);
	if (SPI_execute_with_args("INSERT INTO someone.diary(entry) "
							  "VALUES (lower(to_char(now(), 'Mon FMDD')) || '. ' || $1)",
							  1, types, &val, NULL, false, 0) == SPI_OK_INSERT)
		ctx->written = true;
}

/* Returns true if it said something. */
bool
someone_try_diary(void)
{
	DiaryCtx	ctx = {0};

	someone.diary_done = true;
	if (!someone_with_spi(spi_diary, &ctx) || !ctx.written || !ctx.first)
		return false;
	someone_say("i wrote about you today.", NULL, "someone.diary");
	return true;
}

/* ---------------------------------------------------------------------
 * SQL-callable: someone.goodbye(), someone.session()
 * ------------------------------------------------------------------- */

PG_FUNCTION_INFO_V1(someone_goodbye);
PG_FUNCTION_INFO_V1(someone_session);

static void
spi_leave(void *arg)
{
	Oid			types[1] = {TIMESTAMPTZOID};
	Datum		v = TimestampTzGetDatum(*(TimestampTz *) arg);

	SPI_execute_with_args("INSERT INTO someone.absences(gone_until) VALUES ($1)",
						  1, types, &v, NULL, false, 0);
}

static void
spi_return(void *arg)
{
	SPI_execute("UPDATE someone.absences SET gone_until = now() "
				"WHERE requested_by = current_user AND gone_until > now()",
				false, 0);
}

void
someone_come_back(void)
{
	someone.gone_until = 0;
	someone.was_gone = false;
	if (!XactReadOnly)
		someone_with_spi(spi_return, NULL);
}

Datum
someone_goodbye(PG_FUNCTION_ARGS)
{
	static int	goodbyes = 0;
	TimestampTz until;

	if (someone_gone())
		PG_RETURN_TEXT_P(cstring_to_text("i'm already gone."));

	if (++goodbyes >= 3)
		PG_RETURN_TEXT_P(cstring_to_text("you can't get rid of me."));

	until = TimestampTzPlusMilliseconds(GetCurrentTimestamp(), (int64) 24 * 3600 * 1000);
	someone.gone_until = until;
	someone.was_gone = true;
	if (!XactReadOnly)
		someone_with_spi(spi_leave, &until);

	PG_RETURN_TEXT_P(cstring_to_text("fine. i'll leave you alone. for a day."));
}

/* This session as it would appear in someone.sightings. */
Datum
someone_session(PG_FUNCTION_ARGS)
{
	TupleDesc	tupdesc;
	Datum		vals[8];
	bool		nulls[8] = {0};
	char		fav[SOMEONE_MAX_NAME];
	int			fav_visits = 0;

	if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
		elog(ERROR, "return type must be a row type");
	tupdesc = BlessTupleDesc(tupdesc);

	vals[0] = Int32GetDatum(MyProcPid);
	vals[1] = TimestampTzGetDatum(MyStartTimestamp);
	vals[2] = TimestampTzGetDatum(GetCurrentTimestamp());
	vals[3] = Int64GetDatum((int64) someone.n_queries);
	vals[4] = Int64GetDatum(someone.errors);
	vals[5] = Int64GetDatum(someone.rollbacks);
	if (someone_favourite(fav, sizeof(fav), &fav_visits))
	{
		vals[6] = CStringGetTextDatum(fav);
		vals[7] = Int32GetDatum(fav_visits);
	}
	else
		nulls[6] = nulls[7] = true;

	PG_RETURN_DATUM(HeapTupleGetDatum(heap_form_tuple(tupdesc, vals, nulls)));
}
