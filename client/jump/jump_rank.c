/* Jump leaderboard and player name coloring, adapted from Q2PRO Race. */
#include "../client.h"
#include "jump.h"
#include "jump_rank.h"

#if defined(_WIN32) && defined(USE_CURL)
#include <windows.h>
#include <process.h>
#include <curl/curl.h>
#define JUMP_RANK_FETCH 1
#endif

static cvar_t *cl_rank_colors;
static rank_color_table_t *rank_table;
static char rank_query[RANK_COLOR_NAME_LIMIT + 1];
static qboolean rank_query_self;
#ifdef JUMP_RANK_FETCH
static qboolean rank_print_pending;
static qboolean rank_attempted;

#define RANK_URL "https://kex.q2jump.net/api/playerscores"

static struct
{
	HANDLE thread;
	LONG cancel;
	qboolean curl_ready;
	CURLcode result;
	long status;
	char *data;
	size_t size, capacity;
} rank_request;

static size_t CL_JumpRankReceive (char *data, size_t size, size_t count, void *unused)
{
	size_t length, capacity;
	char *buffer;

	(void)unused;
	if (size && count > (RANK_COLOR_JSON_LIMIT - rank_request.size) / size)
		return 0;
	length = size * count;
	if (!length)
		return 0;
	if (rank_request.size + length > rank_request.capacity)
	{
		capacity = rank_request.capacity * 2;
		if (capacity < rank_request.size + length)
			capacity = rank_request.size + length;
		if (capacity > RANK_COLOR_JSON_LIMIT)
			capacity = RANK_COLOR_JSON_LIMIT;
		buffer = realloc (rank_request.data, capacity);
		if (!buffer)
			return 0;
		rank_request.data = buffer;
		rank_request.capacity = capacity;
	}
	memcpy (rank_request.data + rank_request.size, data, length);
	rank_request.size += length;
	return length;
}

static int CL_JumpRankProgress (void *unused, curl_off_t total, curl_off_t current,
	curl_off_t upload_total, curl_off_t upload_current)
{
	(void)unused;
	(void)total;
	(void)current;
	(void)upload_total;
	(void)upload_current;
	return InterlockedCompareExchange (&rank_request.cancel, 0, 0) != 0;
}

static unsigned __stdcall CL_JumpRankWorker (void *unused)
{
	CURL *curl;

	(void)unused;
	rank_request.result = CURLE_FAILED_INIT;
	curl = curl_easy_init ();
	if (!curl)
		return 0;

#define RANK_SETOPT(option, value) \
	if ((rank_request.result = curl_easy_setopt (curl, option, value)) != CURLE_OK) \
		goto cleanup
	RANK_SETOPT (CURLOPT_URL, RANK_URL);
	RANK_SETOPT (CURLOPT_PROTOCOLS_STR, "https");
	RANK_SETOPT (CURLOPT_FOLLOWLOCATION, 0L);
	RANK_SETOPT (CURLOPT_SSL_VERIFYPEER, 1L);
	RANK_SETOPT (CURLOPT_SSL_VERIFYHOST, 2L);
	RANK_SETOPT (CURLOPT_NOSIGNAL, 1L);
	RANK_SETOPT (CURLOPT_CONNECTTIMEOUT_MS, 4000L);
	RANK_SETOPT (CURLOPT_TIMEOUT_MS, 8000L);
	RANK_SETOPT (CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)RANK_COLOR_JSON_LIMIT);
	RANK_SETOPT (CURLOPT_FAILONERROR, 1L);
	RANK_SETOPT (CURLOPT_USERAGENT, "R1Q2-Race/rank-colors");
	RANK_SETOPT (CURLOPT_WRITEFUNCTION, CL_JumpRankReceive);
	RANK_SETOPT (CURLOPT_XFERINFOFUNCTION, CL_JumpRankProgress);
	RANK_SETOPT (CURLOPT_NOPROGRESS, 0L);
	rank_request.result = curl_easy_perform (curl);
	curl_easy_getinfo (curl, CURLINFO_RESPONSE_CODE, &rank_request.status);
cleanup:
	curl_easy_cleanup (curl);
#undef RANK_SETOPT
	return 0;
}

static void CL_JumpRankFinish (qboolean cancel)
{
	if (!rank_request.thread)
		return;
	if (cancel)
		InterlockedExchange (&rank_request.cancel, 1);
	WaitForSingleObject (rank_request.thread, INFINITE);
	CloseHandle (rank_request.thread);
	rank_request.thread = NULL;

	if (!cancel && rank_request.result == CURLE_OK && rank_request.status == 200)
		rank_table = RankColor_Parse (rank_request.data, rank_request.size);
	free (rank_request.data);
	rank_request.data = NULL;
	rank_request.size = rank_request.capacity = 0;
	rank_request.status = 0;

	if (cancel)
		return;
	if (rank_table)
		Com_Printf ("Rank colors loaded for %u players.\n", LOG_CLIENT,
			(unsigned)RankColor_Count (rank_table));
	else
		Com_Printf ("Rank colors: ranking data unavailable or invalid.\n", LOG_CLIENT | LOG_WARNING);
}
#endif

static void CL_JumpRankPrintLine (unsigned color, const char *text)
{
	Con_SetRankSpan (color, 0, strlen (text));
	Com_Printf ("%s\n", LOG_CLIENT, text);
	Con_SetRankSpan (0, 0, 0);
}

static void CL_JumpRankPrintEntry (const rank_color_entry_t *entry)
{
	char line[RANK_COLOR_NAME_LIMIT + 16];

	Com_sprintf (line, sizeof (line), "%5u  %s", entry->rank, entry->name);
	CL_JumpRankPrintLine (entry->color, line);
}

static void CL_JumpRankPrintList (void)
{
	static const struct
	{
		unsigned rank;
		const char *text;
	} legend[] = {
		{ 1,  "1-3: Yellow" },
		{ 4,  "4-15: Orange" },
		{ 16, "16-30: Magenta" },
		{ 31, "31-50: Blue" },
		{ 51, "51-75: Light green" },
		{ 76, "76+: White" }
	};
	rank_color_entry_t entry;
	size_t i;

	Com_Printf ("\nGlobal Jump leaderboard\n"
		" Rank  Player\n"
		"----------------------------------------\n", LOG_CLIENT);
	for (i = 0; RankColor_Entry (rank_table, i, &entry); i++)
		CL_JumpRankPrintEntry (&entry);
	Com_Printf ("----------------------------------------\n"
		"%u players published by the ranking service.\n"
		"Ranks cached for this launch.\n"
		"Rank colors:\n", LOG_CLIENT, (unsigned)RankColor_Count (rank_table));
	for (i = 0; i < sizeof (legend) / sizeof (legend[0]); i++)
		CL_JumpRankPrintLine (RankColor_ForRank (legend[i].rank), legend[i].text);
	Com_Printf ("Use PgUp/PgDn to scroll the console.\n", LOG_CLIENT);
}

static void CL_JumpRankPrintStat (const char *label, unsigned present, unsigned value,
	qboolean percent, unsigned ranked, unsigned rank)
{
	char text[32];

	if (!present)
		strcpy (text, "unavailable");
	else if (percent)
		Com_sprintf (text, sizeof (text), "%u.%02u%%", value / 100, value % 100);
	else
		Com_sprintf (text, sizeof (text), "%u", value);
	if (ranked)
		Com_Printf ("%-16s%s  (#%u)\n", LOG_CLIENT, label, text, rank);
	else
		Com_Printf ("%-16s%s\n", LOG_CLIENT, label, text);
}

static qboolean CL_JumpRankMatch (const char *name, int pass)
{
	size_t length;

	if (pass == 0)
		return !strcmp (name, rank_query);
	if (pass == 1)
		return !Q_stricmp (name, rank_query);
	length = strlen (rank_query);
	for (; *name; name++)
		if (!Q_strncasecmp (name, rank_query, length))
			return true;
	return false;
}

static void CL_JumpRankPrintPlayer (void)
{
	rank_color_entry_t entry, selected = { 0 };
	const rank_color_stats_t *stats = &selected.stats;
	unsigned present;
	size_t i, matches = 0;
	int pass;

	/* Prefer exact spelling. Never guess the local player's identity from a substring. */
	for (pass = 0; pass < (rank_query_self ? 2 : 3); pass++)
	{
		for (i = 0; RankColor_Entry (rank_table, i, &entry); i++)
		{
			if (CL_JumpRankMatch (entry.name, pass))
			{
				selected = entry;
				matches++;
			}
		}
		if (matches)
			break;
	}

	if (!matches)
	{
		Com_Printf ("Player \"%s\" not found in this downloaded ranking list.\n", LOG_CLIENT, rank_query);
		return;
	}
	if (matches > 1)
	{
		Com_Printf ("\nPlayers matching \"%s\"; use a full name:\n", LOG_CLIENT, rank_query);
		for (i = 0; RankColor_Entry (rank_table, i, &entry); i++)
			if (CL_JumpRankMatch (entry.name, pass))
				CL_JumpRankPrintEntry (&entry);
		return;
	}

	present = stats->present;
	Com_Printf ("\nGlobal Jump player\n Rank  Player\n", LOG_CLIENT);
	CL_JumpRankPrintEntry (&selected);
	Com_Printf ("\n", LOG_CLIENT);
	CL_JumpRankPrintStat ("Score:", present & RANK_STAT_SCORE, stats->score, true,
		present & RANK_STAT_SCORE_RANK, stats->score_rank);
	CL_JumpRankPrintStat ("Points:", present & RANK_STAT_POINTS, stats->points, false,
		present & RANK_STAT_POINTS_RANK, stats->points_rank);
	CL_JumpRankPrintStat ("Maps completed:", present & RANK_STAT_MAPS, stats->maps, false,
		present & RANK_STAT_MAP_RANK, stats->map_rank);
	Com_Printf ("\n", LOG_CLIENT);
	CL_JumpRankPrintStat ("1st places:", present & RANK_STAT_FIRSTS, stats->firsts, false, 0, 0);
	CL_JumpRankPrintStat ("2nd places:", present & RANK_STAT_SECONDS, stats->seconds, false, 0, 0);
	CL_JumpRankPrintStat ("3rd places:", present & RANK_STAT_THIRDS, stats->thirds, false, 0, 0);
	Com_Printf ("\nRanks and stats cached for this launch.\n", LOG_CLIENT);
}

static void CL_JumpRankPrintResult (void)
{
	if (!rank_table)
	{
		Com_Printf ("Global ranks unavailable for this launch. Restart R1Q2 to try again.\n",
			LOG_CLIENT | LOG_WARNING);
		return;
	}

	Con_SkipNotify (true);
	if (rank_query[0])
		CL_JumpRankPrintPlayer ();
	else
		CL_JumpRankPrintList ();
	Con_SkipNotify (false);
}

static void CL_JumpRank_f (void)
{
	const char *query = Cmd_Args2 (1);
	qboolean self = Cmd_Argc () == 2 && !strcmp (query, "me");

	if (self)
		query = Cvar_VariableString ("name");
	if ((Cmd_Argc () > 1 && !*query) || strlen (query) >= sizeof (rank_query))
	{
		Com_Printf ("Usage: rank [name|me]\n"
			"Print the global Jump ranking or one player's stats.\n", LOG_CLIENT);
		return;
	}

	/* A pending query must outlive the command buffer and any subsequent name change. */
	strcpy (rank_query, query);
	rank_query_self = self;
#ifdef JUMP_RANK_FETCH
	if (!rank_attempted || rank_request.thread)
	{
		rank_print_pending = true;
		CL_JumpRankRun ();
		if (rank_print_pending)
		{
			if (cls.state != ca_disconnected)
				Com_Printf ("Global ranks are not cached; download deferred until disconnected.\n", LOG_CLIENT);
			else
				Com_Printf ("Loading global Jump ranks; the requested result will print when ready.\n", LOG_CLIENT);
		}
		return;
	}
#else
	if (!rank_table)
	{
		Com_Printf ("Global ranks require a Windows client built with libcurl.\n", LOG_CLIENT | LOG_WARNING);
		return;
	}
#endif
	CL_JumpRankPrintResult ();
}

void CL_JumpRankInit (void)
{
	cl_rank_colors = Cvar_Get ("cl_rank_colors", "1", CVAR_ARCHIVE);
	Cmd_AddCommand ("rank", CL_JumpRank_f);
#ifdef JUMP_RANK_FETCH
	rank_request.curl_ready = curl_global_init (CURL_GLOBAL_DEFAULT) == CURLE_OK;
#endif
	CL_JumpRankRun ();
}

void CL_JumpRankRun (void)
{
#ifdef JUMP_RANK_FETCH
	if (!cl_rank_colors)
		return;

	/* Only install a new snapshot while disconnected. */
	if (cls.state != ca_disconnected)
	{
		if (rank_request.thread)
		{
			CL_JumpRankFinish (true);
			rank_attempted = false;
		}
		return;
	}

	if (!rank_attempted && (rank_print_pending || (CL_JumpRankColors () && CL_JumpEnabled ())))
	{
		rank_attempted = true;
		InterlockedExchange (&rank_request.cancel, 0);
		if (rank_request.curl_ready)
			rank_request.thread = (HANDLE)_beginthreadex (NULL, 0, CL_JumpRankWorker, NULL, 0, NULL);
		if (!rank_request.thread)
			Com_Printf ("Could not start the global Jump rank download.\n", LOG_CLIENT | LOG_WARNING);
	}

	if (rank_request.thread)
	{
		if (WaitForSingleObject (rank_request.thread, 0) != WAIT_OBJECT_0)
			return;
		CL_JumpRankFinish (false);
	}
	if (rank_print_pending)
	{
		rank_print_pending = false;
		CL_JumpRankPrintResult ();
	}
#endif
}

void CL_JumpRankBeforeConnect (void)
{
#ifdef JUMP_RANK_FETCH
	/* A quick connect must not discard the startup request or change ranks mid-game. */
	CL_JumpRankRun ();
	if (rank_request.thread)
	{
		Com_Printf ("Waiting for global Jump ranks before connecting...\n", LOG_CLIENT);
		CL_JumpRankFinish (false);
		CL_JumpRankRun ();
	}
#endif
}

void CL_JumpRankShutdown (void)
{
	if (!cl_rank_colors)
		return;
	Cmd_RemoveCommand ("rank");
#ifdef JUMP_RANK_FETCH
	rank_print_pending = false;
	CL_JumpRankFinish (true);
	rank_attempted = false;
	if (rank_request.curl_ready)
	{
		curl_global_cleanup ();
		rank_request.curl_ready = false;
	}
#endif
	RankColor_Free (rank_table);
	rank_table = NULL;
	cl_rank_colors = NULL;
}

bool CL_JumpRankColors (void)
{
	return cl_rank_colors && cl_rank_colors->intvalue;
}

bool CL_JumpRankName (const char *name, uint32_t *color)
{
	return rank_table && CL_JumpRankColors () && CL_JumpEnabled () &&
		RankColor_Name (rank_table, name, color);
}

bool CL_JumpRankLayout (const char *text, bool next_map, rank_color_span_t *span)
{
	return rank_table && CL_JumpRankColors () && CL_JumpEnabled () &&
		RankColor_Layout (rank_table, text, next_map, span);
}

bool CL_JumpRankMessage (const char *text, rank_color_span_t *span)
{
	char name[MAX_QPATH];

	if (!rank_table || !CL_JumpEnabled () ||
		!RankColor_MessageName (text, name, sizeof (name), &span->start) ||
		!RankColor_Name (rank_table, name, &span->color))
		return false;
	span->length = strlen (name);
	return true;
}

bool CL_JumpRankChat (const char *text, rank_color_span_t *span)
{
	const char *match = NULL;
	size_t start, offset = 0;
	int i;

	if (!rank_table || !CL_JumpEnabled ())
		return false;
	for (i = 0; i < cl.maxclients && i < MAX_CLIENTS; i++)
	{
		const char *name = cl.clientinfo[i].name;
		if (!cl.configstrings[CS_PLAYERSKINS + i][0] ||
			!RankColor_ChatName (text, name, &start))
			continue;
		/* Count unranked candidates too. A nickname can contain a colon. */
		if (match)
			return false;
		match = name;
		offset = start;
	}
	if (!match || !RankColor_Name (rank_table, match, &span->color))
		return false;
	span->start = offset;
	span->length = strlen (match);
	return true;
}
