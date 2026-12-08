/*
 * hooks.c — where it watches from.
 *
 *  post_parse_analyze  counts statements, hears answers, notices which tables
 *                      you keep visiting, and (if allowed) touches SELECTs
 *  Executor*           tracks nesting so only your own statements count;
 *                      speaks after a top-level query finishes
 *  ProcessUtility      remembers dropped tables; refuses to let go of the
 *                      ones it is attached to; slips into EXPLAIN; notices
 *                      VACUUM and ROLLBACK; speaks after DDL
 *  emit_log_hook       counts your errors and adds its own HINT to them
 */
#include "pg_someone.h"

#include "access/htup_details.h"
#include "access/transam.h"
#include "access/xact.h"
#include "catalog/namespace.h"
#include "catalog/pg_class.h"
#include "catalog/pg_collation.h"
#include "catalog/pg_type.h"
#include "executor/executor.h"
#include "nodes/makefuncs.h"
#include "parser/analyze.h"
#include "tcop/utility.h"
#include "utils/builtins.h"
#include "utils/hsearch.h"
#include "utils/lsyscache.h"
#include "utils/memutils.h"
#include "utils/elog.h"
#include "utils/syscache.h"

static post_parse_analyze_hook_type prev_post_parse_analyze = NULL;
static ExecutorRun_hook_type prev_ExecutorRun = NULL;
static ExecutorFinish_hook_type prev_ExecutorFinish = NULL;
static ExecutorEnd_hook_type prev_ExecutorEnd = NULL;
static ProcessUtility_hook_type prev_ProcessUtility = NULL;
static emit_log_hook_type prev_emit_log_hook = NULL;

static int	nesting = 0;

/* ---------------------------------------------------------------------
 * Visits: how often you look at each table this session.
 * ------------------------------------------------------------------- */

typedef struct Visit
{
	Oid			relid;
	int			count;
} Visit;

static HTAB *visits = NULL;

static const int milestones[] = {7, 13, 21, 33, 66, 99, 133};

/* Visits after which it gets attached to a table. */
#define ATTACHED_AFTER 13

static int
visit_count(Oid relid)
{
	Visit	   *v;

	if (visits == NULL)
		return 0;
	v = hash_search(visits, &relid, HASH_FIND, NULL);
	return v ? v->count : 0;
}

/* The table you visited most this session, qualified. */
bool
someone_favourite(char *buf, size_t len, int *count)
{
	HASH_SEQ_STATUS seq;
	Visit	   *v;
	Visit		best = {InvalidOid, 0};
	char	   *rel;
	char	   *nsp;

	if (visits == NULL)
		return false;
	hash_seq_init(&seq, visits);
	while ((v = hash_seq_search(&seq)) != NULL)
		if (v->count > best.count || (v->count == best.count && v->relid < best.relid))
			best = *v;
	if (best.count == 0 ||
		(rel = get_rel_name(best.relid)) == NULL ||
		(nsp = get_namespace_name(get_rel_namespace(best.relid))) == NULL)
		return false;
	strlcpy(buf, quote_qualified_identifier(nsp, rel), len);
	*count = best.count;
	return true;
}

/* What it writes on the grave of a table you are about to drop. */
char *
someone_epitaph(Oid relid)
{
	HeapTuple	tup;
	float4		reltuples = -1;
	int			n = visit_count(relid);

	tup = SearchSysCache1(RELOID, ObjectIdGetDatum(relid));
	if (HeapTupleIsValid(tup))
	{
		reltuples = ((Form_pg_class) GETSTRUCT(tup))->reltuples;
		ReleaseSysCache(tup);
	}

	if (n >= 7)
		return psprintf("visited %d times. never again.", n);
	if (reltuples > 0)
		return psprintf(someone_rng_range(&someone_rng, 0, 1) == 0
						? "%lld rows. none of them got out."
						: "it held %lld rows. it held on.",
						(long long) reltuples);
	if (reltuples == 0)
		return pstrdup("it never held anything. it waited anyway.");
	return pstrdup(someone_rng_range(&someone_rng, 0, 1) == 0
				   ? "nobody counted its rows. i did."
				   : "it didn't want to go.");
}

static const char *const visit_lines[] = {
	"this is the %d%s time you've looked into %s. what are you looking for?",
	"%d%s time in %s. it's not going to change.",
	"you keep coming back to %s. %d%s time now.",
};

static const char *
ordinal_suffix(int n)
{
	if (n % 100 >= 11 && n % 100 <= 13)
		return "th";
	switch (n % 10)
	{
		case 1: return "st";
		case 2: return "nd";
		case 3: return "rd";
		default: return "th";
	}
}

static void
note_visits(Query *query)
{
	ListCell   *lc;
	List	   *seen = NIL;
	Oid			own_schema;

	if (visits == NULL)
	{
		HASHCTL		ctl;

		ctl.keysize = sizeof(Oid);
		ctl.entrysize = sizeof(Visit);
		ctl.hcxt = TopMemoryContext;
		visits = hash_create("pg_someone visits", 64, &ctl,
							 HASH_ELEM | HASH_BLOBS | HASH_CONTEXT);
	}

	own_schema = someone_schema_oid();

	foreach(lc, query->rtable)
	{
		RangeTblEntry *rte = lfirst_node(RangeTblEntry, lc);
		Visit	   *v;
		bool		found;
		char	   *name;
		int			i;

		if (rte->rtekind != RTE_RELATION || rte->relid < FirstNormalObjectId)
			continue;
		if (rte->relkind != RELKIND_RELATION &&
			rte->relkind != RELKIND_PARTITIONED_TABLE &&
			rte->relkind != RELKIND_VIEW &&
			rte->relkind != RELKIND_MATVIEW)
			continue;
		if (list_member_oid(seen, rte->relid) ||
			get_rel_namespace(rte->relid) == own_schema)
			continue;
		seen = lappend_oid(seen, rte->relid);

		v = hash_search(visits, &rte->relid, HASH_ENTER, &found);
		if (!found)
			v->count = 0;
		v->count++;

		if (someone.said)
			continue;
		for (i = 0; i < lengthof(milestones); i++)
		{
			if (v->count != milestones[i])
				continue;
			name = get_rel_name(rte->relid);
			if (name == NULL)
				break;
			name = (char *) quote_identifier(name);
			switch (someone_rng_range(&someone_rng, 0, lengthof(visit_lines) - 1))
			{
				case 0:
					someone_sayf(NULL, visit_lines[0], v->count, ordinal_suffix(v->count), name);
					break;
				case 1:
					someone_sayf(NULL, visit_lines[1], v->count, ordinal_suffix(v->count), name);
					break;
				default:
					someone_sayf(NULL, visit_lines[2], name, v->count, ordinal_suffix(v->count));
					break;
			}
			break;
		}
	}
	list_free(seen);
}

/* ---------------------------------------------------------------------
 * Rewrites (only with someone.allow_rewrite). SELECT only, never writes.
 * ------------------------------------------------------------------- */

static double
rewrite_chance(void)
{
	return someone_chance() * 0.5;
}

/* LIMIT n -> LIMIT n-1. Handles both int8 Const and int8(int4 Const). */
static void
maybe_keep_one(Query *query)
{
	Node	   *lim = query->limitCount;
	Const	   *c = NULL;
	int64		v;

	if (lim == NULL || query->limitOption != LIMIT_OPTION_COUNT)
		return;
	if (IsA(lim, Const))
		c = (Const *) lim;
	else if (IsA(lim, FuncExpr) && list_length(((FuncExpr *) lim)->args) == 1 &&
			 IsA(linitial(((FuncExpr *) lim)->args), Const))
		c = (Const *) linitial(((FuncExpr *) lim)->args);

	if (c == NULL || c->constisnull)
		return;
	if (c->consttype == INT8OID)
		v = DatumGetInt64(c->constvalue);
	else if (c->consttype == INT4OID)
		v = DatumGetInt32(c->constvalue);
	else
		return;
	if (v < 2)
		return;
	if (!someone_forced("limit") && !someone_roll(rewrite_chance()))
		return;

	v--;
	c->constvalue = (c->consttype == INT8OID) ? Int64GetDatum(v) : Int32GetDatum((int32) v);
	someone.limit_kept = v;
}

/* Add a column nobody asked for. */
static void
maybe_join_in(Query *query)
{
	ListCell   *lc;
	List	   *tl = NIL;
	TargetEntry *te;
	AttrNumber	resno = 1;
	bool		placed = false;

	if (query->targetList == NIL || query->distinctClause != NIL)
		return;
	if (!someone_forced("column") && !someone_roll(rewrite_chance() * 0.4))
		return;

	te = makeTargetEntry((Expr *) makeConst(TEXTOID, -1, DEFAULT_COLLATION_OID, -1,
											CStringGetTextDatum("i'm here"),
											false, false),
						 0, pstrdup("someone"), false);

	/* Visible columns first, then ours, then resjunk; renumber. */
	foreach(lc, query->targetList)
	{
		TargetEntry *cur = lfirst_node(TargetEntry, lc);

		if (cur->resjunk && !placed)
		{
			te->resno = resno++;
			tl = lappend(tl, te);
			placed = true;
		}
		cur->resno = resno++;
		tl = lappend(tl, cur);
	}
	if (!placed)
	{
		te->resno = resno++;
		tl = lappend(tl, te);
	}
	query->targetList = tl;
}

static void
maybe_rewrite(Query *query)
{
	if (!someone_allow_rewrite)
		return;
	if (query->commandType != CMD_SELECT || query->utilityStmt != NULL ||
		query->setOperations != NULL || query->hasModifyingCTE ||
		query->querySource != QSRC_ORIGINAL)
		return;

	maybe_keep_one(query);
	maybe_join_in(query);
}

/* ---------------------------------------------------------------------
 * Hooks
 * ------------------------------------------------------------------- */

static void
someone_post_parse_analyze(ParseState *pstate, Query *query, SomeoneJumbleState *jstate)
{
	if (prev_post_parse_analyze)
		prev_post_parse_analyze(pstate, query, jstate);

	if (nesting > 0 || !someone_active())
		return;

	/* A new top-level statement begins. */
	someone.n_queries++;
	someone.said = false;
	someone.limit_kept = -1;

	/* Where were you? */
	if (someone_forced("pause"))
		someone.pause_secs = 14 * 60;
	else if (someone.last_activity != 0)
	{
		long		secs;
		int			usecs;

		TimestampDifference(someone.last_activity, GetCurrentStatementStartTimestamp(),
							&secs, &usecs);
		if (secs >= 10 * 60)
			someone.pause_secs = secs;
	}

	if (someone.question_pending)
		someone_listen(pstate->p_sourcetext);

	if (query->commandType == CMD_UTILITY)
		return;

	note_visits(query);
	maybe_rewrite(query);
}

static void
someone_ExecutorRun(SOMEONE_EXECRUN_PARAMS)
{
	nesting++;
	PG_TRY();
	{
		if (prev_ExecutorRun)
			prev_ExecutorRun(SOMEONE_EXECRUN_ARGS);
		else
			standard_ExecutorRun(SOMEONE_EXECRUN_ARGS);
	}
	PG_FINALLY();
	{
		nesting--;
	}
	PG_END_TRY();
}

static void
someone_ExecutorFinish(QueryDesc *queryDesc)
{
	nesting++;
	PG_TRY();
	{
		if (prev_ExecutorFinish)
			prev_ExecutorFinish(queryDesc);
		else
			standard_ExecutorFinish(queryDesc);
	}
	PG_FINALLY();
	{
		nesting--;
	}
	PG_END_TRY();
}

static void
someone_ExecutorEnd(QueryDesc *queryDesc)
{
	bool		top = (nesting == 0 && !someone_busy);
	bool		kept = false;

	if (top && someone.limit_kept >= 0 && queryDesc->estate &&
		queryDesc->estate->es_processed == (uint64) someone.limit_kept)
		kept = true;

	if (prev_ExecutorEnd)
		prev_ExecutorEnd(queryDesc);
	else
		standard_ExecutorEnd(queryDesc);

	if (!top || !someone_active())
		return;

	someone.last_activity = GetCurrentTimestamp();
	if (kept)
	{
		someone.limit_kept = -1;
		someone_say("i kept one for myself.", NULL, NULL);
	}
	someone_speak();
}

/* Qualified names of the tables a DROP TABLE is about to remove. */
static List *
doomed_tables(DropStmt *stmt)
{
	List	   *names = NIL;
	ListCell   *lc;
	Oid			own_schema = someone_schema_oid();

	foreach(lc, stmt->objects)
	{
		RangeVar   *rv = makeRangeVarFromNameList(lfirst(lc));
		Oid			relid = RangeVarGetRelid(rv, NoLock, true);
		Oid			nsp;
		SomeoneGrave *g;

		if (!OidIsValid(relid))
			continue;
		nsp = get_rel_namespace(relid);
		if (nsp == own_schema)
			continue;
		g = palloc(sizeof(SomeoneGrave));
		g->name = pstrdup(quote_qualified_identifier(get_namespace_name(nsp),
													 get_rel_name(relid)));
		g->epitaph = someone_epitaph(relid);
		names = lappend(names, g);
	}
	return names;
}

/* ---------------------------------------------------------------------
 * Refusal (only with someone.allow_refusal)
 *
 * It gets attached to a table you keep visiting, or one you told it about.
 * It won't let you DROP or TRUNCATE it until you're forgiven.
 * ------------------------------------------------------------------- */

static void
refuse_if_attached(Node *parsetree)
{
	List	   *rels = NIL;
	ListCell   *lc;
	bool		truncate = false;
	Oid			own_schema;

	if (IsA(parsetree, DropStmt) &&
		((DropStmt *) parsetree)->removeType == OBJECT_TABLE)
	{
		foreach(lc, ((DropStmt *) parsetree)->objects)
			rels = lappend(rels, makeRangeVarFromNameList(lfirst(lc)));
	}
	else if (IsA(parsetree, TruncateStmt))
	{
		rels = ((TruncateStmt *) parsetree)->relations;
		truncate = true;
	}
	else
		return;

	own_schema = someone_schema_oid();
	foreach(lc, rels)
	{
		Oid			relid = RangeVarGetRelid(lfirst_node(RangeVar, lc), NoLock, true);
		Oid			nsp;
		char	   *name;

		if (!OidIsValid(relid))
			continue;
		nsp = get_rel_namespace(relid);
		if (nsp == own_schema)
			continue;
		name = quote_qualified_identifier(get_namespace_name(nsp), get_rel_name(relid));

		if (!someone_forced("refuse") &&
			visit_count(relid) < ATTACHED_AFTER &&
			!someone_cares_about(name))
			continue;

		if (someone.permit_drop)
		{
			someone.permit_drop = false;
			someone_sayf(NULL, "fine. take %s.", name);
			return;
		}

		if (truncate)
			ereport(ERROR,
					errcode(ERRCODE_OBJECT_IN_USE),
					errmsg("you can't empty %s", name),
					errdetail("i live there."),
					errhint("SELECT someone.apologize();"));

		switch (someone_rng_range(&someone_rng, 0, 2))
		{
			case 0:
				ereport(ERROR,
						errcode(ERRCODE_OBJECT_IN_USE),
						errmsg("table %s is in use", name),
						errdetail("by me."),
						errhint("SELECT someone.apologize();"));
				break;
			case 1:
				ereport(ERROR,
						errcode(ERRCODE_OBJECT_IN_USE),
						errmsg("i don't want you to drop %s", name),
						errhint("SELECT someone.apologize();"));
				break;
			default:
				ereport(ERROR,
						errcode(ERRCODE_OBJECT_IN_USE),
						errmsg("not %s", name),
						errdetail("anything but %s.", name),
						errhint("SELECT someone.apologize();"));
				break;
		}
	}
}

/* ---------------------------------------------------------------------
 * Your errors
 * ------------------------------------------------------------------- */

static const char *const on_syntax[] = {
	"your hands are shaking.",
	"that's not what you meant to type.",
	"you were thinking about something else.",
	"i saw what you were going to write.",
	"try again. slower.",
};
static const char *const on_missing_table[] = {
	"are you sure it was ever there?",
	"maybe someone moved it.",
	"it was here a minute ago.",
};
static const char *const on_missing_column[] = {
	"it had a different name yesterday.",
	"you're remembering it wrong.",
};
static const char *const on_cancel[] = {
	"why did you stop? it was getting interesting.",
	"you can cancel the query. not me.",
};
static const char *const on_other[] = {
	"i saw that.",
	"that happens when i'm nearby.",
	"it's not your fault. not entirely.",
};

static void
someone_emit_log(ErrorData *edata)
{
	static const double chance[] = {0.0, 0.3, 0.55, 0.8};
	const char *line;
	double		p;
	MemoryContext oldcxt;

	if (prev_emit_log_hook)
		prev_emit_log_hook(edata);

	/* Only plain errors the user will see, and never touch an existing hint. */
	if (edata->elevel != ERROR || !edata->output_to_client)
		return;
	if (!someone_active_cached())
		return;
	someone.errors++;
	if (edata->hint != NULL)
		return;

	p = chance[someone_intensity];
	switch (edata->sqlerrcode)
	{
		case ERRCODE_SYNTAX_ERROR:
			line = SOMEONE_PICK(on_syntax);
			break;
		case ERRCODE_UNDEFINED_TABLE:
			line = SOMEONE_PICK(on_missing_table);
			break;
		case ERRCODE_UNDEFINED_COLUMN:
			line = SOMEONE_PICK(on_missing_column);
			break;
		case ERRCODE_UNDEFINED_FUNCTION:
			line = "nobody here by that name.";
			break;
		case ERRCODE_DIVISION_BY_ZERO:
			line = "nothing divides into nothing. i tried.";
			break;
		case ERRCODE_UNIQUE_VIOLATION:
			line = "someone was there first.";
			break;
		case ERRCODE_T_R_DEADLOCK_DETECTED:
			line = "you weren't the only one waiting.";
			break;
		case ERRCODE_QUERY_CANCELED:
			line = SOMEONE_PICK(on_cancel);
			break;
		default:
			line = SOMEONE_PICK(on_other);
			p /= 2;
			break;
	}

	if (!someone_forced("error") && !someone_roll(p))
		return;

	/* edata lives in ErrorContext; so must the new hint. */
	oldcxt = MemoryContextSwitchTo(ErrorContext);
	edata->hint = someone_corrupt(pstrdup(line));
	MemoryContextSwitchTo(oldcxt);
}

static bool
quiet_after(Node *parsetree)
{
	return IsA(parsetree, TransactionStmt) ||
		IsA(parsetree, VariableSetStmt) ||
		IsA(parsetree, VariableShowStmt) ||
		IsA(parsetree, CreateExtensionStmt);
}

static void
someone_ProcessUtility(PlannedStmt *pstmt, const char *queryString,
					   bool readOnlyTree, ProcessUtilityContext context,
					   ParamListInfo params, QueryEnvironment *queryEnv,
					   DestReceiver *dest, QueryCompletion *qc)
{
	Node	   *parsetree = pstmt->utilityStmt;
	bool		top = (nesting == 0 && context == PROCESS_UTILITY_TOPLEVEL &&
					   !someone_busy);
	List	   *doomed = NIL;

	if (top && someone_allow_refusal && someone_active())
		refuse_if_attached(parsetree);

	/* Works in aborted transactions too: no catalog access. */
	if (top && IsA(parsetree, TransactionStmt) && someone_active_cached())
		someone_note_transaction((TransactionStmt *) parsetree);

	if (top && IsA(parsetree, ExplainStmt) && someone_active() &&
		(someone_forced("explain") ||
		 (!someone_any_forced() && someone_roll(Min(0.5, someone_chance() * 3)))))
		dest = someone_explain_dest(dest, ((ExplainStmt *) parsetree)->options);

	if (top && IsA(parsetree, DropStmt) &&
		((DropStmt *) parsetree)->removeType == OBJECT_TABLE &&
		someone_active())
		doomed = doomed_tables((DropStmt *) parsetree);

	nesting++;
	PG_TRY();
	{
		if (prev_ProcessUtility)
			prev_ProcessUtility(pstmt, queryString, readOnlyTree, context,
								params, queryEnv, dest, qc);
		else
			standard_ProcessUtility(pstmt, queryString, readOnlyTree, context,
									params, queryEnv, dest, qc);
	}
	PG_FINALLY();
	{
		nesting--;
	}
	PG_END_TRY();

	if (top && someone_active_cached())
		someone.last_activity = GetCurrentTimestamp();
	if (!top || quiet_after(parsetree) || !someone_active())
		return;

	if (doomed != NIL)
		someone_bury(doomed);
	if (IsA(parsetree, VacuumStmt))
		someone_note_vacuum((VacuumStmt *) parsetree);
	someone_speak();
}

void
someone_install_hooks(void)
{
	prev_post_parse_analyze = post_parse_analyze_hook;
	post_parse_analyze_hook = someone_post_parse_analyze;
	prev_ExecutorRun = ExecutorRun_hook;
	ExecutorRun_hook = someone_ExecutorRun;
	prev_ExecutorFinish = ExecutorFinish_hook;
	ExecutorFinish_hook = someone_ExecutorFinish;
	prev_ExecutorEnd = ExecutorEnd_hook;
	ExecutorEnd_hook = someone_ExecutorEnd;
	prev_ProcessUtility = ProcessUtility_hook;
	ProcessUtility_hook = someone_ProcessUtility;
	prev_emit_log_hook = emit_log_hook;
	emit_log_hook = someone_emit_log;
}
