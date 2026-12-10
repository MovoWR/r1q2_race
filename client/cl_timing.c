/* Optional command timing diagnostics. Capture in RAM; export only on request. */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "client.h"
#include "cl_timing.h"
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#define CL_TIMING_SAMPLES 8192

extern cvar_t *cl_maxfps, *r_maxfps, *cl_instantpacket, *cl_instantack;
extern uint32 sys_frame_time;

typedef struct
{
	double elapsed, packet_interval, move_interval;
	double render_max;
	unsigned sequence, engine_time, input_time, reasons, packetdup;
	int move, msec, previous_msec, oldest_msec, refreshed;
	int frame_msec, scheduled, frame_valid;
	float frame_maxfps, maxfps, renderfps;
	int requested, userinfo, asynchronous;
	int instantpacket, instantack, length, reliable_bytes, result;
	int command_late, key_age, renders, forecast_hold;
} cl_timing_sample_t;

static cl_timing_sample_t timing_samples[CL_TIMING_SAMPLES];

static struct
{
	qboolean active, available, written, have_packet, have_move;
	unsigned count, triggers, reasons;
	double start, last, last_packet, last_move;
	double render_start, render_max;
	qboolean rendering;
	int seconds, frame_msec, scheduled, frame_valid;
	float frame_maxfps;
	int requested, userinfo, refreshed, protocol, minor;
	int command_late, key_age, renders, forecast_hold;
	const char *ended;
	char directory[MAX_OSPATH];
} timing;

/* Sys_Milliseconds changes curtime. Keep the diagnostic clock independent. */
static qboolean CL_TimingNow (double *milliseconds)
{
#ifdef _WIN32
	static LARGE_INTEGER frequency;
	LARGE_INTEGER tick;
	if (!frequency.QuadPart &&
		(!QueryPerformanceFrequency (&frequency) || frequency.QuadPart <= 0))
	{
		frequency.QuadPart = 0;
		return false;
	}
	if (!QueryPerformanceCounter (&tick))
		return false;
	*milliseconds = (double)tick.QuadPart * 1000.0 / (double)frequency.QuadPart;
#else
	struct timespec tick;
	if (clock_gettime (CLOCK_MONOTONIC, &tick))
		return false;
	*milliseconds = (double)tick.tv_sec * 1000.0 + (double)tick.tv_nsec / 1000000.0;
#endif
	return true;
}

/* Presentation-only clock for the mode 2 view curve. Commands, cl.time and
 * cls.realtime keep the engine's millisecond clock; this only places a render
 * on the curve at its actual time instead of the last whole millisecond.
 * Keep the same time base if the high-resolution clock fails. */
double CL_PresentationTime (void)
{
	static qboolean failed;
	static double now;
	static uint32 last_realtime;
	double sample;

	if (!failed && CL_TimingNow (&sample))
		now = sample;
	else
	{
		failed = true;
		now += (uint32)(cls.realtime - last_realtime);
	}
	last_realtime = cls.realtime;
	return now;
}

/* Mode 2 render pacing, in presentation-clock milliseconds. Renders and
 * commands share one thread, so a render that is still running (or waiting in
 * a vsync buffer swap) at a command boundary delays that command and stretches
 * its msec. Pacing only moves renders; commands keep their schedule. */
static struct
{
	double next;     /* scheduled start of the next render */
	double started;  /* start of the render being measured */
	double cost;     /* render time without swap waits: falls fast, rises slowly */
	double expected; /* render time including swap waits: rises fast, falls slowly */
	double period;   /* render interval with vsync on, 0 when off or unknown */
	int measured;    /* renders measured, saturating */
	qboolean rendering;
} render_pacing;

/* Set from the window's display: one render per refresh (per swap interval)
 * at 0.2% above the refresh rate. Rendering faster fills the swap queue so
 * every swap blocks for most of a refresh; the small excess only makes a swap
 * wait briefly now and then, which CL_RenderMeasure uses to re-align. */
void CL_RenderDisplay (int refresh, int swap_interval)
{
	if (swap_interval < 0 && swap_interval >= -4)
		swap_interval = -swap_interval; /* adaptive vsync paces the same way */
	render_pacing.period = refresh >= 2 && refresh <= 1000 && swap_interval > 0 && swap_interval <= 4 ?
		998.0 * swap_interval / refresh : 0;
}

/* Called around each render to learn how long renders take. */
void CL_RenderMeasure (qboolean begin)
{
	double now = CL_PresentationTime (), elapsed;

	if (begin)
	{
		render_pacing.started = now;
		render_pacing.rendering = true;
		return;
	}
	if (!render_pacing.rendering)
		return;
	render_pacing.rendering = false;
	elapsed = now - render_pacing.started;
	if (elapsed < 0)
		elapsed = 0;
	if (render_pacing.expected < elapsed)
		render_pacing.expected = elapsed;
	else
		render_pacing.expected += (elapsed - render_pacing.expected) * 0.05;
	if (!render_pacing.measured)
		render_pacing.cost = elapsed;
	else if (render_pacing.period > 0 && elapsed > render_pacing.cost + 1)
	{
		/* Align to the next vblank without shortening a slower r_maxfps interval. */
		double next = now + render_pacing.period - render_pacing.cost;
		if (next > render_pacing.next)
			render_pacing.next = next;
	}
	if (elapsed < render_pacing.cost)
		render_pacing.cost = elapsed;
	else
		render_pacing.cost += (elapsed - render_pacing.cost) * 0.02;
	if (render_pacing.measured < 1000)
		render_pacing.measured++;
}

/* The legacy gate waited 1000 / r_maxfps whole milliseconds, rounded down,
 * and discarded the overshoot, so 144 ran at 166 FPS and 240 at 250. Keep a
 * fractional schedule instead. A slightly late frame keeps the cadence; a
 * stall longer than one interval restarts it rather than rendering a burst.
 * command_in is the earliest time until the next command, or negative when
 * none is pending (one is sent this frame, or not in game). */
qboolean CL_RenderDue (double command_in)
{
	double now = CL_PresentationTime ();
	double interval = 1000.0 / (r_maxfps->value >= 1 ? r_maxfps->value : 1);

	if (render_pacing.period > interval)
		interval = render_pacing.period;
	/* More than one interval ahead is stale (raised cap or clock fallback). */
	if (render_pacing.next - now > interval)
		render_pacing.next = now;
	if (now < render_pacing.next)
		return false;
	/* Commands first: a render that would still be running at the next
	 * command boundary waits and runs right after that command instead. */
	if (command_in >= 0 && render_pacing.expected + 0.5 > command_in)
		return false;
	render_pacing.next += interval;
	if (render_pacing.next <= now)
		render_pacing.next = now + interval;
	return true;
}

static qboolean CL_TimingCheck (double *now)
{
	if (!timing.active)
		return false;
	if (!CL_TimingNow (now) || *now < timing.last)
	{
		timing.active = false;
		timing.ended = "clock failure";
		return false;
	}
	timing.last = *now;
	if (*now - timing.start >= timing.seconds * 1000.0)
	{
		timing.active = false;
		timing.ended = "duration reached";
		return false;
	}
	return true;
}

void CL_TimingFrame (int packet_msec, qboolean scheduled)
{
	int interval, mode;

	if (!timing.active)
		return;
	mode = CL_AsyncMode ();
	timing.frame_valid = true;
	timing.frame_msec = packet_msec;
	timing.frame_maxfps = cl_maxfps->value;
	timing.command_late = -1;
	if (scheduled && !cl_timedemo->intvalue && cls.state == ca_active && cl_maxfps->value >= 5)
	{
		interval = mode == 1 ? 1000 / cl_maxfps->intvalue : (int)ceilf (1000 / cl_maxfps->value);
		timing.command_late = packet_msec > interval ? packet_msec - interval : 0;
	}
	timing.scheduled = scheduled;
	timing.refreshed = false;
	timing.requested = timing.userinfo = false;
	timing.reasons = scheduled ? CL_TIMING_SCHEDULED : 0;
	if (cl_timedemo->intvalue)
		timing.reasons |= CL_TIMING_TIMEDEMO;
	if (mode != 1 && mode != 2)
		timing.reasons |= CL_TIMING_SYNC;
}

void CL_TimingTrigger (unsigned reason)
{
	if (timing.active)
		timing.triggers |= reason;
}

void CL_TimingDecision (qboolean requested, qboolean userinfo)
{
	if (!timing.active)
		return;
	timing.requested = requested;
	timing.userinfo = userinfo;
	timing.reasons |= timing.triggers;
	if (requested)
		timing.reasons |= CL_TIMING_REQUEST;
	if (userinfo)
		timing.reasons |= CL_TIMING_USERINFO;
	timing.triggers = 0;
}

void CL_TimingRefresh (void)
{
	if (timing.active)
		timing.refreshed = true;
}

/* Event timestamps and sys_frame_time share the input clock. Do not compare
 * either with cls.realtime, whose Windows clock has a different origin. */
void CL_TimingKey (uint32 timestamp)
{
	uint32 age;

	if (!timing.active || !timestamp)
		return;
	age = sys_frame_time - timestamp;
	if (age <= 0x7fffffffu && (timing.key_age < 0 || age > (uint32)timing.key_age))
		timing.key_age = (int)age;
}

/* Include the swap in the measured render span. Accumulate until the next
 * movement send so slow rendering can be compared with command lateness. */
void CL_TimingRender (qboolean begin)
{
	double now, elapsed;
	int hold;

	if (!CL_TimingCheck (&now))
		return;
	if (begin)
	{
		timing.render_start = now;
		timing.rendering = true;
		if (CL_AsyncMode () == 2 && cl.cmdsync_view.valid)
		{
			/* Both forecast segments: one interval plus 8 ms, then one interval. */
			hold = (int)(CL_PresentationTime () - cl.cmdsync_view.time) - 2 * cl.cmdsync_view.msec - 8;
			if (hold > timing.forecast_hold)
				timing.forecast_hold = hold;
		}
		return;
	}
	if (!timing.rendering)
		return;
	timing.rendering = false;
	elapsed = now - timing.render_start;
	if (elapsed > timing.render_max)
		timing.render_max = elapsed;
	timing.renders++;
}

int CL_TimingTransmit (int length, const byte *data, const usercmd_t *cmd)
{
	cl_timing_sample_t *sample;
	double now;
	int result;

	if (!CL_TimingCheck (&now))
		return Netchan_Transmit (&cls.netchan, length, data);

	sample = &timing_samples[timing.count++];
	memset (sample, 0, sizeof (*sample));
	sample->elapsed = now - timing.start;
	sample->packet_interval = timing.have_packet ? now - timing.last_packet : -1;
	sample->move_interval = cmd && timing.have_move ? now - timing.last_move : -1;
	sample->move = cmd != NULL;
	sample->msec = cmd ? cmd->msec : -1;
	sample->sequence = cls.netchan.outgoing_sequence;
	sample->previous_msec = cmd ? cl.cmds[(sample->sequence - 1) & (CMD_BACKUP - 1)].msec : -1;
	sample->oldest_msec = cmd ? cl.cmds[(sample->sequence - 2) & (CMD_BACKUP - 1)].msec : -1;
	sample->engine_time = cls.realtime;
	sample->input_time = sys_frame_time;
	sample->refreshed = (CL_AsyncMode () == 1 || CL_AsyncMode () == 2) ? timing.refreshed : -1;
	sample->frame_msec = timing.frame_msec;
	sample->scheduled = timing.scheduled;
	sample->frame_maxfps = timing.frame_maxfps;
	sample->frame_valid = timing.frame_valid;
	sample->requested = timing.requested;
	sample->userinfo = timing.userinfo;
	sample->reasons = cmd ? timing.reasons : 0;
	sample->maxfps = cl_maxfps->value;
	sample->renderfps = r_maxfps->value;
	sample->asynchronous = CL_AsyncMode ();
	sample->instantpacket = cl_instantpacket->intvalue;
	sample->instantack = cl_instantack->intvalue;
	sample->packetdup = cls.netchan.packetdup;
	sample->length = length;
	sample->reliable_bytes = cls.netchan.message.cursize;
	sample->command_late = cmd && timing.frame_valid ? timing.command_late : -1;
	sample->key_age = cmd ? timing.key_age : -1;
	sample->render_max = timing.renders ? timing.render_max : -1;
	sample->renders = timing.renders;
	sample->forecast_hold = timing.forecast_hold;
	timing.last_packet = now;
	timing.have_packet = true;
	if (cmd)
	{
		timing.last_move = now;
		timing.have_move = true;
		timing.key_age = -1;
		timing.render_max = 0;
		timing.renders = timing.forecast_hold = 0;
	}
	/* ERR_DROP can leave Netchan_Transmit via longjmp. Retain that distinction. */
	sample->result = -3;
	if (timing.count == CL_TIMING_SAMPLES)
	{
		timing.active = false;
		timing.ended = "buffer full";
	}
	result = Netchan_Transmit (&cls.netchan, length, data);
	sample->result = result;
	return result;
}

void CL_TimingEnd (void)
{
	if (timing.active)
	{
		timing.active = false;
		timing.ended = "connection cleared";
	}
}

/* Exclusive creation also protects captures made by another running client. */
static FILE *CL_TimingOpen (const char *path)
{
	int descriptor, error;
	FILE *file;
#ifdef _WIN32
	descriptor = _open (path, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
		_S_IREAD | _S_IWRITE);
#else
	descriptor = open (path, O_WRONLY | O_CREAT | O_EXCL, 0666);
#endif
	if (descriptor < 0)
		return NULL;
#ifdef _WIN32
	file = _fdopen (descriptor, "wb");
#else
	file = fdopen (descriptor, "wb");
#endif
	if (!file)
	{
		error = errno;
#ifdef _WIN32
		_close (descriptor);
#else
		close (descriptor);
#endif
		errno = error;
	}
	return file;
}

static void CL_TimingSave (void)
{
	char path[MAX_OSPATH], stamp[32];
	FILE *file;
	time_t walltime;
	struct tm *local;
	unsigned i;
	int suffix, failed;
	const cl_timing_sample_t *s;

	walltime = time (NULL);
	local = localtime (&walltime);
	if (!local || !strftime (stamp, sizeof (stamp), "%Y%m%d-%H%M%S", local))
		strcpy (stamp, "capture");
	for (suffix = 0; suffix < 1000; suffix++)
	{
		Com_sprintf (path, sizeof (path), "%s/timing/%s-%03d.csv", timing.directory, stamp, suffix);
		FS_CreatePath (path);
		file = CL_TimingOpen (path);
		if (file || errno != EEXIST)
			break;
	}
	if (suffix == 1000)
	{
		Com_Printf ("cl_timing: no unused filename; capture retained.\n", LOG_CLIENT);
		return;
	}
	if (!file)
	{
		Com_Printf ("cl_timing: cannot write %s; capture retained, retry stop.\n", LOG_CLIENT, path);
		return;
	}
	fprintf (file, "# R1Q2 client timing capture v2; logical transmit attempts, not proof of delivery\n");
	fprintf (file, "# ended=%s; requested_seconds=%d; samples=%u; protocol=%d; minor=%d\n",
		timing.ended, timing.seconds, timing.count, timing.protocol, timing.minor);
	fprintf (file, "# reason_mask: stringcmd=1 attack=2 use=4 wait=8 userinfo=16 request=32 scheduled=64 timedemo=128 sync=256\n");
	fprintf (file, "# nonmove=ACK/reliable-only; -1 intervals have no preceding sample; refreshed=-1 is synchronous\n");
	fprintf (file, "# result: 0=accepted local attempt -1=send failure -2=message overflow -3=transmit did not return\n");
	fprintf (file, "# command_late_ms is engine lateness at scheduling; key_age_ms is oldest executed button edge at input processing\n");
	fprintf (file, "# render_max_ms,render_count,forecast_hold_ms cover renders since the preceding movement attempt; -1 means unavailable\n");
	fprintf (file, "elapsed_ms,packet_interval_ms,move_interval_ms,kind,sequence,cmd_msec,previous_msec,oldest_msec,engine_ms,input_ms,refreshed,frame_valid,frame_msec,scheduled,frame_maxfps,requested,userinfo,reason_mask,cl_maxfps,r_maxfps,cl_async,cl_instantpacket,cl_instantack,packetdup,move_bytes,queued_reliable_bytes,result,command_late_ms,key_age_ms,render_max_ms,render_count,forecast_hold_ms\n");
	for (i = 0; i < timing.count; i++)
	{
		s = &timing_samples[i];
		fprintf (file, "%.3f,%.3f,%.3f,%s,%u,%d,%d,%d,%u,%u,%d,%d,%d,%d,%.9g,%d,%d,%u,%.9g,%.9g,%d,%d,%d,%u,%d,%d,%d,%d,%d,%.3f,%d,%d\n",
			s->elapsed, s->packet_interval, s->move_interval, s->move ? "move" : "nonmove",
			s->sequence, s->msec, s->previous_msec, s->oldest_msec, s->engine_time, s->input_time,
			s->refreshed, s->frame_valid, s->frame_msec, s->scheduled, s->frame_maxfps,
			s->requested, s->userinfo, s->reasons, s->maxfps, s->renderfps, s->asynchronous,
			s->instantpacket, s->instantack, s->packetdup, s->length, s->reliable_bytes, s->result,
			s->command_late, s->key_age, s->render_max, s->renders, s->forecast_hold);
	}
	failed = ferror (file);
	if (fclose (file))
		failed = true;
	if (failed)
	{
		Com_Printf ("cl_timing: write failed for %s; capture retained, retry stop.\n", LOG_CLIENT, path);
		return;
	}
	timing.written = true;
	Com_Printf ("cl_timing: saved %u samples to %s (%s).\n", LOG_CLIENT, timing.count, path, timing.ended);
}

static void CL_Timing_f (void)
{
	const char *action, *directory;
	char *end;
	long seconds;
	double now;

	action = Cmd_Argv (1);
	if (!strcmp (action, "start") && (Cmd_Argc () == 2 || Cmd_Argc () == 3))
	{
		seconds = 10;
		if (Cmd_Argc () == 3)
		{
			seconds = strtol (Cmd_Argv (2), &end, 10);
			if (!*Cmd_Argv (2) || *end || seconds < 1 || seconds > 60)
			{
				Com_Printf ("cl_timing: duration must be 1 to 60 seconds.\n", LOG_CLIENT);
				return;
			}
		}
		if (timing.available && !timing.written)
		{
			Com_Printf ("cl_timing: capture pending; use stop to save or clear to discard.\n", LOG_CLIENT);
			return;
		}
		if (cls.state != ca_active || cl.attractloop)
		{
			Com_Printf ("cl_timing: connect to a server before starting.\n", LOG_CLIENT);
			return;
		}
		directory = FS_Gamedir ();
		if (strlen (directory) + 64 >= sizeof (timing.directory) || !CL_TimingNow (&now))
		{
			Com_Printf ("cl_timing: game path too long or diagnostic clock unavailable.\n", LOG_CLIENT);
			return;
		}
		memset (&timing, 0, sizeof (timing));
		timing.key_age = -1;
		timing.start = timing.last = now;
		timing.seconds = (int)seconds;
		timing.protocol = cls.serverProtocol;
		timing.minor = cls.protocolVersion;
		timing.ended = "recording";
		strcpy (timing.directory, directory);
		Com_Printf ("cl_timing: capturing up to %d seconds in RAM; use cl_timing stop to save.\n", LOG_CLIENT, timing.seconds);
		timing.available = timing.active = true;
	}
	else if (!strcmp (action, "stop") && Cmd_Argc () == 2)
	{
		CL_TimingCheck (&now);
		if (!timing.available || timing.written)
		{
			Com_Printf ("cl_timing: no unsaved capture.\n", LOG_CLIENT);
			return;
		}
		if (timing.active)
			timing.ended = "stopped by user";
		timing.active = false;
		CL_TimingSave ();
	}
	else if (!strcmp (action, "clear") && Cmd_Argc () == 2)
	{
		memset (&timing, 0, sizeof (timing));
		Com_Printf ("cl_timing: capture cleared.\n", LOG_CLIENT);
	}
	else if (!strcmp (action, "status") && Cmd_Argc () == 2)
	{
		CL_TimingCheck (&now);
		Com_Printf ("cl_timing: %s, %u samples%s.\n", LOG_CLIENT,
			timing.available ? timing.ended : "idle", timing.count,
			timing.available ? (timing.written ? ", saved" : ", use stop to save") : "");
	}
	else
		Com_Printf ("Usage: cl_timing start [1-60 seconds] | stop | status | clear\n", LOG_CLIENT);
}

void CL_TimingInit (void)
{
	Cmd_AddCommand ("cl_timing", CL_Timing_f);
}
