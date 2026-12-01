/*
 * compat.h — differences between PostgreSQL 14 … 19.
 */
#ifndef PG_SOMEONE_COMPAT_H
#define PG_SOMEONE_COMPAT_H

#include "postgres.h"

/* PG17 moved lxid into PGPROC.vxid. */
#if PG_VERSION_NUM >= 170000
#define SOMEONE_MY_LXID() (MyProc->vxid.lxid)
#else
#define SOMEONE_MY_LXID() (MyProc->lxid)
#endif

/* fmgr.h declares _PG_init only since PG16. */
#if PG_VERSION_NUM < 160000
extern PGDLLEXPORT void _PG_init(void);
#endif

/* PG15 renamed EmitWarningsOnPlaceholders. */
#if PG_VERSION_NUM < 150000
#define MarkGUCPrefixReserved(prefix) EmitWarningsOnPlaceholders(prefix)
#endif

/* PG18 dropped ExecutorRun's execute_once. */
#if PG_VERSION_NUM >= 180000
#define SOMEONE_EXECRUN_PARAMS QueryDesc *queryDesc, ScanDirection direction, uint64 count
#define SOMEONE_EXECRUN_ARGS queryDesc, direction, count
#else
#define SOMEONE_EXECRUN_PARAMS QueryDesc *queryDesc, ScanDirection direction, uint64 count, bool execute_once
#define SOMEONE_EXECRUN_ARGS queryDesc, direction, count, execute_once
#endif

/* PostgreSQL 19.0 made the JumbleState const (detected by the Makefile). */
#ifdef SOMEONE_CONST_JSTATE
typedef const struct JumbleState SomeoneJumbleState;
#else
typedef struct JumbleState SomeoneJumbleState;
#endif

/* pg_stat_user_tables.last_seq_scan / last_idx_scan appeared in PG16. */
#if PG_VERSION_NUM >= 160000
#define SOMEONE_LAST_ACCESS_SQL "greatest(s.last_seq_scan, s.last_idx_scan)"
#else
#define SOMEONE_LAST_ACCESS_SQL "NULL::timestamptz"
#endif

#endif							/* PG_SOMEONE_COMPAT_H */
