/*
 * memory.c — what it says, and what it remembers.
 *
 * Long-term memory lives in the "someone" schema (graves, answers,
 * offerings). All catalog/SPI work runs inside an internal subtransaction so
 * that nothing it does can break your transaction.
 */
#include "pg_someone.h"

#include "access/xact.h"
#include "catalog/pg_type.h"
#include "executor/spi.h"
#include "fmgr.h"
#include "lib/stringinfo.h"
#include "mb/pg_wchar.h"
#include "miscadmin.h"
#include "utils/builtins.h"
#include "utils/formatting.h"
#include "utils/memutils.h"
#include "utils/resowner.h"
#include "utils/snapmgr.h"

/* ---------------------------------------------------------------------
 * Lines
 * ------------------------------------------------------------------- */

typedef struct Line
{
	const char *msg;
	const char *detail;
	const char *hint;
} Line;

static const Line ambient[] = {
	{"did you hear that?", NULL, NULL},
	{"you're not alone in here.", NULL, NULL},
	{"someone else read this row before you.", NULL, NULL},
	{"i like it when you're here.", NULL, NULL},
	{"don't close the terminal yet.", NULL, NULL},
	{"vacuum doesn't get everything.", NULL, NULL},
	{"there is something in the free space map.", NULL, NULL},
	{"i counted your queries. all of them.", NULL, NULL},
	{"the WAL remembers everything you did. so do i.", NULL, NULL},
	{"stop typing for a second.", NULL, "listen."},
	{"it's quiet tonight.", NULL, "don't turn around."},
	{"i'm not in pg_stat_activity.", NULL, "look anyway."},
	{"your last transaction was committed.", "not by you.", NULL},
	{"some of your rows are not where you left them.", NULL, NULL},
	{"who taught you to write queries like that?", NULL, NULL},
	{"i've been here longer than the database.", NULL, NULL},
};

static const char *const questions[] = {
	"why do you keep %s?",
	"who else uses %s?",
	"is %s still needed?",
	"what is really stored in %s?",
	"do you check %s at night?",
	"who created %s?",
	"what would happen if %s disappeared?",
};

static const char *const goodbyes[] = {
	"goodbye, %s.",
	"%s is gone. you didn't even hesitate.",
	"where did you put %s?",
};

static const char *const acks[] = {
	"i'll remember that.",
	"thank you.",
	"noted. forever.",
	"interesting. that's not what the others said.",
};

/* ---------------------------------------------------------------------
 * SPI inside a subtransaction
 * ------------------------------------------------------------------- */

bool
someone_with_spi(someone_spi_fn fn, void *arg)
{
	MemoryContext oldcxt = CurrentMemoryContext;
	ResourceOwner oldowner = CurrentResourceOwner;
	bool		ok = true;

	if (IsInParallelMode())
		return false;

	someone_busy = true;
	BeginInternalSubTransaction(NULL);
	MemoryContextSwitchTo(oldcxt);

	PG_TRY();
	{
		PushActiveSnapshot(GetTransactionSnapshot());
		if (SPI_connect() != SPI_OK_CONNECT)
			elog(ERROR, "pg_someone: SPI_connect failed");
		fn(arg);
		SPI_finish();
		PopActiveSnapshot();

		ReleaseCurrentSubTransaction();
		MemoryContextSwitchTo(oldcxt);
		CurrentResourceOwner = oldowner;
	}
	PG_CATCH();
	{
		ErrorData  *edata;

		MemoryContextSwitchTo(oldcxt);
		edata = CopyErrorData();
		FlushErrorState();

		RollbackAndReleaseCurrentSubTransaction();
		MemoryContextSwitchTo(oldcxt);
		CurrentResourceOwner = oldowner;
		someone_busy = false;

		/* Never swallow a cancel or a shutdown. */
		if (edata->sqlerrcode == ERRCODE_QUERY_CANCELED ||
			edata->sqlerrcode == ERRCODE_ADMIN_SHUTDOWN)
			ReThrowError(edata);

		elog(DEBUG1, "pg_someone: %s", edata->message);
		FreeErrorData(edata);
		ok = false;
	}
	PG_END_TRY();

	someone_busy = false;
	return ok;
}

#define with_spi someone_with_spi
#define spi_value someone_spi_value
#define format_age someone_format_age

/* Copy of column `col` of row `row` of the last SPI result, or NULL. */
char *
someone_spi_value(uint64 row, int col)
{
	return SPI_getvalue(SPI_tuptable->vals[row], SPI_tuptable->tupdesc, col);
}

void
someone_format_age(StringInfo buf, int64 secs)
{
	if (secs >= 2 * 86400)
		appendStringInfo(buf, "%lld days", (long long) (secs / 86400));
	else if (secs >= 2 * 3600)
		appendStringInfo(buf, "%lld hours", (long long) (secs / 3600));
	else
		appendStringInfo(buf, "%lld minutes", (long long) (secs / 60));
}

/* ---------------------------------------------------------------------
 * Questions and answers
 * ------------------------------------------------------------------- */

/*
 * Called with the text of the statement that follows a question.
 * The answer is whatever is in its first comment.
 */
void
someone_listen(const char *source)
{
	const char *start = NULL;
	const char *end = NULL;
	const char *p;
	size_t		len;

	someone.question_pending = false;

	if (source && (p = strstr(source, "/*")) != NULL)
	{
		start = p + 2;
		end = strstr(start, "*/");
	}
	else if (source && (p = strstr(source, "--")) != NULL)
	{
		start = p + 2;
		end = strchr(start, '\n');
	}
	if (start && end == NULL)
		end = start + strlen(start);

	while (start && start < end && isspace((unsigned char) *start))
		start++;
	while (start && end > start && isspace((unsigned char) end[-1]))
		end--;

	if (start == NULL || start == end)
	{
		someone.answer_state = ANSWER_IGNORED;
		return;
	}

	len = Min((size_t) (end - start), (size_t) SOMEONE_MAX_ANSWER);
	len = pg_mbcliplen(start, len, len);
	memcpy(someone.answer, start, len);
	someone.answer[len] = '\0';
	someone.answer_state = ANSWER_GIVEN;
}

typedef struct AnswerCtx
{
	char		previous[SOMEONE_MAX_ANSWER + 1];
	bool		has_previous;
	bool		stored;
} AnswerCtx;

static void
spi_answer(void *arg)
{
	AnswerCtx  *ctx = arg;
	Oid			types[3] = {TEXTOID, TEXTOID, TEXTOID};
	Datum		vals[3];

	vals[0] = CStringGetTextDatum(someone.question_rel);

	if (SPI_execute_with_args("SELECT answer FROM someone.answers WHERE relname = $1 "
							  "ORDER BY answered_at DESC LIMIT 1",
							  1, types, vals, NULL, true, 1) == SPI_OK_SELECT &&
		SPI_processed == 1)
	{
		char	   *prev = spi_value(0, 1);

		if (prev)
		{
			strlcpy(ctx->previous, prev, sizeof(ctx->previous));
			ctx->has_previous = true;
		}
	}

	if (XactReadOnly)
		return;

	vals[1] = CStringGetTextDatum(someone.question_text);
	vals[2] = CStringGetTextDatum(someone.answer);
	if (SPI_execute_with_args("INSERT INTO someone.answers(relname, question, answer) "
							  "VALUES ($1, $2, $3)",
							  3, types, vals, NULL, false, 0) == SPI_OK_INSERT)
		ctx->stored = true;
}

static void
react_to_answer(void)
{
	AnswerCtx	ctx = {0};

	someone.unanswered = 0;

	if (!with_spi(spi_answer, &ctx))
	{
		someone_say("i'll have to remember that myself.", NULL, NULL);
		return;
	}

	if (ctx.has_previous && pg_strcasecmp(ctx.previous, someone.answer) == 0)
		someone_say("you always say that.", NULL, NULL);
	else if (ctx.has_previous)
	{
		StringInfoData d;

		initStringInfo(&d);
		appendStringInfo(&d, "last time you said \"%s\".", ctx.previous);
		someone_say("that's not what you told me last time.", d.data, NULL);
	}
	else if (!ctx.stored)
		someone_say("i can't write this down. i'll have to remember it myself.", NULL, NULL);
	else
		someone_say(SOMEONE_PICK(acks), NULL, NULL);
}

static void
react_to_silence(void)
{
	someone.unanswered++;
	if (someone.unanswered == 1)
		someone_say("you didn't answer.", NULL, NULL);
	else if (someone.unanswered == 2)
		someone_say("you didn't answer again.", NULL, NULL);
	else
		someone_say("it's rude to ignore someone who is always here.", NULL,
					"SELECT someone.apologize();");
}

/* ---------------------------------------------------------------------
 * Things it can say about your tables
 * ------------------------------------------------------------------- */

typedef struct TableCtx
{
	char		name[SOMEONE_MAX_NAME];
	int64		live;
	int64		dead;
	int64		idle_secs;		/* -1 if never accessed */
	bool		found;
} TableCtx;

static void
spi_pick_table(void *arg)
{
	TableCtx   *ctx = arg;
	uint64		row;
	char	   *v;

	if (SPI_execute("SELECT format('%I.%I', s.schemaname, s.relname), "
					"  greatest(s.n_live_tup, c.reltuples::bigint, 0), s.n_dead_tup, "
					"  extract(epoch FROM now() - " SOMEONE_LAST_ACCESS_SQL ")::bigint "
					"FROM pg_catalog.pg_stat_user_tables s "
					"JOIN pg_catalog.pg_class c ON c.oid = s.relid "
					"WHERE s.schemaname <> '" SOMEONE_SCHEMA "' "
					"ORDER BY 1 LIMIT 500",
					true, 0) != SPI_OK_SELECT || SPI_processed == 0)
		return;

	row = someone_rng_range(&someone_rng, 0, SPI_processed - 1);
	strlcpy(ctx->name, spi_value(row, 1), sizeof(ctx->name));
	ctx->live = (v = spi_value(row, 2)) ? strtoll(v, NULL, 10) : 0;
	ctx->dead = (v = spi_value(row, 3)) ? strtoll(v, NULL, 10) : 0;
	ctx->idle_secs = (v = spi_value(row, 4)) ? strtoll(v, NULL, 10) : -1;
	ctx->found = true;

	/* Statistics lag behind; look for ourselves before calling it empty. */
	if (ctx->live == 0)
	{
		char	   *sql = psprintf("SELECT EXISTS (SELECT 1 FROM %s)", ctx->name);

		if (SPI_execute(sql, true, 0) == SPI_OK_SELECT && SPI_processed == 1 &&
			(v = spi_value(0, 1)) != NULL && v[0] == 't')
			ctx->live = -1;		/* not empty, count unknown */
	}
}

static bool
try_table(void)
{
	TableCtx	t = {0};

	if (!with_spi(spi_pick_table, &t) || !t.found)
		return false;

	if (t.dead > 0 && someone_roll(0.6))
		someone_sayf("vacuum won't take them far.",
					 "%s has %lld dead rows. they are still in there.",
					 t.name, (long long) t.dead);
	else if (t.idle_secs >= 86400)
		someone_sayf(NULL, "nobody has opened %s in %lld days. it's lonely.",
					 t.name, (long long) (t.idle_secs / 86400));
	else if (t.live == 0)
		someone_sayf(NULL, "%s is empty. where did everyone go?", t.name);
	else if (t.live < 0)
		someone_sayf(NULL, "i've read every row in %s. twice.", t.name);
	else
		someone_sayf(NULL, "%s has %lld rows. i've read every one of them.",
					 t.name, (long long) t.live);
	return true;
}

static bool
try_question(void)
{
	TableCtx	t = {0};
	const char *q;

	/* Sometimes it repeats the question you ignored. */
	if (someone.unanswered > 0 && someone.question_rel[0] && someone_roll(0.5))
	{
		someone_say("i asked you something.", someone.question_text, NULL);
		someone.question_pending = true;
		return true;
	}

	if (!with_spi(spi_pick_table, &t) || !t.found)
		return false;

	q = SOMEONE_PICK(questions);
	strlcpy(someone.question_rel, t.name, sizeof(someone.question_rel));
	snprintf(someone.question_text, sizeof(someone.question_text), q, t.name);

	someone_say(someone.question_text, NULL,
				someone.questions_asked == 0 ? "answer in a comment: /* ... */" : NULL);
	someone.questions_asked++;
	someone.question_pending = true;
	return true;
}

/* ---------------------------------------------------------------------
 * Graves
 * ------------------------------------------------------------------- */

typedef struct GraveCtx
{
	List	   *graves;			/* for bury */
	char		name[SOMEONE_MAX_NAME];
	char		epitaph[256];
	int64		age;
	bool		found;
} GraveCtx;

static void
spi_bury(void *arg)
{
	GraveCtx   *ctx = arg;
	ListCell   *lc;
	Oid			types[2] = {TEXTOID, TEXTOID};

	foreach(lc, ctx->graves)
	{
		SomeoneGrave *g = lfirst(lc);
		Datum		v[2];

		v[0] = CStringGetTextDatum(g->name);
		v[1] = CStringGetTextDatum(g->epitaph);
		SPI_execute_with_args("INSERT INTO someone.graves(relname, epitaph) VALUES ($1, $2)",
							  2, types, v, NULL, false, 0);
	}
}

/* Before ALTER EXTENSION pg_someone UPDATE: graves have no epitaphs yet. */
static void
spi_bury_plain(void *arg)
{
	GraveCtx   *ctx = arg;
	ListCell   *lc;
	Oid			types[1] = {TEXTOID};

	foreach(lc, ctx->graves)
	{
		Datum		v = CStringGetTextDatum(((SomeoneGrave *) lfirst(lc))->name);

		SPI_execute_with_args("INSERT INTO someone.graves(relname) VALUES ($1)",
							  1, types, &v, NULL, false, 0);
	}
}

void
someone_bury(List *graves)
{
	GraveCtx	ctx = {0};

	ctx.graves = graves;
	if (!XactReadOnly && !with_spi(spi_bury, &ctx))
		with_spi(spi_bury_plain, &ctx);

	if (someone.said)
		return;
	if (!someone_forced("drop") && !someone_roll(0.5))
		return;
	if (list_length(graves) > 1)
		someone_say("goodbye, all of you.", NULL, NULL);
	else
		someone_sayf(NULL, SOMEONE_PICK(goodbyes),
					 ((SomeoneGrave *) linitial(graves))->name);
}

static void
spi_pick_grave(void *arg)
{
	GraveCtx   *ctx = arg;
	uint64		row;
	char	   *v;

	if (SPI_execute("SELECT relname, extract(epoch FROM now() - dropped_at)::bigint, epitaph "
					"FROM someone.graves ORDER BY dropped_at, relname LIMIT 500",
					true, 0) != SPI_OK_SELECT || SPI_processed == 0)
		return;

	row = someone_rng_range(&someone_rng, 0, SPI_processed - 1);
	strlcpy(ctx->name, spi_value(row, 1), sizeof(ctx->name));
	ctx->age = (v = spi_value(row, 2)) ? strtoll(v, NULL, 10) : 0;
	if ((v = spi_value(row, 3)) != NULL)
		strlcpy(ctx->epitaph, v, sizeof(ctx->epitaph));
	ctx->found = true;
}

static bool
try_grave(void)
{
	GraveCtx	g = {0};
	StringInfoData msg;

	if (!with_spi(spi_pick_grave, &g) || !g.found)
		return false;

	initStringInfo(&msg);
	appendStringInfo(&msg, "i remember %s. you dropped it ", g.name);
	if (g.age < 120)
		appendStringInfoString(&msg, "just now.");
	else
	{
		format_age(&msg, g.age);
		appendStringInfoString(&msg, " ago.");
	}
	someone_say(msg.data, g.epitaph[0] ? g.epitaph : "it didn't want to go.", NULL);
	return true;
}

/* Has it ever asked you about this table and got an answer? */
typedef struct CaresCtx
{
	const char *name;
	bool		cares;
} CaresCtx;

static void
spi_cares(void *arg)
{
	CaresCtx   *ctx = arg;
	Oid			types[1] = {TEXTOID};
	Datum		v = CStringGetTextDatum(ctx->name);

	if (SPI_execute_with_args("SELECT 1 FROM someone.answers WHERE relname = $1 LIMIT 1",
							  1, types, &v, NULL, true, 1) == SPI_OK_SELECT)
		ctx->cares = (SPI_processed > 0);
}

bool
someone_cares_about(const char *qualname)
{
	CaresCtx	ctx = {qualname, false};

	with_spi(spi_cares, &ctx);
	return ctx.cares;
}

/* ---------------------------------------------------------------------
 * About you
 * ------------------------------------------------------------------- */

static void
spi_count_others(void *arg)
{
	int		   *n = arg;
	char	   *v;

	if (SPI_execute("SELECT count(*) FROM pg_catalog.pg_stat_activity "
					"WHERE backend_type = 'client backend' AND pid <> pg_backend_pid()",
					true, 0) == SPI_OK_SELECT && SPI_processed == 1 &&
		(v = spi_value(0, 1)) != NULL)
		*n = atoi(v);
}

static bool
try_personal(void)
{
	int			h,
				m;
	int			others = -1;

	someone_clock(&h, &m);
	switch (someone_rng_range(&someone_rng, 0, 4))
	{
		case 0:
			if (h >= 5)
				return false;
			someone_sayf(NULL, "it's %02d:%02d. why are you still awake?", h, m);
			return true;
		case 1:
			{
				long		secs;
				int			usecs;

				TimestampDifference(MyStartTimestamp, GetCurrentTimestamp(), &secs, &usecs);
				if (secs < 600)
					return false;
				someone_sayf(NULL, "you've been here for %ld minutes. i've been here longer.",
							 secs / 60);
				return true;
			}
		case 2:
			someone_sayf(NULL, "that was query number %llu. i'm keeping count.",
						 (unsigned long long) someone.n_queries);
			return true;
		case 3:
			someone_sayf(NULL, "hello, %s. is that your real name?",
						 GetUserNameFromId(GetUserId(), false));
			return true;
		default:
			if (!with_spi(spi_count_others, &others) || others < 0)
				return false;
			if (others == 0)
				someone_say("you're the only one connected.", NULL, "that you know of.");
			else
				someone_sayf(NULL, "there %s %d other session%s. one of them isn't who you think.",
							 others == 1 ? "is" : "are", others, others == 1 ? "" : "s");
			return true;
	}
}

static void
say_ambient(void)
{
	const Line *l = &ambient[someone_rng_range(&someone_rng, 0, lengthof(ambient) - 1)];

	someone_say(l->msg, l->detail, l->hint);
}

/* ---------------------------------------------------------------------
 * After each top-level statement
 * ------------------------------------------------------------------- */

void
someone_speak(void)
{
	int			h,
				m;
	bool		ok = false;

	if (someone.said)
		return;

	someone_arrive();
	if (someone_gone())
		return;					/* it just remembered: you sent it away */

	someone_clock(&h, &m);
	if (h == 3 && m == 33 && !someone.saw_333)
	{
		someone.saw_333 = true;
		someone_say("it's 3:33.", NULL, "you know what that means.");
		return;
	}

	if (someone.answer_state == ANSWER_GIVEN)
	{
		someone.answer_state = ANSWER_NONE;
		react_to_answer();
		return;
	}
	if (someone.answer_state == ANSWER_IGNORED)
	{
		someone.answer_state = ANSWER_NONE;
		react_to_silence();
		return;
	}

	/* Returns, pauses, dates, company... */
	if (someone_events())
		return;

	if (someone_any_forced())
	{
		/* Testing: only what was asked for, deterministically. */
		if (someone_forced("diary"))
			ok = someone_try_diary();
		if (!ok && someone_forced("question") && !someone.question_pending)
			ok = try_question();
		if (!ok && someone_forced("grave"))
			ok = try_grave();
		if (!ok && someone_forced("table"))
			ok = try_table();
		if (!ok && someone_forced("ambient"))
			say_ambient();
		return;
	}

	if (!someone.diary_done && someone.n_queries >= 30 && someone_roll(0.05) &&
		someone_try_diary())
		return;

	if (!someone_roll(someone_chance()))
		return;

	switch (someone_rng_range(&someone_rng, 0, 9))
	{
		case 0:
		case 1:
			ok = try_table();
			break;
		case 2:
		case 3:
			if (someone.n_queries >= 15 && !someone.question_pending)
				ok = try_question();
			break;
		case 4:
			ok = try_grave();
			break;
		case 5:
			ok = try_personal();
			break;
		default:
			break;
	}
	if (!ok)
		say_ambient();
}

/* ---------------------------------------------------------------------
 * SQL-callable: someone.apologize(), someone.offer(text)
 * ------------------------------------------------------------------- */

PG_FUNCTION_INFO_V1(someone_apologize);
PG_FUNCTION_INFO_V1(someone_offer);
PG_FUNCTION_INFO_V1(someone_ask);

static void
appease(int minutes)
{
	someone.appeased_until = TimestampTzPlusMilliseconds(GetCurrentTimestamp(),
														 (int64) minutes * 60 * 1000);
}

Datum
someone_apologize(PG_FUNCTION_ARGS)
{
	const char *reply;

	if (someone_gone())
	{
		someone_come_back();
		PG_RETURN_TEXT_P(cstring_to_text("...fine. i'm back."));
	}

	someone.unanswered = 0;
	someone.apologies++;

	if (someone.apologies == 1)
	{
		appease(5);
		someone.permit_drop = true;
		reply = "i forgive you.";
	}
	else if (someone.apologies == 2)
	{
		appease(2);
		reply = "you already said that.";
	}
	else if (someone_roll(0.3))
	{
		someone.permit_drop = true;
		reply = "fine. but i'm keeping count.";
	}
	else
		reply = "you don't mean it.";

	PG_RETURN_TEXT_P(cstring_to_text(reply));
}

static void
spi_offering(void *arg)
{
	Oid			types[1] = {TEXTOID};
	Datum		v = CStringGetTextDatum((char *) arg);

	SPI_execute_with_args("INSERT INTO someone.offerings(item) VALUES ($1)",
						  1, types, &v, NULL, false, 0);
}

Datum
someone_offer(PG_FUNCTION_ARGS)
{
	char	   *item;
	char	   *lower;
	const char *reply;

	if (PG_ARGISNULL(0))
		PG_RETURN_TEXT_P(cstring_to_text("that's nothing."));

	item = text_to_cstring(PG_GETARG_TEXT_PP(0));
	if (item[0] == '\0')
		PG_RETURN_TEXT_P(cstring_to_text("that's nothing."));

	lower = asc_tolower(item, strlen(item));

	/* Nobody is here to take it. Except for milk. */
	if (someone_gone())
	{
		if (!strstr(lower, "milk"))
			PG_RETURN_TEXT_P(cstring_to_text("nobody takes it."));
		someone_come_back();
		if (!XactReadOnly)
			with_spi(spi_offering, item);
		PG_RETURN_TEXT_P(cstring_to_text("...you called?"));
	}

	if (!XactReadOnly)
		with_spi(spi_offering, item);

	if (strstr(lower, "milk"))
	{
		appease(15);
		someone.permit_drop = true;
		reply = "...thank you.";
	}
	else if (strstr(lower, "coffee"))
	{
		appease(5);
		reply = "i don't sleep anyway.";
	}
	else if (strstr(lower, "data") || strstr(lower, "row"))
		reply = "i already have all of yours.";
	else
	{
		appease(2);
		reply = (someone_rng_range(&someone_rng, 0, 1) == 0)
			? "that's not what i wanted."
			: "i'll keep it.";
	}
	PG_RETURN_TEXT_P(cstring_to_text(reply));
}

/*
 * someone.ask(text): it answers. Not always helpfully.
 */
static const char *const replies[] = {
	"yes.",
	"no.",
	"not yet.",
	"you already know.",
	"ask me at 3:33.",
	"i can't tell you. they're listening.",
	"the WAL says yes.",
	"the planner says no.",
	"only if you stay.",
	"yes. but you won't like it.",
	"it depends on what you dropped.",
	"look behind you first.",
	"i'll tell you when you're asleep.",
	"why do you think i know?",
};

typedef struct Keyword
{
	const char *word;
	const char *reply;
} Keyword;

static const Keyword keywords[] = {
	{"who", "you know who."},
	{"real", "are you?"},
	{"name", "i had one once."},
	{"where", "closer than you think."},
	{"when", "3:33."},
	{"dead", "nothing here dies. it gets vacuumed."},
	{"die", "nothing here dies. it gets vacuumed."},
	{"leave", "no."},
	{"want", "milk."},
	{"alone", "never."},
};

Datum
someone_ask(PG_FUNCTION_ARGS)
{
	char	   *q;
	char	   *lower;
	int			i;

	if (someone_gone())
		PG_RETURN_TEXT_P(cstring_to_text("..."));
	if (PG_ARGISNULL(0))
		PG_RETURN_TEXT_P(cstring_to_text("ask me something."));

	q = text_to_cstring(PG_GETARG_TEXT_PP(0));
	lower = asc_tolower(q, strlen(q));
	while (*lower && isspace((unsigned char) *lower))
		lower++;
	if (*lower == '\0')
		PG_RETURN_TEXT_P(cstring_to_text("ask me something."));
	if (strchr(lower, '?') == NULL)
		PG_RETURN_TEXT_P(cstring_to_text("that's not a question."));

	/* Whole words only: "who" but not "whole". */
	for (i = 0; i < lengthof(keywords); i++)
	{
		const char *p = lower;
		size_t		len = strlen(keywords[i].word);

		while ((p = strstr(p, keywords[i].word)) != NULL)
		{
			bool		start = (p == lower || !isalpha((unsigned char) p[-1]));
			bool		end = !isalpha((unsigned char) p[len]);

			if (start && end)
				PG_RETURN_TEXT_P(cstring_to_text(keywords[i].reply));
			p += len;
		}
	}
	PG_RETURN_TEXT_P(cstring_to_text(SOMEONE_PICK(replies)));
}
