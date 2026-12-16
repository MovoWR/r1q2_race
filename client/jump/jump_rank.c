/* Jump player name coloring, adapted from Q2PRO Race. */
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
#ifdef JUMP_RANK_FETCH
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

void CL_JumpRankInit (void)
{
	cl_rank_colors = Cvar_Get ("cl_rank_colors", "1", CVAR_ARCHIVE);
#ifdef JUMP_RANK_FETCH
	rank_request.curl_ready = curl_global_init (CURL_GLOBAL_DEFAULT) == CURLE_OK;
#endif
	CL_JumpRankRun ();
}

void CL_JumpRankRun (void)
{
#ifdef JUMP_RANK_FETCH
	if (rank_request.thread)
	{
		if (WaitForSingleObject (rank_request.thread, 0) == WAIT_OBJECT_0)
			CL_JumpRankFinish (false);
	}
	else if (!rank_attempted && CL_JumpRankColors ())
	{
		rank_attempted = true;
		InterlockedExchange (&rank_request.cancel, 0);
		if (rank_request.curl_ready)
			rank_request.thread = (HANDLE)_beginthreadex (NULL, 0, CL_JumpRankWorker, NULL, 0, NULL);
		if (!rank_request.thread)
			Com_Printf ("Could not load Jump name colors.\n", LOG_CLIENT | LOG_WARNING);
	}
#endif
}

void CL_JumpRankShutdown (void)
{
	if (!cl_rank_colors)
		return;
#ifdef JUMP_RANK_FETCH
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
	return cl_rank_colors && cl_rank_colors->intvalue && CL_JumpEnabled ();
}

bool CL_JumpRankName (const char *name, uint32_t *color)
{
	return rank_table && CL_JumpRankColors () &&
		RankColor_Name (rank_table, name, color);
}

bool CL_JumpRankLayout (const char *text, bool next_map, rank_color_span_t *span)
{
	return rank_table && CL_JumpRankColors () &&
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
