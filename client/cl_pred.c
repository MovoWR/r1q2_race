/*
Copyright (C) 1997-2001 Id Software, Inc.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#include "client.h"
#include "jump/jump.h"

/*
===================
CL_CheckPredictionError
===================
*/
void CL_CheckPredictionError (void)
{
	int		frame;
	int		delta[3];
	int		len;

	// calculate the last usercmd_t we sent that the server has processed
	frame = cls.netchan.incoming_acknowledged;
	frame &= (CMD_BACKUP-1);

	/* A render need not have happened since the acknowledged send. Never
	 * compare the snapshot with an old sequence occupying the same slot. */
	if (CL_AsyncCommandSync () && cl.predicted_sequences[frame] != cls.netchan.incoming_acknowledged + 1)
	{
		VectorClear (cl.prediction_error);
		return;
	}

	// compare what the server returned with what we had predicted it to be
	VectorSubtract (cl.frame.playerstate.pmove.origin, cl.predicted_origins[frame], delta);

	// save the prediction error for interpolation
	len = abs(delta[0]) + abs(delta[1]) + abs(delta[2]);

	//r1: demos replay at 10 fps, falling could trigger this which looks like shit.
	if (len > (!cl.attractloop ? 640 : 1280))	// 80 world units
	{
		// a teleport or something
		VectorClear (cl.prediction_error);
	}
	else
	{
		if (cl_showmiss->intvalue && (delta[0] || delta[1] || delta[2]) )
			Com_Printf ("prediction miss on %i: %i (%.2f %.2f %.2f) != (%.2f %.2f %.2f)\n", LOG_CLIENT, cl.frame.serverframe, 
			delta[0] + delta[1] + delta[2],
			cl.frame.playerstate.pmove.origin[0] * 0.125f, cl.frame.playerstate.pmove.origin[1] * 0.125f, cl.frame.playerstate.pmove.origin[2] * 0.125f,
			cl.predicted_origins[frame][0] * 0.125f, cl.predicted_origins[frame][1] * 0.125f, cl.predicted_origins[frame][2] * 0.125f);

		VectorCopy (cl.frame.playerstate.pmove.origin, cl.predicted_origins[frame]);

		// save for error itnerpolation
		cl.prediction_error[0] = delta[0]*0.125f;
		cl.prediction_error[1] = delta[1]*0.125f;
		cl.prediction_error[2] = delta[2]*0.125f;
	}
}


/*
====================
CL_ClipMoveToEntities

====================
*/
void CL_ClipMoveToEntities (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, trace_t *tr )
{
	int			i, x, zd, zu;
	trace_t		trace;
	int			headnode;
	float		*angles;
	entity_state_t	*ent;
	int			num;
	cmodel_t		*cmodel;
	vec3_t		bmins, bmaxs;

	//XXX: this breaks world clipping somehow...
	/*
	vec3_t		saved_mins, saved_maxs;

	VectorCopy (mins, saved_mins);
	VectorCopy (maxs, saved_maxs);

	if (1)
	{
		for (i=0 ; i<cl.frame.num_entities ; i++)
		{
			num = (cl.frame.parse_entities + i)&(MAX_PARSE_ENTITIES-1);
			ent = &cl_parse_entities[num];
			
			if (ent->number == cl.playernum+1)
			{
				x = 8*(ent->solid & 31);
				zd = 8*((ent->solid>>5) & 31);
				zu = 8*((ent->solid>>10) & 63) - 32;

				bmins[0] = bmins[1] = -x;
				bmaxs[0] = bmaxs[1] = x;
				bmins[2] = -zd;
				bmaxs[2] = zu;

				VectorCopy (bmins, mins);
				VectorCopy (bmaxs, maxs);

				break;
			}
		}
	}*/

	for (i=0 ; i<cl.frame.num_entities ; i++)
	{
		num = (cl.frame.parse_entities + i)&(MAX_PARSE_ENTITIES-1);
		ent = &cl_parse_entities[num];

		if (!ent->solid)
			continue;

		if (ent->number == cl.playernum+1)
			continue;

		if (ent->solid == 31)
		{	// special value for bmodel
			cmodel = cl.model_clip[ent->modelindex];
			if (!cmodel)
				continue;
			headnode = cmodel->headnode;
			angles = ent->angles;
		}
		else
		{	
			// encoded bbox
			if (cls.protocolVersion >= MINOR_VERSION_R1Q2_32BIT_SOLID)
			{
				x = (ent->solid & 255);
				zd = ((ent->solid>>8) & 255);
				zu = ((ent->solid>>16) & 65535) - 32768;
			}
			else
			{
				x = 8*(ent->solid & 31);
				zd = 8*((ent->solid>>5) & 31);
				zu = 8*((ent->solid>>10) & 63) - 32;
			}

			bmins[0] = bmins[1] = -(float)x;
			bmaxs[0] = bmaxs[1] = (float)x;
			bmins[2] = -(float)zd;
			bmaxs[2] = (float)zu;

			headnode = CM_HeadnodeForBox (bmins, bmaxs);
			angles = vec3_origin;	// boxes don't rotate
		}

		if (tr->allsolid)
			return;

		trace = CM_TransformedBoxTrace (start, end,
			mins, maxs, headnode,  MASK_PLAYERSOLID,
			ent->origin, angles);

		if (trace.allsolid || trace.startsolid ||
		trace.fraction < tr->fraction)
		{
			trace.ent = (struct edict_s *)ent;
		 	if (tr->startsolid)
			{
				*tr = trace;
				tr->startsolid = true;
			}
			else
				*tr = trace;
		}
		else if (trace.startsolid)
			tr->startsolid = true;
	}

	//restore for pmove
	/*VectorCopy (saved_mins, mins);
	VectorCopy (saved_maxs, maxs);*/
}


/*
================
CL_PMTrace
================
*/
trace_t		EXPORT CL_PMTrace (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
	trace_t	t;

	// check against world
	t = CM_BoxTrace (start, end, mins, maxs, 0, MASK_PLAYERSOLID);//(CONTENTS_SOLID|CONTENTS_PLAYERCLIP|CONTENTS_WINDOW|CONTENTS_MONSTER|CONTENTS_DEADMONSTER));
	if (t.fraction < 1.0f)
		t.ent = (struct edict_s *)1;

	// check all other solid models
	CL_ClipMoveToEntities (start, mins, maxs, end, &t);

	return t;
}

int		EXPORT CL_PMpointcontents (vec3_t point)
{
	int			i;
	entity_state_t	*ent;
	int			num;
	cmodel_t		*cmodel;
	int			contents;

	contents = CM_PointContents (point, 0);

	for (i=0 ; i<cl.frame.num_entities ; i++)
	{
		num = (cl.frame.parse_entities + i)&(MAX_PARSE_ENTITIES-1);
		ent = &cl_parse_entities[num];

		if (ent->solid != 31) // special value for bmodel
			continue;

		cmodel = cl.model_clip[ent->modelindex];
		if (!cmodel)
			continue;

		contents |= CM_TransformedPointContents (point, cmodel->headnode, ent->origin, ent->angles);
	}

	return contents;
}

/* Evaluate presentation without changing the committed command or forecast.
 * The extra 8 ms on all axes absorbs small scheduling slips during jumps too.
 * A later command continues along a second collision-checked forecast for one
 * more interval instead of holding and then catching up; after that it holds. */
static void CL_CommandSyncViewSample (vec3_t origin, vec3_t velocity)
{
	int		i;
	float	fraction, elapsed, duration, delta, start, end;
	const float	*from = cl.cmdsync_view.start, *to = cl.cmdsync_view.end;
	const float	*from_velocity = cl.cmdsync_view.start_velocity;
	const float	*to_velocity = cl.cmdsync_view.end_velocity;

	elapsed = (float)(CL_PresentationTime () - cl.cmdsync_view.time);
	duration = cl.cmdsync_view.msec + 8.0f;
	if (elapsed > duration)
	{
		elapsed -= duration;
		duration = (float)cl.cmdsync_view.msec;
		from = cl.cmdsync_view.end;
		to = cl.cmdsync_view.next_end;
		from_velocity = cl.cmdsync_view.next_start_velocity;
		to_velocity = cl.cmdsync_view.next_end_velocity;
	}
	fraction = elapsed / duration;
	if (fraction < 0)
		fraction = 0;
	if (fraction > 1)
		fraction = 1;

	for (i = 0; i < 3; i++)
	{
		delta = to[i] - from[i];
		start = from_velocity[i] * duration - delta;
		end = to_velocity[i] * duration - delta;
		origin[i] = from[i] + delta * fraction +
			start * fraction * (1 - fraction) * (1 - fraction) -
			end * fraction * fraction * (1 - fraction);
		velocity[i] = (delta + start * (3 * fraction * fraction - 4 * fraction + 1) +
			end * (3 * fraction * fraction - 2 * fraction)) / duration;
		if (elapsed < 0 || elapsed > duration)
			velocity[i] = 0;
	}
}

/* The part of a snapshot correction still shown. It fades linearly to zero,
 * like the legacy backlerp offset, so a push from a lift, train, jump pad or
 * knockback follows the server frame (and movers drawn with cl.lerpfrac)
 * instead of being absorbed within one command. */
static void CL_CommandSyncViewOffset (vec3_t offset)
{
	int		i;
	float	fade = 0;

	if (cl.cmdsync_view.offset_duration > 0)
	{
		fade = 1 - (float)(CL_PresentationTime () - cl.cmdsync_view.offset_time) /
			cl.cmdsync_view.offset_duration;
		if (fade < 0)
			fade = 0;
		else if (fade > 1)
			fade = 1;
	}
	for (i = 0; i < 3; i++)
		offset[i] = cl.cmdsync_view.offset[i] * fade;
}

/* One full-command collision forecast, with continuous view velocity.
 * It never enters the command ring or prediction-error history. */
static void CL_CommandSyncView (pmove_new_t *pm, int current)
{
	int			i, msec, frame_msec, slot = (current - 1) & (CMD_BACKUP - 1);
	int			sequence = cl.cmdsync_view.sequence - 1;
	float		distance = 0, correction = 0, slope, limit, duration;
	vec3_t		origin, previous, velocity, display, offset, shift;
	pmove_new_t	forecast, next;
	qboolean	jump, changed, anchored, continuous, measured, teleport;
	usercmd_t	*cmd = &cl.cmds[slot];
	const frame_t		*oldframe;
	const centity_t		*player;

	for (i = 0; i < 3; i++)
	{
		origin[i] = pm->s.origin[i] * 0.125f;
		distance += fabsf (origin[i] - cl.cmdsync_view.end[i]);
	}
	if (!cmd->msec)
	{
		cl.cmdsync_view.valid = false;
		VectorCopy (origin, cl.predicted_origin);
		return;
	}

	/* The last command describes the elapsed interval, not the next one.
	 * FPS changes must update the full forecast before that interval starts. */
	msec = cmd->msec;
	if (!cl_timedemo->intvalue)
	{
		msec = (int)ceilf (1000.0f / cl_maxfps->value);
		if (msec < 1)
			msec = 1;
		if (msec > 200)
			msec = 200;
	}

	changed = !cl.cmdsync_view.valid || cl.cmdsync_view.sequence != current ||
		cl.cmdsync_view.msec != msec ||
		memcmp (&cl.cmdsync_view.base, &pm->s, sizeof (pm->s));
	if (changed || cl.cmdsync_view.serverframe != cl.frame.serverframe)
	{
		forecast = *pm;
		forecast.cmd = *cmd;
		if (!cl_timedemo->intvalue)
			forecast.cmd.msec = (byte)((msec / 1000.0f) * 1000);
		if (!forecast.cmd.msec)
			forecast.cmd.msec = 1;
		Pmove (&forecast);
		/* Repeat the same command once more for late commands. This copy is
		 * presentation only: it never enters cl.cmds, history or Jump capture. */
		next = forecast;
		Pmove (&next);
		/* A teleport or Jump recall must cut, not fade. The replay's teleport
		 * flag can already have expired (it lasts 14-20 commands, which a
		 * high cl_maxfps replay or the server can use up), so also check the
		 * new snapshot's flag and event and a changed view-angle offset. */
		teleport = (pm->s.pm_flags & PMF_TIME_TELEPORT) ||
			(cl.cmdsync_view.valid &&
			 memcmp (pm->s.delta_angles, cl.cmdsync_view.base.delta_angles, sizeof (pm->s.delta_angles)));
		if (cl.cmdsync_view.serverframe != cl.frame.serverframe)
		{
			oldframe = &cl.frames[(cl.frame.serverframe - 1) & UPDATE_MASK];
			if ((cl.frame.playerstate.pmove.pm_flags & PMF_TIME_TELEPORT) &&
				(!oldframe->valid || oldframe->serverframe != cl.frame.serverframe - 1 ||
				 !(oldframe->playerstate.pmove.pm_flags & PMF_TIME_TELEPORT)))
				teleport = true;
			if ((unsigned)cl.playernum < MAX_CLIENTS)
			{
				player = &cl_entities[cl.playernum + 1];
				if (player->serverframe == cl.frame.serverframe &&
					(player->current.event == EV_PLAYER_TELEPORT ||
					 player->current.event == EV_OTHER_TELEPORT))
					teleport = true;
			}
		}
		cl.cmdsync_view.serverframe = cl.frame.serverframe;
		/* Movers can change the forecast without changing player state.
		 * Only the endpoints and vertical velocities shape this curve; flags
		 * such as ducking must not restart an otherwise unchanged view. */
		if (!changed && !teleport &&
			!memcmp (cl.cmdsync_view.forecast.origin, forecast.s.origin, sizeof (forecast.s.origin)) &&
			cl.cmdsync_view.forecast.velocity[2] == forecast.s.velocity[2] &&
			!memcmp (cl.cmdsync_view.next_forecast.origin, next.s.origin, sizeof (next.s.origin)) &&
			cl.cmdsync_view.next_forecast.velocity[2] == next.s.velocity[2])
		{
			cl.cmdsync_view.forecast = forecast.s;
			cl.cmdsync_view.next_forecast = next.s;
			CL_CommandSyncViewSample (cl.predicted_origin, velocity);
			CL_CommandSyncViewOffset (offset);
			VectorAdd (cl.predicted_origin, offset, cl.predicted_origin);
			return;
		}

		/* Separate a snapshot correction from new input: find the committed
		 * state the curve aimed from (after command `sequence`) as the newest
		 * snapshot now places it. Without a new command that is this replay;
		 * otherwise the acknowledged snapshot or this replay of that command. */
		VectorClear (shift);
		measured = false;
		if (cl.cmdsync_view.valid)
		{
			if (cl.cmdsync_view.sequence == current)
			{
				for (i = 0; i < 3; i++)
					shift[i] = origin[i];
				measured = true;
			}
			else if (sequence == cls.netchan.incoming_acknowledged)
			{
				for (i = 0; i < 3; i++)
					shift[i] = cl.frame.playerstate.pmove.origin[i] * 0.125f;
				measured = true;
			}
			else if (sequence > cls.netchan.incoming_acknowledged && sequence < current &&
				cl.predicted_sequences[sequence & (CMD_BACKUP - 1)] == sequence + 1)
			{
				for (i = 0; i < 3; i++)
					shift[i] = cl.predicted_origins[sequence & (CMD_BACKUP - 1)][i] * 0.125f;
				measured = true;
			}
			if (measured)
			{
				for (i = 0; i < 3; i++)
				{
					shift[i] -= cl.cmdsync_view.base.origin[i] * 0.125f;
					correction += fabsf (shift[i]);
				}
			}
		}
		/* Teleports and corrections beyond the legacy 80-unit limit snap. The
		 * limit applies to the correction itself, not to the forecast lead. */
		continuous = cl.cmdsync_view.valid && !teleport &&
			(measured ? correction <= 80 : distance <= 80);
		/* A snapshot without a new command keeps the curve's clock: restarting
		 * it would stretch the remaining motion and then catch up. */
		anchored = continuous && cl.cmdsync_view.sequence == current && cl.cmdsync_view.msec == msec;
		VectorCopy (origin, previous);
		VectorClear (velocity);
		VectorClear (display);
		if (continuous)
		{
			CL_CommandSyncViewSample (display, velocity);
			CL_CommandSyncViewOffset (offset);
			if (anchored)
			{
				VectorCopy (cl.cmdsync_view.start_velocity, velocity);
				for (i = 0; i < 3; i++)
					previous[i] = cl.cmdsync_view.start[i] + shift[i];
			}
			else
			{
				for (i = 0; i < 3; i++)
					previous[i] = display[i] + shift[i];
			}
			VectorAdd (display, offset, display);
		}
		else
		{
			VectorClear (cl.cmdsync_view.offset);
			cl.cmdsync_view.offset_duration = 0;
		}
		jump = !anchored && (pm->s.pm_flags & PMF_JUMP_HELD) &&
			(!cl.cmdsync_view.valid || !(cl.cmdsync_view.base.pm_flags & PMF_JUMP_HELD)) &&
			(!cl.cmdsync_view.valid || pm->s.velocity[2] > cl.cmdsync_view.base.velocity[2]);
		cl.cmdsync_view.valid = true;
		cl.cmdsync_view.sequence = current;
		if (!anchored)
			cl.cmdsync_view.time = CL_PresentationTime ();
		cl.cmdsync_view.msec = msec;
		cl.cmdsync_view.base = pm->s;
		cl.cmdsync_view.forecast = forecast.s;
		cl.cmdsync_view.next_forecast = next.s;
		VectorCopy (previous, cl.cmdsync_view.start);
		for (i = 0; i < 3; i++)
		{
			cl.cmdsync_view.end[i] = forecast.s.origin[i] * 0.125f;
			cl.cmdsync_view.next_end[i] = next.s.origin[i] * 0.125f;
		}
		for (i = 0; i < 3; i++)
		{
			cl.cmdsync_view.start_velocity[i] = velocity[i];
			cl.cmdsync_view.end_velocity[i] = (cl.cmdsync_view.end[i] - origin[i]) / msec;
			if (i == 2)
				cl.cmdsync_view.end_velocity[i] = forecast.s.velocity[i] * 0.000125f;
			/* Monotone tangents prevent overshoot on stops and reversals. */
			slope = (cl.cmdsync_view.end[i] - previous[i]) / (msec + 8.0f);
			/* A committed jump starts rising immediately. Zero initial curve
			 * acceleration avoids a slow start followed by a catch-up pulse. */
			if (i == 2 && jump)
				cl.cmdsync_view.start_velocity[i] =
					1.5f * slope - 0.5f * cl.cmdsync_view.end_velocity[i];
			limit = 3 * fabsf (slope);
			if (cl.cmdsync_view.start_velocity[i] * slope <= 0)
				cl.cmdsync_view.start_velocity[i] = 0;
			else if (fabsf (cl.cmdsync_view.start_velocity[i]) > limit)
				cl.cmdsync_view.start_velocity[i] = 3 * slope;
			if (cl.cmdsync_view.end_velocity[i] * slope <= 0)
				cl.cmdsync_view.end_velocity[i] = 0;
			else if (fabsf (cl.cmdsync_view.end_velocity[i]) > limit)
				cl.cmdsync_view.end_velocity[i] = 3 * slope;

			/* The second segment continues with the first one's final tangent,
			 * under the same monotone limits for its own endpoints. */
			slope = (cl.cmdsync_view.next_end[i] - cl.cmdsync_view.end[i]) / msec;
			cl.cmdsync_view.next_start_velocity[i] = cl.cmdsync_view.end_velocity[i];
			cl.cmdsync_view.next_end_velocity[i] = slope;
			if (i == 2)
				cl.cmdsync_view.next_end_velocity[i] = next.s.velocity[i] * 0.000125f;
			limit = 3 * fabsf (slope);
			if (cl.cmdsync_view.next_start_velocity[i] * slope <= 0)
				cl.cmdsync_view.next_start_velocity[i] = 0;
			else if (fabsf (cl.cmdsync_view.next_start_velocity[i]) > limit)
				cl.cmdsync_view.next_start_velocity[i] = 3 * slope;
			if (cl.cmdsync_view.next_end_velocity[i] * slope <= 0)
				cl.cmdsync_view.next_end_velocity[i] = 0;
			else if (fabsf (cl.cmdsync_view.next_end_velocity[i]) > limit)
				cl.cmdsync_view.next_end_velocity[i] = 3 * slope;
		}
		if (continuous && (anchored || correction > 0))
		{
			/* Keep the displayed position. The difference fades by the server
			 * time of the snapshot that brought it, as backlerp does, and at
			 * least over one command when that snapshot arrived late. */
			frame_msec = cl.settings[SVSET_FPS] > 0 ? 1000 / cl.settings[SVSET_FPS] : 100;
			duration = (float)(cl.frame.servertime - cl.time);
			if (duration > frame_msec)
				duration = (float)frame_msec;
			if (duration < msec)
				duration = (float)msec;
			CL_CommandSyncViewSample (origin, velocity);
			for (i = 0; i < 3; i++)
				cl.cmdsync_view.offset[i] = display[i] - origin[i];
			cl.cmdsync_view.offset_time = CL_PresentationTime ();
			cl.cmdsync_view.offset_duration = duration;
		}
	}
	CL_CommandSyncViewSample (cl.predicted_origin, velocity);
	CL_CommandSyncViewOffset (offset);
	VectorAdd (cl.predicted_origin, offset, cl.predicted_origin);
}

/*
=================
CL_PredictMovement

Sets cl.predicted_origin and cl.predicted_angles
=================
*/
void CL_PredictMovement (void)
{
	static int	last_step_frame = 0;
	int			ack, current;
	int			frame;
	int			oldframe;
	usercmd_t	*cmd;
	pmove_new_t		pm;
	int			step;
	int			oldz;
	int jump_command;
	qboolean command_sync = CL_AsyncCommandSync ();
	/* Demos freeze the player (PM_FREEZE), so there is nothing to forecast;
	 * the legacy error offset interpolates their snapshots instead. */
	qboolean frozen = cl.attractloop || cl.frame.playerstate.pmove.pm_type == PM_FREEZE;
	usercmd_t preview;
	vec3_t preview_angles;


	if (command_sync && cls.state == ca_active && !cl_paused->intvalue)
		CL_PreviewCmd (&preview, preview_angles);
	else
		VectorCopy (cl.viewangles, preview_angles);
	if (!command_sync || cls.state != ca_active || cl_paused->intvalue ||
		!cl_predict->intvalue || (cl.frame.playerstate.pmove.pm_flags & PMF_NO_PREDICTION) || frozen)
		cl.cmdsync_view.valid = false;
	if (cls.state != ca_active || cl_paused->intvalue)
	{
		CL_JumpClear ();
		return;
	}

	if (!cl_predict->intvalue || (cl.frame.playerstate.pmove.pm_flags & PMF_NO_PREDICTION))
	{
		CL_JumpClear ();
		cl.predicted_angles[0] = preview_angles[0] + SHORT2ANGLE (cl.frame.playerstate.pmove.delta_angles[0]);
		cl.predicted_angles[1] = preview_angles[1] + SHORT2ANGLE (cl.frame.playerstate.pmove.delta_angles[1]);
		cl.predicted_angles[2] = preview_angles[2] + SHORT2ANGLE (cl.frame.playerstate.pmove.delta_angles[2]);
		return;
	}
	//Com_Printf ("predicting %d...\n",rand());

	ack = cls.netchan.incoming_acknowledged;
	current = cls.netchan.outgoing_sequence;

	// if we are too far out of date, just freeze
	if (current - ack >= CMD_BACKUP)
	{
		if (cl_showmiss->intvalue)
			Com_Printf ("exceeded CMD_BACKUP\n", LOG_CLIENT);
		cl.cmdsync_view.valid = false;
		CL_JumpClear ();
		return;	
	}

	// copy current state to pmove
	//memset (&pm, 0, sizeof(pm));
	
	/*pm.groundentity = NULL;
	pm.numtouch = 0;
	pm.snapinitial = false;
	pm.touchents = NULL;
	VectorClear (pm.viewangles);
	pm.viewheight = 0;
	pm.waterlevel = 0;
	pm.watertype = 0;*/

	pm.snapinitial = false;
	pm.trace = CL_PMTrace;
	pm.pointcontents = CL_PMpointcontents;
	pm.s = cl.frame.playerstate.pmove;

	VectorClear (pm.viewangles);
	if (CL_AsyncCommandSync ())
	{
		/* An ACK can leave no commands to replay on this render frame. */
		pm.viewangles[0] = cl.viewangles[0] + SHORT2ANGLE (pm.s.delta_angles[0]);
		pm.viewangles[1] = cl.viewangles[1] + SHORT2ANGLE (pm.s.delta_angles[1]);
		pm.viewangles[2] = cl.viewangles[2] + SHORT2ANGLE (pm.s.delta_angles[2]);
	}

//	SCR_DebugGraph (current - ack - 1, 0);

	frame = 0;

	if (cl.enhancedServer)
	{
		//FastVectorCopy (cl.frame.playerstate.mins, pm.mins);
		//FastVectorCopy (cl.frame.playerstate.maxs, pm.maxs);
	}
	else
	{
		VectorSet (pm.mins, -16, -16, -24);
		VectorSet (pm.maxs,  16,  16, 32);
	}

	if (pm.s.pm_type == PM_SPECTATOR && cls.serverProtocol == PROTOCOL_R1Q2)
		pm.multiplier = 2;
	else
		pm.multiplier = 1;

	pm.enhanced = cl.enhancedServer;
	pm.strafehack = cl.strafeHack;
	jump_command = CL_JumpLastCommand (ack, current, CL_AsyncMode () != 0 && !command_sync);
	/* Mode 2 renders between commands. Once a server frame acknowledges every
	 * sent command, nothing is replayed until the next one; keep the sample of
	 * the latest command rather than hiding the strafe helper and switching
	 * the speed display to server velocity. Every early return above clears
	 * the sample, so no state change can leave a stale one. A retained sample
	 * must also match the acknowledging snapshot, or a teleport, recall or
	 * push would keep showing the old speed and yaw. */
	if (!command_sync || jump_command >= 0 ||
		!CL_JumpSampleConfirmed (&cl.frame.playerstate.pmove))
		CL_JumpResetPrediction ();

	if (CL_AsyncMode () && !command_sync)
	{
		// run frames
		while (++ack <= current) //jec - changed '<' to '<=' cause current is our pending cmd.
		{
			frame = ack & (CMD_BACKUP-1);
			cmd = &cl.cmds[frame];

			if (!cmd->msec)
				continue; //jec - ignore 'null' usercmd entries.

			pm.cmd = *cmd;

			CL_JumpBeginCommand (ack == jump_command);
			Pmove (&pm);
			CL_JumpEndCommand (&pm);

			// save for debug checking
			VectorCopy (pm.s.origin, cl.predicted_origins[frame]);
			cl.predicted_sequences[frame] = ack + 1;
		}

		switch (cl_smoothsteps->intvalue)
		{
			case 3:
				//get immediate results of this prediction vs last one
				step = pm.s.origin[2] - (int)(cl.predicted_origin[2] * 8);

				//r1ch: treat only some units as steps
				if (((step > 62 && step < 66) || (step > 94 && step < 98) || (step > 126 && step < 130)) && !VectorCompare (pm.s.velocity, vec3_origin) && (pm.s.pm_flags & PMF_ON_GROUND))
				{
					cl.predicted_step = step * 0.125f;
					cl.predicted_step_time = cls.realtime - (int)(cls.frametime * 500);
				}
				break;

			case 2:
				//r1ch: make difference more aggressive
				ack--;
				/* intentional fall through */
			case 1:
				oldframe = (ack-2) & (CMD_BACKUP-1);
				oldz = cl.predicted_origins[oldframe][2];
				step = pm.s.origin[2] - oldz;

				if (last_step_frame != current && step > 63 && step < 160 && (pm.s.pm_flags & PMF_ON_GROUND) )
				{
					cl.predicted_step = step * 0.125f;
					cl.predicted_step_time = cls.realtime - (int)(cls.frametime * 500);
					last_step_frame = current;
				}
				break;
		}

	}
	else
	{
		// run frames
		while (++ack < current)
		{
			frame = ack & (CMD_BACKUP-1);
			cmd = &cl.cmds[frame];

			pm.cmd = *cmd;

			CL_JumpBeginCommand (ack == jump_command);
			Pmove (&pm);
			CL_JumpEndCommand (&pm);

			// save for debug checking
			VectorCopy (pm.s.origin, cl.predicted_origins[frame]);
			cl.predicted_sequences[frame] = ack + 1;
		}

		oldframe = (ack-2) & (CMD_BACKUP-1);
		oldz = cl.predicted_origins[oldframe][2];
		step = pm.s.origin[2] - oldz;
		if (!command_sync &&
			step > 63 && step < 160 && (pm.s.pm_flags & PMF_ON_GROUND))
		{
			cl.predicted_step = step * 0.125f;
			cl.predicted_step_time = cls.realtime - (int)(cls.frametime * 500);
		}
	}

	if (command_sync)
	{
		/* The interpolated forecast owns step presentation in this mode. */
		cl.predicted_step = 0;
		pm.viewangles[0] = preview_angles[0] + SHORT2ANGLE (pm.s.delta_angles[0]);
		pm.viewangles[1] = preview_angles[1] + SHORT2ANGLE (pm.s.delta_angles[1]);
		pm.viewangles[2] = preview_angles[2] + SHORT2ANGLE (pm.s.delta_angles[2]);
	}

	// copy results out for rendering
	cl.predicted_origin[0] = pm.s.origin[0]*0.125f;
	cl.predicted_origin[1] = pm.s.origin[1]*0.125f;
	cl.predicted_origin[2] = pm.s.origin[2]*0.125f;

	if (command_sync && !frozen)
		CL_CommandSyncView (&pm, current);

	FastVectorCopy (pm.viewangles, cl.predicted_angles);
}
