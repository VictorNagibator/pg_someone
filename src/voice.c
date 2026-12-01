/*
 * voice.c — how it talks.
 *
 * Messages are plain NOTICEs. Late in a session, at higher intensity, some
 * Latin letters are quietly swapped for Cyrillic look-alikes: the text reads
 * the same, but you can no longer grep for it.
 */
#include "pg_someone.h"

#include "lib/stringinfo.h"
#include "mb/pg_wchar.h"

const char *
someone_pick(const char *const *lines, int n)
{
	return lines[pg_prng_uint64_range(&someone_rng, 0, n - 1)];
}

static double
corruption_level(void)
{
	double		lvl;

	if (someone_intensity < 2 || someone.n_queries < 40)
		return 0.0;
	lvl = (someone.n_queries - 40) / 600.0;
	if (someone_intensity == 3)
		lvl *= 2.0;
	return Min(lvl, 0.35);
}

static const char *
lookalike(char c)
{
	switch (c)
	{
		case 'a': return "\xd0\xb0";	/* U+0430 */
		case 'c': return "\xd1\x81";	/* U+0441 */
		case 'e': return "\xd0\xb5";	/* U+0435 */
		case 'i': return "\xd1\x96";	/* U+0456 */
		case 'o': return "\xd0\xbe";	/* U+043E */
		case 'p': return "\xd1\x80";	/* U+0440 */
		case 'x': return "\xd1\x85";	/* U+0445 */
		case 'y': return "\xd1\x83";	/* U+0443 */
		default: return NULL;
	}
}

char *
someone_corrupt(const char *s)
{
	double		lvl = corruption_level();
	StringInfoData buf;

	/* Only when both ends speak UTF-8; otherwise the conversion would fail. */
	if (s == NULL || lvl <= 0.0 ||
		GetDatabaseEncoding() != PG_UTF8 || pg_get_client_encoding() != PG_UTF8)
		return (char *) s;

	initStringInfo(&buf);
	for (; *s; s++)
	{
		const char *alt = lookalike(*s);

		if (alt && someone_roll(lvl))
			appendStringInfoString(&buf, alt);
		else
			appendStringInfoChar(&buf, *s);

		/* At full intensity, very rarely, something bleeds through. */
		if (someone_intensity == 3 && *s != ' ' && someone_roll(lvl / 40.0))
			appendStringInfoString(&buf, "\xcc\xb7");	/* U+0337 */
	}
	return buf.data;
}

void
someone_say(const char *msg, const char *detail, const char *hint)
{
	msg = someone_corrupt(msg);
	detail = someone_corrupt(detail);
	hint = someone_corrupt(hint);

	ereport(NOTICE,
			errmsg_internal("%s", msg),
			detail ? errdetail_internal("%s", detail) : 0,
			hint ? errhint("%s", hint) : 0);
	someone.said = true;
}

void
someone_sayf(const char *hint, const char *fmt,...)
{
	StringInfoData buf;

	initStringInfo(&buf);
	for (;;)
	{
		va_list		args;
		int			needed;

		va_start(args, fmt);
		needed = appendStringInfoVA(&buf, fmt, args);
		va_end(args);
		if (needed == 0)
			break;
		enlargeStringInfo(&buf, needed);
	}
	someone_say(buf.data, NULL, hint);
}
