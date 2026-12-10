/*
 * ASIO driver over JACK, Unix side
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

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <dlfcn.h>
#include <pthread.h>
#include <semaphore.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"

#include "wine/debug.h"
#include "unixlib.h"

WINE_DEFAULT_DEBUG_CHANNEL(asiojack);

/* The subset of the public JACK API we use (https://jackaudio.org/api/), loaded at run time. */
typedef struct _jack_client jack_client_t;
typedef struct _jack_port jack_port_t;
typedef uint32_t jack_nframes_t;
typedef struct { jack_nframes_t min, max; } jack_latency_range_t;

enum { JackNoStartServer = 0x01 };
enum { JackPortIsInput = 0x1, JackPortIsOutput = 0x2, JackPortIsPhysical = 0x4 };
enum { JackCaptureLatency, JackPlaybackLatency };
static const char audio_type[] = "32 bit float mono audio";

jack_client_t *jack_client_open( const char *name, int options, int *status, ... );
int jack_client_close( jack_client_t *client );
int jack_activate( jack_client_t *client );
int jack_deactivate( jack_client_t *client );
int jack_set_process_callback( jack_client_t *client, int (*cb)(jack_nframes_t, void *), void *arg );
int jack_set_buffer_size_callback( jack_client_t *client, int (*cb)(jack_nframes_t, void *), void *arg );
int jack_set_sample_rate_callback( jack_client_t *client, int (*cb)(jack_nframes_t, void *), void *arg );
void jack_on_shutdown( jack_client_t *client, void (*cb)(void *), void *arg );
jack_nframes_t jack_get_sample_rate( jack_client_t *client );
jack_nframes_t jack_get_buffer_size( jack_client_t *client );
int jack_set_buffer_size( jack_client_t *client, jack_nframes_t nframes );
jack_port_t *jack_port_register( jack_client_t *client, const char *name, const char *type,
                                 unsigned long flags, unsigned long buffer_size );
void *jack_port_get_buffer( jack_port_t *port, jack_nframes_t nframes );
const char *jack_port_name( const jack_port_t *port );
jack_port_t *jack_port_by_name( jack_client_t *client, const char *name );
const char **jack_get_ports( jack_client_t *client, const char *name_pattern, const char *type_pattern,
                             unsigned long flags );
int jack_connect( jack_client_t *client, const char *source, const char *destination );
void jack_free( void *ptr );
void jack_port_get_latency_range( jack_port_t *port, int mode, jack_latency_range_t *range );
int jack_client_real_time_priority( jack_client_t *client );

#define MAKE_FUNCPTR(f) static typeof(f) *p_##f
MAKE_FUNCPTR(jack_client_open);
MAKE_FUNCPTR(jack_client_close);
MAKE_FUNCPTR(jack_activate);
MAKE_FUNCPTR(jack_deactivate);
MAKE_FUNCPTR(jack_set_process_callback);
MAKE_FUNCPTR(jack_set_buffer_size_callback);
MAKE_FUNCPTR(jack_set_sample_rate_callback);
MAKE_FUNCPTR(jack_on_shutdown);
MAKE_FUNCPTR(jack_get_sample_rate);
MAKE_FUNCPTR(jack_get_buffer_size);
MAKE_FUNCPTR(jack_set_buffer_size);
MAKE_FUNCPTR(jack_port_register);
MAKE_FUNCPTR(jack_port_get_buffer);
MAKE_FUNCPTR(jack_port_name);
MAKE_FUNCPTR(jack_port_by_name);
MAKE_FUNCPTR(jack_get_ports);
MAKE_FUNCPTR(jack_connect);
MAKE_FUNCPTR(jack_free);
MAKE_FUNCPTR(jack_port_get_latency_range);
MAKE_FUNCPTR(jack_client_real_time_priority);
#undef MAKE_FUNCPTR

/* one client per process */
static void *libjack;
static NTSTATUS load_status;
static jack_client_t *client;
static jack_port_t *ports[2 * ASIOJACK_MAX_CHANNELS]; /* inputs first, then outputs */
static UINT32 n_in, n_out;
static jack_nframes_t rate, size;
static BOOL active, prio_set, handed_out;
static UINT64 handed_pos;

/* shared with the JACK threads */
static float *buffers;
static UINT32 frames;
static int running, shut_down, size_changed, rate_changed;
static UINT32 missed;
static sem_t go_sem, done_sem;
static UINT64 done_pos;
static UINT32 idx, cycle_idx;
static UINT64 position, cycle_pos, cycle_time;

static NTSTATUS load_jack(void)
{
    void *handle;

    if (libjack || load_status) return load_status;
    if (!(handle = dlopen( "libjack.so.0", RTLD_NOW )))
    {
        ERR( "failed to load libjack.so.0: %s\n", dlerror() );
        return load_status = STATUS_DLL_NOT_FOUND;
    }
#define LOAD_FUNCPTR(f) \
    if (!(p_##f = dlsym( handle, #f ))) \
    { \
        ERR( "failed to load %s from libjack.so.0\n", #f ); \
        dlclose( handle ); \
        return load_status = STATUS_ENTRYPOINT_NOT_FOUND; \
    }
    LOAD_FUNCPTR(jack_client_open)
    LOAD_FUNCPTR(jack_client_close)
    LOAD_FUNCPTR(jack_activate)
    LOAD_FUNCPTR(jack_deactivate)
    LOAD_FUNCPTR(jack_set_process_callback)
    LOAD_FUNCPTR(jack_set_buffer_size_callback)
    LOAD_FUNCPTR(jack_set_sample_rate_callback)
    LOAD_FUNCPTR(jack_on_shutdown)
    LOAD_FUNCPTR(jack_get_sample_rate)
    LOAD_FUNCPTR(jack_get_buffer_size)
    LOAD_FUNCPTR(jack_set_buffer_size)
    LOAD_FUNCPTR(jack_port_register)
    LOAD_FUNCPTR(jack_port_get_buffer)
    LOAD_FUNCPTR(jack_port_name)
    LOAD_FUNCPTR(jack_port_by_name)
    LOAD_FUNCPTR(jack_get_ports)
    LOAD_FUNCPTR(jack_connect)
    LOAD_FUNCPTR(jack_free)
    LOAD_FUNCPTR(jack_port_get_latency_range)
    LOAD_FUNCPTR(jack_client_real_time_priority)
#undef LOAD_FUNCPTR
    libjack = handle;
    return STATUS_SUCCESS;
}

/* Wakes the PE waiter, without piling up posts it has not consumed yet. */
static void wake(void)
{
    int value;
    if (!sem_getvalue( &go_sem, &value ) && value <= 0) sem_post( &go_sem );
}

static void silence_outputs( jack_nframes_t nframes )
{
    UINT32 i;
    for (i = 0; i < n_out; i++) memset( p_jack_port_get_buffer( ports[n_in + i], nframes ), 0, nframes * sizeof(float) );
}

/* JACK real-time thread: no Wine calls, no logging, no allocation, only bounded waits. */
static int process_cb( jack_nframes_t nframes, void *arg )
{
    float *in, *out;
    struct timespec ts;
    UINT64 period;
    BOOL ok = FALSE;
    UINT32 i;

    if (!__atomic_load_n( &running, __ATOMIC_ACQUIRE ))
    {
        silence_outputs( nframes );
        return 0;
    }
    if (nframes != frames)
    {
        __atomic_store_n( &size_changed, 1, __ATOMIC_RELEASE );
        wake();
        silence_outputs( nframes );
        return 0;
    }

    in = buffers + idx * n_in * frames;
    out = buffers + (2 * n_in + idx * n_out) * frames;
    for (i = 0; i < n_in; i++)
        memcpy( in + i * frames, p_jack_port_get_buffer( ports[i], nframes ), nframes * sizeof(float) );

    clock_gettime( CLOCK_MONOTONIC, &ts );
    /* shortcut: the PE side reads these without a lock, torn only if it wakes over a period late */
    cycle_idx = idx;
    cycle_pos = position;
    cycle_time = ts.tv_sec * 1000000000ull + ts.tv_nsec;
    wake();

    period = (UINT64)nframes * 1000000000 / (rate ? rate : 48000);
    clock_gettime( CLOCK_REALTIME, &ts );
    ts.tv_nsec += period % 1000000000;
    ts.tv_sec += period / 1000000000 + ts.tv_nsec / 1000000000;
    ts.tv_nsec %= 1000000000;
    for (;;)
    {
        if (sem_timedwait( &done_sem, &ts ))
        {
            if (errno == EINTR) continue;
            break;
        }
        /* a late completion of an earlier cycle does not count */
        if ((ok = __atomic_load_n( &done_pos, __ATOMIC_ACQUIRE ) == position)) break;
    }

    if (ok)
    {
        for (i = 0; i < n_out; i++)
            memcpy( p_jack_port_get_buffer( ports[n_in + i], nframes ), out + i * frames, nframes * sizeof(float) );
    }
    else
    {
        silence_outputs( nframes );
        __atomic_add_fetch( &missed, 1, __ATOMIC_RELAXED );
    }
    position += nframes;
    idx ^= 1;
    return 0;
}

static int buffer_size_cb( jack_nframes_t nframes, void *arg )
{
    if (nframes == size) return 0;
    size = nframes;
    __atomic_store_n( &size_changed, 1, __ATOMIC_RELEASE );
    wake();
    return 0;
}

static int sample_rate_cb( jack_nframes_t nframes, void *arg )
{
    if (nframes == rate) return 0;
    rate = nframes;
    __atomic_store_n( &rate_changed, 1, __ATOMIC_RELEASE );
    wake();
    return 0;
}

static void shutdown_cb( void *arg )
{
    __atomic_store_n( &shut_down, 1, __ATOMIC_RELEASE );
    sem_post( &go_sem );
}

static UINT32 physical_latency( unsigned long flags, int mode )
{
    const char **names = p_jack_get_ports( client, NULL, audio_type, JackPortIsPhysical | flags );
    jack_latency_range_t range;
    jack_port_t *port;
    UINT32 i, ret = 0;

    for (i = 0; names && names[i]; i++)
    {
        if (!(port = p_jack_port_by_name( client, names[i] ))) continue;
        p_jack_port_get_latency_range( port, mode, &range );
        if (range.max > ret) ret = range.max;
    }
    if (names) p_jack_free( names );
    return ret;
}

/* the sound card part of a port name: PipeWire's "alsa_input.usb-X-00.profile:capture_FL" and
 * "alsa_output.usb-X-00.profile:playback_FL" both give "usb-X-00", plain JACK's "system:..." gives "system" */
static void device_key( const char *name, char *key, size_t size )
{
    const char *start = name, *end = strchr( name, ':' ), *dot;

    if (!end) end = name + strlen( name );
    if ((dot = memchr( start, '.', end - start )))
    {
        start = dot + 1;
        if ((dot = memchr( start, '.', end - start ))) end = dot;
    }
    snprintf( key, size, "%.*s", (int)(end - start), start );
}

/* Playback ports are taken in order and remember their card in device; capture ports
 * prefer that card, so the inputs don't end up on another device such as a webcam. */
static void connect_physical( unsigned long flags, jack_port_t **ours, UINT32 count, char *device, size_t size )
{
    const char **names = p_jack_get_ports( client, NULL, audio_type, JackPortIsPhysical | flags );
    BOOL capture = flags & JackPortIsOutput;
    const char *name;
    char key[256];
    UINT32 i, n = 0, pass;
    int ret;

    for (pass = 0; pass < 2 && names; pass++)
    {
        for (i = 0; names[i] && n < count; i++)
        {
            device_key( names[i], key, sizeof(key) );
            /* capture: same card on the first pass, the others on the second */
            if (capture ? (UINT32)!strcmp( key, device ) != !pass : pass) continue;
            if (!*device) snprintf( device, size, "%s", key );
            name = p_jack_port_name( ours[n++] );
            if (capture) ret = p_jack_connect( client, names[i], name );
            else ret = p_jack_connect( client, name, names[i] );
            TRACE( "%s <-> %s: %d\n", debugstr_a(names[i]), debugstr_a(name), ret );
        }
    }
    if (names) p_jack_free( names );
}

static NTSTATUS asiojack_stop( void *args )
{
    TRACE( "client %p, active %d\n", client, active );

    __atomic_store_n( &running, 0, __ATOMIC_RELEASE );
    if (!client) return STATUS_SUCCESS;
    wake();
    /* deactivation waits for the process callback, so the PE buffers are untouched afterwards */
    if (active && !__atomic_load_n( &shut_down, __ATOMIC_ACQUIRE )) p_jack_deactivate( client );
    active = FALSE;
    return STATUS_SUCCESS;
}

static NTSTATUS asiojack_close( void *args )
{
    TRACE( "client %p\n", client );

    if (!client) return STATUS_SUCCESS;
    asiojack_stop( NULL );
    p_jack_client_close( client );
    client = NULL;
    shut_down = 0;
    sem_destroy( &go_sem );
    sem_destroy( &done_sem );
    return STATUS_SUCCESS;
}

static NTSTATUS asiojack_open( void *args )
{
    struct jack_open_params *params = args;
    NTSTATUS status;
    char name[16];
    int jack_status = 0;
    UINT32 i;

    params->client_name[sizeof(params->client_name) - 1] = 0;
    TRACE( "name %s, inputs %u, outputs %u\n", debugstr_a(params->client_name), params->inputs, params->outputs );

    if (client) return STATUS_DEVICE_BUSY;
    if ((status = load_jack())) return status;
    if (!(client = p_jack_client_open( params->client_name, JackNoStartServer, &jack_status )))
    {
        WARN( "cannot connect to the JACK server, status %#x\n", jack_status );
        return STATUS_DEVICE_NOT_CONNECTED;
    }
    sem_init( &go_sem, 0, 0 );
    sem_init( &done_sem, 0, 0 );

    n_in = min( params->inputs, ASIOJACK_MAX_CHANNELS );
    n_out = min( params->outputs, ASIOJACK_MAX_CHANNELS );
    for (i = 0; i < n_in + n_out; i++)
    {
        if (i < n_in) snprintf( name, sizeof(name), "in_%u", i + 1 );
        else snprintf( name, sizeof(name), "out_%u", i - n_in + 1 );
        if (!(ports[i] = p_jack_port_register( client, name, audio_type,
                                               i < n_in ? JackPortIsInput : JackPortIsOutput, 0 )))
        {
            ERR( "failed to register port %s\n", name );
            asiojack_close( NULL );
            return STATUS_UNSUCCESSFUL;
        }
    }

    rate = p_jack_get_sample_rate( client );
    size = p_jack_get_buffer_size( client );
    p_jack_set_process_callback( client, process_cb, NULL );
    p_jack_set_buffer_size_callback( client, buffer_size_cb, NULL );
    p_jack_set_sample_rate_callback( client, sample_rate_cb, NULL );
    p_jack_on_shutdown( client, shutdown_cb, NULL );

    params->sample_rate = rate;
    params->buffer_size = size;
    params->input_latency = physical_latency( JackPortIsOutput, JackCaptureLatency );
    params->output_latency = physical_latency( JackPortIsInput, JackPlaybackLatency );
    TRACE( "client %p, rate %u, size %u, latency %u/%u\n", client, rate, size,
           params->input_latency, params->output_latency );
    return STATUS_SUCCESS;
}

static NTSTATUS asiojack_set_buffer_size( void *args )
{
    struct jack_set_buffer_size_params *params = args;
    int ret;

    TRACE( "frames %u\n", params->frames );

    if (!client) return STATUS_INVALID_HANDLE;
    /* PipeWire only applies the requested size (node.force-quantum) to an active client */
    if (!active && !p_jack_activate( client )) active = TRUE;
    ret = p_jack_set_buffer_size( client, params->frames );
    TRACE( "ret %d, size now %u\n", ret, p_jack_get_buffer_size( client ) );
    return ret ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

static NTSTATUS asiojack_get_buffer_size( void *args )
{
    struct jack_open_params *params = args;

    if (!client) return STATUS_INVALID_HANDLE;
    /* the physical latencies follow the period, so refresh them too */
    params->sample_rate = p_jack_get_sample_rate( client );
    params->buffer_size = p_jack_get_buffer_size( client );
    params->input_latency = physical_latency( JackPortIsOutput, JackCaptureLatency );
    params->output_latency = physical_latency( JackPortIsInput, JackPlaybackLatency );
    TRACE( "rate %u, size %u, latency %u/%u\n", params->sample_rate, params->buffer_size,
           params->input_latency, params->output_latency );
    return STATUS_SUCCESS;
}

static NTSTATUS asiojack_start( void *args )
{
    const struct jack_start_params *params = args;

    TRACE( "buffers %#llx, frames %u, autoconnect %u\n", (unsigned long long)params->buffers,
           params->frames, params->autoconnect );

    if (!client) return STATUS_INVALID_HANDLE;
    if (__atomic_load_n( &shut_down, __ATOMIC_ACQUIRE )) return STATUS_DEVICE_NOT_CONNECTED;

    buffers = (float *)(ULONG_PTR)params->buffers;
    frames = params->frames;
    position = idx = 0;
    done_pos = ~(UINT64)0;
    handed_out = prio_set = FALSE;
    size_changed = rate_changed = 0;
    missed = 0;
    while (!sem_trywait( &go_sem ));
    while (!sem_trywait( &done_sem ));
    __atomic_store_n( &running, 1, __ATOMIC_RELEASE );

    /* may already be active from set_buffer_size; process_cb ignores us until running is set */
    if (!active && p_jack_activate( client ))
    {
        ERR( "jack_activate failed\n" );
        __atomic_store_n( &running, 0, __ATOMIC_RELEASE );
        return STATUS_UNSUCCESSFUL;
    }
    active = TRUE;
    if (params->autoconnect)
    {
        char device[256] = "";

        connect_physical( JackPortIsInput, ports + n_in, n_out, device, sizeof(device) );
        connect_physical( JackPortIsOutput, ports, n_in, device, sizeof(device) );
    }
    return STATUS_SUCCESS;
}

static NTSTATUS asiojack_wait_cycle( void *args )
{
    struct jack_wait_cycle_params *params = args;
    struct sched_param sp;
    UINT32 count;
    int ret;

    TRACE( "%p\n", params );

    if (!prio_set && client)
    {
        sp.sched_priority = p_jack_client_real_time_priority( client ) - 1;
        if (sp.sched_priority <= 0) sp.sched_priority = 70;
        ret = pthread_setschedparam( pthread_self(), SCHED_FIFO, &sp );
        TRACE( "SCHED_FIFO priority %d: %s\n", sp.sched_priority, ret ? strerror( ret ) : "ok" );
        prio_set = TRUE;
    }
    if (handed_out)
    {
        __atomic_store_n( &done_pos, handed_pos, __ATOMIC_RELEASE );
        sem_post( &done_sem );
        handed_out = FALSE;
    }
    if (client && __atomic_load_n( &running, __ATOMIC_ACQUIRE ) && !__atomic_load_n( &shut_down, __ATOMIC_ACQUIRE ))
        while (sem_wait( &go_sem ) && errno == EINTR);

    if ((count = __atomic_exchange_n( &missed, 0, __ATOMIC_RELAXED )))
        WARN( "%u cycles missed the deadline and were silenced\n", count );

    params->sample_rate = rate;
    params->buffer_size = size;
    params->index = 0;
    params->sample_position = params->system_time = 0;
    if (!__atomic_load_n( &running, __ATOMIC_ACQUIRE )) params->status = JACK_CYCLE_STOPPED;
    else if (__atomic_load_n( &shut_down, __ATOMIC_ACQUIRE )) params->status = JACK_CYCLE_SHUTDOWN;
    else if (__atomic_exchange_n( &size_changed, 0, __ATOMIC_ACQ_REL )) params->status = JACK_CYCLE_BUFFER_SIZE_CHANGED;
    else if (__atomic_exchange_n( &rate_changed, 0, __ATOMIC_ACQ_REL )) params->status = JACK_CYCLE_SAMPLE_RATE_CHANGED;
    else
    {
        params->status = JACK_CYCLE_OK;
        params->index = cycle_idx;
        params->sample_position = handed_pos = cycle_pos;
        params->system_time = cycle_time;
        handed_out = TRUE;
    }
    TRACE( "status %u, index %u, position %s\n", params->status, params->index,
           wine_dbgstr_longlong( params->sample_position ) );
    return STATUS_SUCCESS;
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    asiojack_open,
    asiojack_close,
    asiojack_set_buffer_size,
    asiojack_start,
    asiojack_stop,
    asiojack_wait_cycle,
    asiojack_get_buffer_size,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_funcs) == unix_funcs_count );

#ifdef _WIN64

/* all params structs have fixed-size fields */
const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    asiojack_open,
    asiojack_close,
    asiojack_set_buffer_size,
    asiojack_start,
    asiojack_stop,
    asiojack_wait_cycle,
    asiojack_get_buffer_size,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_wow64_funcs) == unix_funcs_count );

#endif /* _WIN64 */
