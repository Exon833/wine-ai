/*
 * ASIO driver over JACK, Unix interface
 *
 * Copyright 2026 wine-ai contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "wine/unixlib.h"

/* All fields have fixed sizes, so 32-bit (WoW64) callers use the same functions. */

#define ASIOJACK_MAX_CHANNELS 32

/* also used by jack_get_buffer_size, which refreshes the out fields */
struct jack_open_params
{
    char   client_name[64]; /* in: JACK client name */
    UINT32 inputs;          /* in: number of capture ports to register */
    UINT32 outputs;         /* in: number of playback ports to register */
    UINT32 sample_rate;     /* out */
    UINT32 buffer_size;     /* out: current JACK period in frames */
    UINT32 input_latency;   /* out: frames, from the connected physical ports */
    UINT32 output_latency;  /* out */
};

struct jack_set_buffer_size_params
{
    UINT32 frames;          /* in */
};

/* float32 buffers allocated by the PE side: in[2][inputs][frames], then out[2][outputs][frames] */
struct jack_start_params
{
    UINT64 buffers;         /* in: address of the block */
    UINT32 frames;          /* in */
    UINT32 autoconnect;     /* in: connect to the physical ports */
};

enum jack_cycle_status
{
    JACK_CYCLE_OK,
    JACK_CYCLE_STOPPED,              /* stop() was called, leave the loop */
    JACK_CYCLE_SHUTDOWN,             /* the JACK server went away */
    JACK_CYCLE_BUFFER_SIZE_CHANGED,
    JACK_CYCLE_SAMPLE_RATE_CHANGED,
};

/* Signals that the previous cycle's output is ready (if any), then waits for the next one.
 * The first call also gives the calling thread real-time priority when allowed. */
struct jack_wait_cycle_params
{
    UINT32 status;          /* out: enum jack_cycle_status */
    UINT32 index;           /* out: double buffer half to process */
    UINT64 sample_position; /* out: frames since start */
    UINT64 system_time;     /* out: nanoseconds, CLOCK_MONOTONIC */
    UINT32 sample_rate;     /* out */
    UINT32 buffer_size;     /* out */
};

enum asiojack_funcs
{
    unix_jack_open,
    unix_jack_close,
    unix_jack_set_buffer_size,
    unix_jack_start,
    unix_jack_stop,
    unix_jack_wait_cycle,
    unix_jack_get_buffer_size,
    unix_funcs_count
};
