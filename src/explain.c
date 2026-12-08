/*
 * explain.c — a node nobody planned.
 *
 * EXPLAIN sends its text plan to the client one line per row. We wrap that
 * DestReceiver and, at the end of the plan tree (before "Planning Time:" and
 * friends), add one more child to the top node:
 *
 *	 ->  Someone Scan on you  (cost=0.00..0.00 rows=1 width=0)
 *		   Filter: (awake = true)
 *
 * Only the text that is shown changes; the plan, the query and its results
 * do not. Other formats (JSON, XML, YAML) are left alone.
 */
#include "pg_someone.h"

#include "catalog/pg_type.h"
#include "commands/defrem.h"
#include "executor/tuptable.h"
#include "utils/builtins.h"

typedef struct SomeoneDest
{
	DestReceiver pub;
	DestReceiver *inner;
	bool		costs;
	bool		analyze;
	bool		inserted;
	int			lines;
} SomeoneDest;

static const char *const filters[] = {
	"Filter: (awake = true)",
	"Filter: (alone = false)",
	"Filter: (watching IS NOT NULL)",
	"Join Filter: (you.pid = pg_backend_pid())",
	"Index Cond: (behind = you)",
};

static bool
send_line(SomeoneDest *d, TupleTableSlot *slot, const char *line)
{
	ExecClearTuple(slot);
	slot->tts_values[0] = CStringGetTextDatum(line);
	slot->tts_isnull[0] = false;
	ExecStoreVirtualTuple(slot);
	return d->inner->receiveSlot(slot, d->inner);
}

static bool
send_ours(SomeoneDest *d, TupleTableSlot *slot)
{
	StringInfoData node;
	char	   *filter;

	d->inserted = true;

	initStringInfo(&node);
	appendStringInfoString(&node, "  ->  Someone Scan on you");
	if (d->costs)
		appendStringInfoString(&node, "  (cost=0.00..0.00 rows=1 width=0)");
	if (d->analyze)
		appendStringInfoString(&node, " (never executed)");

	filter = psprintf("        %s", SOMEONE_PICK(filters));
	return send_line(d, slot, someone_corrupt(node.data)) &&
		send_line(d, slot, someone_corrupt(filter));
}

static bool
someone_receive(TupleTableSlot *slot, DestReceiver *self)
{
	SomeoneDest *d = (SomeoneDest *) self;

	/* Plan lines are indented; the summary after the tree ("Planning Time:",
	 * "Execution Time:", "JIT:", ...) is not. */
	if (!d->inserted && d->lines > 0)
	{
		bool		isnull;
		Datum		v;

		slot_getallattrs(slot);
		v = slot_getattr(slot, 1, &isnull);
		if (!isnull)
		{
			char	   *line = TextDatumGetCString(v);

			if (line[0] != ' ' && line[0] != '\0')
			{
				/* send_ours reuses the slot: keep the summary line */
				char	   *keep = line;

				if (!send_ours(d, slot))
					return false;
				d->lines++;
				return send_line(d, slot, keep);
			}
		}
	}
	d->lines++;
	return d->inner->receiveSlot(slot, d->inner);
}

static void
someone_startup(DestReceiver *self, int operation, TupleDesc typeinfo)
{
	SomeoneDest *d = (SomeoneDest *) self;

	d->inner->rStartup(d->inner, operation, typeinfo);
}

static void
someone_shutdown(DestReceiver *self)
{
	SomeoneDest *d = (SomeoneDest *) self;

	/* No summary lines: the tree ran to the end. */
	if (!d->inserted && d->lines > 0)
	{
		TupleTableSlot *slot = MakeSingleTupleTableSlot(
			CreateTemplateTupleDesc(1), &TTSOpsVirtual);

		TupleDescInitEntry(slot->tts_tupleDescriptor, 1, "QUERY PLAN", TEXTOID, -1, 0);
		(void) send_ours(d, slot);
		ExecDropSingleTupleTableSlot(slot);
	}
	d->inner->rShutdown(d->inner);
}

/* The inner receiver belongs to the portal, which destroys it itself. */
static void
someone_destroy(DestReceiver *self)
{
}

DestReceiver *
someone_explain_dest(DestReceiver *inner, List *options)
{
	SomeoneDest *d;
	ListCell   *lc;
	bool		costs = true;
	bool		analyze = false;

	foreach(lc, options)
	{
		DefElem    *opt = lfirst_node(DefElem, lc);

		if (strcmp(opt->defname, "format") == 0 &&
			strcmp(defGetString(opt), "text") != 0)
			return inner;
		else if (strcmp(opt->defname, "costs") == 0)
			costs = defGetBoolean(opt);
		else if (strcmp(opt->defname, "analyze") == 0)
			analyze = defGetBoolean(opt);
	}

	d = palloc0(sizeof(SomeoneDest));
	d->pub.receiveSlot = someone_receive;
	d->pub.rStartup = someone_startup;
	d->pub.rShutdown = someone_shutdown;
	d->pub.rDestroy = someone_destroy;
	d->pub.mydest = inner->mydest;
	d->inner = inner;
	d->costs = costs;
	d->analyze = analyze;
	return (DestReceiver *) d;
}
