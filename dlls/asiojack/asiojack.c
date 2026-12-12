/*
 * Wine-AI JACK Driver: an ASIO-compatible driver over JACK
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

/* ASIO is a registered trademark of Steinberg Media Technologies GmbH.
 * The struct layouts and constants below are interface facts for interoperability,
 * written from public descriptions, e.g.
 * https://docs.rs/asio-sys/0.3.0/src/asio_sys/bindings/mod.rs.html (struct layouts, selectors),
 * https://docs.rs/asio-sys/0.3.0/src/asio_sys/bindings/errors.rs.html (error codes) and
 * https://www.un4seen.com/doc/bassasio/BASS_ASIO_Future.html (future() selectors). */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "winuser.h"
#include "mmsystem.h"
#include "objbase.h"
#include "initguid.h"
#include "asiojack_classes.h"

#include "wine/asm.h"
#include "wine/debug.h"
#include "unixlib.h"
#include "resource.h"

WINE_DEFAULT_DEBUG_CHANNEL(asiojack);

#define ASE_OK                  0
#define ASE_SUCCESS             0x3f4847a0
#define ASE_NotPresent          -1000
#define ASE_HWMalfunction       -999
#define ASE_InvalidParameter    -998
#define ASE_InvalidMode         -997
#define ASE_NoClock             -995
#define ASE_NoMemory            -994

enum { kAsioSelectorSupported = 1, kAsioEngineVersion, kAsioResetRequest, kAsioBufferSizeChange,
       kAsioResyncRequest, kAsioLatenciesChanged, kAsioSupportsTimeInfo };

#define ASIOSTFloat32LSB 19

#pragma pack(push,4)
typedef struct { ULONG hi, lo; } ASIOSamples;

typedef struct
{
    double speed;
    ASIOSamples systemTime;
    ASIOSamples samplePosition;
    double sampleRate;
    ULONG flags;
    char reserved[12];
} ASIOTimeInfo;

typedef struct
{
    double speed;
    ASIOSamples timeCodeSamples;
    ULONG flags;
    char future[64];
} ASIOTimeCode;

typedef struct
{
    LONG reserved[4];
    ASIOTimeInfo timeInfo;
    ASIOTimeCode timeCode;
} ASIOTime;

typedef struct
{
    LONG isInput, channelNum;
    void *buffers[2];
} ASIOBufferInfo;

typedef struct
{
    LONG channel, isInput, isActive, channelGroup, type;
    char name[32];
} ASIOChannelInfo;

typedef struct
{
    LONG index, associatedChannel, associatedGroup, isCurrentSource;
    char name[32];
} ASIOClockSource;

typedef struct
{
    void (__cdecl *bufferSwitch)(LONG index, LONG direct);
    void (__cdecl *sampleRateDidChange)(double rate);
    LONG (__cdecl *asioMessage)(LONG selector, LONG value, void *message, double *opt);
    ASIOTime *(__cdecl *bufferSwitchTimeInfo)(ASIOTime *time, LONG index, LONG direct);
} ASIOCallbacks;
#pragma pack(pop)

struct asio
{
    const void * const *vtbl;
    LONG ref;
    char error[124];
    char client_name[64];
    DWORD inputs, outputs, autoconnect, buffer_size; /* buffer_size 0: follow JACK */
    BOOL open;
    struct jack_open_params jack;
    float *buffers;
    BOOL active[2][ASIOJACK_MAX_CHANNELS]; /* [isInput][channel] */
    ASIOCallbacks *callbacks;
    BOOL time_info;
    HANDLE thread, latency_timer;
    DWORD timer_tid; /* thread running latency_timer_proc */
    UINT32 reported_latency[2]; /* input, output: what getLatencies last returned */
    UINT32 prev_latency[2];     /* last measurement of latency_timer_proc */
    BOOL latency_settled;
    UINT64 position, time; /* of the last cycle; time in ns of timeGetTime() */
};

static void set_samples( ASIOSamples *s, UINT64 v )
{
    s->hi = v >> 32;
    s->lo = (ULONG)v;
}

static LONG asio_message( struct asio *This, LONG selector, LONG value )
{
    LONG ret = This->callbacks->asioMessage ? This->callbacks->asioMessage( selector, value, NULL, NULL ) : 0;
    TRACE( "selector %ld, value %ld -> %ld\n", selector, value, ret );
    return ret;
}

static void buffer_switch( struct asio *This, LONG index )
{
    ASIOTime t = {{0}};

    if (!This->time_info) return This->callbacks->bufferSwitch( index, TRUE );
    t.timeInfo.speed = 1.0;
    set_samples( &t.timeInfo.systemTime, This->time );
    set_samples( &t.timeInfo.samplePosition, This->position );
    t.timeInfo.sampleRate = This->jack.sample_rate;
    t.timeInfo.flags = 1 | 2 | 4 | 8; /* system time, sample position, sample rate and speed valid */
    This->callbacks->bufferSwitchTimeInfo( &t, index, TRUE );
}

static DWORD WINAPI callback_thread( void *arg )
{
    struct asio *This = arg;
    struct jack_wait_cycle_params p;

    TRACE( "started\n" );
    for (;;)
    {
        if (WINE_UNIX_CALL( unix_jack_wait_cycle, &p )) p.status = JACK_CYCLE_SHUTDOWN;
        switch (p.status)
        {
        case JACK_CYCLE_STOPPED:
            TRACE( "stopped\n" );
            return 0;
        case JACK_CYCLE_SHUTDOWN:
            WARN( "JACK went away\n" );
            asio_message( This, kAsioResetRequest, 0 );
            return 0;
        case JACK_CYCLE_BUFFER_SIZE_CHANGED:
            /* reported on every cycle until the host resets us, tell it only once */
            if (p.buffer_size == This->jack.buffer_size) break;
            WARN( "JACK buffer size changed to %u\n", p.buffer_size );
            This->jack.buffer_size = p.buffer_size;
            if (!asio_message( This, kAsioSelectorSupported, kAsioBufferSizeChange )
                    || !asio_message( This, kAsioBufferSizeChange, p.buffer_size ))
                asio_message( This, kAsioResetRequest, 0 );
            break;
        case JACK_CYCLE_SAMPLE_RATE_CHANGED:
            WARN( "JACK sample rate changed to %u\n", p.sample_rate );
            This->jack.sample_rate = p.sample_rate;
            This->callbacks->sampleRateDidChange( p.sample_rate );
            asio_message( This, kAsioResetRequest, 0 );
            break;
        default:
            This->position = p.sample_position;
            This->time = timeGetTime() * (UINT64)1000000;
            buffer_switch( This, p.index );
        }
    }
}

DEFINE_THISCALL_WRAPPER(asio_init, 8)
LONG __thiscall asio_init( struct asio *This, void *handle )
{
    char path[MAX_PATH], *name, *ext;
    DWORD size;
    NTSTATUS status;

    TRACE( "%p, %p\n", This, handle );

    if (This->open) return TRUE;
    size = sizeof(This->inputs);
    if (RegGetValueA( HKEY_CURRENT_USER, "Software\\Wine\\ASIO", "Inputs", RRF_RT_REG_DWORD, NULL, &This->inputs, &size ))
        This->inputs = 2;
    size = sizeof(This->outputs);
    if (RegGetValueA( HKEY_CURRENT_USER, "Software\\Wine\\ASIO", "Outputs", RRF_RT_REG_DWORD, NULL, &This->outputs, &size ))
        This->outputs = 2;
    size = sizeof(This->autoconnect);
    if (RegGetValueA( HKEY_CURRENT_USER, "Software\\Wine\\ASIO", "AutoConnect", RRF_RT_REG_DWORD, NULL, &This->autoconnect, &size ))
        This->autoconnect = 1;
    size = sizeof(This->buffer_size);
    if (RegGetValueA( HKEY_CURRENT_USER, "Software\\Wine\\ASIO", "BufferSize", RRF_RT_REG_DWORD, NULL, &This->buffer_size, &size ))
        This->buffer_size = 0;
    size = sizeof(This->client_name);
    if (RegGetValueA( HKEY_CURRENT_USER, "Software\\Wine\\ASIO", "ClientName", RRF_RT_REG_SZ, NULL, This->client_name, &size ))
    {
        strcpy( This->client_name, "wine" );
        if (GetModuleFileNameA( NULL, path, sizeof(path) ) && (name = strrchr( path, '\\' )) && name[1])
        {
            if ((ext = strrchr( ++name, '.' )) && ext != name) *ext = 0;
            lstrcpynA( This->client_name, name, sizeof(This->client_name) );
        }
    }
    This->inputs = min( This->inputs, ASIOJACK_MAX_CHANNELS );
    This->outputs = min( This->outputs, ASIOJACK_MAX_CHANNELS );
    TRACE( "client %s, inputs %lu, outputs %lu, autoconnect %lu\n", debugstr_a(This->client_name),
           This->inputs, This->outputs, This->autoconnect );

    memcpy( This->jack.client_name, This->client_name, sizeof(This->jack.client_name) );
    This->jack.inputs = This->inputs;
    This->jack.outputs = This->outputs;
    if ((status = WINE_UNIX_CALL( unix_jack_open, &This->jack )))
    {
        strcpy( This->error, status == STATUS_DLL_NOT_FOUND ? "libjack.so.0 not found (install pipewire-jack)"
                                                            : "JACK server not running" );
        WARN( "jack_open failed, status %#lx: %s\n", status, This->error );
        return FALSE;
    }
    TRACE( "rate %u, size %u, latency %u/%u\n", This->jack.sample_rate, This->jack.buffer_size,
           This->jack.input_latency, This->jack.output_latency );
    This->open = TRUE;
    return TRUE;
}

DEFINE_THISCALL_WRAPPER(asio_getDriverName, 8)
void __thiscall asio_getDriverName( struct asio *This, char *name )
{
    TRACE( "%p, %p\n", This, name );
    strcpy( name, "Wine-AI JACK Driver" );
}

DEFINE_THISCALL_WRAPPER(asio_getDriverVersion, 4)
LONG __thiscall asio_getDriverVersion( struct asio *This )
{
    TRACE( "%p\n", This );
    return 1;
}

DEFINE_THISCALL_WRAPPER(asio_getErrorMessage, 8)
void __thiscall asio_getErrorMessage( struct asio *This, char *string )
{
    TRACE( "%p, %p\n", This, string );
    strcpy( string, This->error );
}

/* PipeWire settles the hardware port latencies only once the graph runs with the new period,
 * so measure them after the start, remember the settled values and let the host know */
/* settled latencies (buffer included) per "rate/size", in HKCU\Software\Wine\ASIO\Latency */
static BOOL cached_latency( struct asio *This, UINT32 latency[2], BOOL set )
{
    char name[32];
    DWORD size = 2 * sizeof(UINT32);

    snprintf( name, sizeof(name), "%u/%u", This->jack.sample_rate, This->jack.buffer_size );
    if (set) return !RegSetKeyValueA( HKEY_CURRENT_USER, "Software\\Wine\\ASIO\\Latency", name, REG_BINARY,
                                      latency, size );
    return !RegGetValueA( HKEY_CURRENT_USER, "Software\\Wine\\ASIO\\Latency", name, RRF_RT_REG_BINARY,
                          NULL, latency, &size );
}

static BOOL latency_close( const UINT32 a[2], const UINT32 b[2] )
{
    return abs( (int)(a[0] - b[0]) ) <= 64 && abs( (int)(a[1] - b[1]) ) <= 64; /* PipeWire jitters a little */
}

/* runs every second after start until two measurements in a row agree */
static void CALLBACK latency_timer_proc( void *arg, BOOLEAN fired )
{
    static LONG resets[32]; /* per 2^n period in this process, a safety net against reset loops */
    struct asio *This = arg;
    struct jack_open_params jack = This->jack;
    UINT32 latency[2], bit;

    This->timer_tid = GetCurrentThreadId();
    if (This->latency_settled || WINE_UNIX_CALL( unix_jack_get_buffer_size, &jack )) return;
    latency[0] = This->jack.buffer_size + jack.input_latency;
    latency[1] = This->jack.buffer_size + jack.output_latency;
    TRACE( "latency %u/%u, previous %u/%u, reported %u/%u\n", latency[0], latency[1], This->prev_latency[0],
           This->prev_latency[1], This->reported_latency[0], This->reported_latency[1] );
    if (!latency_close( latency, This->prev_latency ))
    {
        memcpy( This->prev_latency, latency, sizeof(latency) );
        return;
    }
    This->latency_settled = TRUE;
    if (latency_close( latency, This->reported_latency )) return;
    cached_latency( This, latency, TRUE );
    /* hosts such as Live only read the latencies when they open the driver, so reset (once per start,
     * the timer stops now); the device latency can depend on earlier periods, so a later start may
     * need it again */
    for (bit = 0; bit < 31 && (1u << bit) < This->jack.buffer_size; bit++);
    if (InterlockedIncrement( &resets[bit] ) <= 3) asio_message( This, kAsioResetRequest, 0 );
    else if (asio_message( This, kAsioSelectorSupported, kAsioLatenciesChanged ))
        asio_message( This, kAsioLatenciesChanged, 0 );
}

DEFINE_THISCALL_WRAPPER(asio_start, 4)
LONG __thiscall asio_start( struct asio *This )
{
    struct jack_start_params params = { (ULONG_PTR)This->buffers, This->jack.buffer_size, This->autoconnect };

    TRACE( "%p\n", This );

    if (!This->buffers) return ASE_InvalidMode;
    if (This->thread) return ASE_OK;
    if (WINE_UNIX_CALL( unix_jack_start, &params )) return ASE_HWMalfunction;
    if (!(This->thread = CreateThread( NULL, 0, callback_thread, This, 0, NULL )))
    {
        WINE_UNIX_CALL( unix_jack_stop, NULL );
        return ASE_HWMalfunction;
    }
    SetThreadPriority( This->thread, THREAD_PRIORITY_TIME_CRITICAL );
    This->latency_settled = FALSE;
    memset( This->prev_latency, 0, sizeof(This->prev_latency) );
    CreateTimerQueueTimer( &This->latency_timer, NULL, latency_timer_proc, This, 1000, 1000, 0 );
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_stop, 4)
LONG __thiscall asio_stop( struct asio *This )
{
    TRACE( "%p\n", This );

    if (!This->thread) return ASE_OK;
    /* waits for a running timer callback, so the host is not called after stop() */
    if (This->latency_timer) DeleteTimerQueueTimer( NULL, This->latency_timer,
            This->timer_tid == GetCurrentThreadId() ? NULL : INVALID_HANDLE_VALUE );
    This->latency_timer = NULL;
    WINE_UNIX_CALL( unix_jack_stop, NULL );
    /* a host calling stop() from inside a callback must not wait for itself */
    if (GetThreadId( This->thread ) != GetCurrentThreadId()) WaitForSingleObject( This->thread, INFINITE );
    CloseHandle( This->thread );
    This->thread = NULL;
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_getChannels, 12)
LONG __thiscall asio_getChannels( struct asio *This, LONG *inputs, LONG *outputs )
{
    TRACE( "%p, %p, %p\n", This, inputs, outputs );

    if (!This->open) return ASE_NotPresent;
    if (inputs) *inputs = This->inputs;
    if (outputs) *outputs = This->outputs;
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_getLatencies, 12)
LONG __thiscall asio_getLatencies( struct asio *This, LONG *input, LONG *output )
{
    struct jack_open_params jack;

    TRACE( "%p, %p, %p\n", This, input, output );

    if (!This->open) return ASE_NotPresent;
    /* before start PipeWire still reports the latencies of the previous period, prefer a settled one */
    if (!cached_latency( This, This->reported_latency, FALSE ))
    {
        jack = This->jack; /* keep This->jack for the callback thread */
        WINE_UNIX_CALL( unix_jack_get_buffer_size, &jack );
        This->reported_latency[0] = This->jack.buffer_size + jack.input_latency;
        This->reported_latency[1] = This->jack.buffer_size + jack.output_latency;
    }
    if (input) *input = This->reported_latency[0];
    if (output) *output = This->reported_latency[1];
    TRACE( "-> %u/%u\n", This->reported_latency[0], This->reported_latency[1] );
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_getBufferSize, 20)
LONG __thiscall asio_getBufferSize( struct asio *This, LONG *min, LONG *max, LONG *preferred, LONG *granularity )
{
    TRACE( "%p, %p, %p, %p, %p\n", This, min, max, preferred, granularity );

    if (!This->open) return ASE_NotPresent;
    if (min) *min = 32;
    if (max) *max = 2048;
    if (preferred) *preferred = This->buffer_size ? This->buffer_size : This->jack.buffer_size;
    if (granularity) *granularity = -1; /* powers of two */
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_canSampleRate, 12)
LONG __thiscall asio_canSampleRate( struct asio *This, double rate )
{
    TRACE( "%p, %f\n", This, rate );
    return This->open && rate == This->jack.sample_rate ? ASE_OK : ASE_NoClock;
}

DEFINE_THISCALL_WRAPPER(asio_getSampleRate, 8)
LONG __thiscall asio_getSampleRate( struct asio *This, double *rate )
{
    TRACE( "%p, %p\n", This, rate );

    if (!This->open) return ASE_NotPresent;
    if (!rate) return ASE_InvalidParameter;
    *rate = This->jack.sample_rate;
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_setSampleRate, 12)
LONG __thiscall asio_setSampleRate( struct asio *This, double rate )
{
    TRACE( "%p, %f\n", This, rate );
    return This->open && (!rate || rate == This->jack.sample_rate) ? ASE_OK : ASE_NoClock;
}

DEFINE_THISCALL_WRAPPER(asio_getClockSources, 12)
LONG __thiscall asio_getClockSources( struct asio *This, ASIOClockSource *clocks, LONG *count )
{
    static const ASIOClockSource internal = { 0, -1, -1, TRUE, "Internal" };

    TRACE( "%p, %p, %p\n", This, clocks, count );

    if (!clocks || !count || *count < 1) return ASE_InvalidParameter;
    clocks[0] = internal;
    *count = 1;
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_setClockSource, 8)
LONG __thiscall asio_setClockSource( struct asio *This, LONG index )
{
    TRACE( "%p, %ld\n", This, index );
    return index ? ASE_InvalidParameter : ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_getSamplePosition, 12)
LONG __thiscall asio_getSamplePosition( struct asio *This, ASIOSamples *position, ASIOSamples *time )
{
    TRACE( "%p, %p, %p\n", This, position, time );

    if (!position || !time) return ASE_InvalidParameter;
    set_samples( position, This->position );
    set_samples( time, This->time );
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_getChannelInfo, 8)
LONG __thiscall asio_getChannelInfo( struct asio *This, ASIOChannelInfo *info )
{
    TRACE( "%p, %p\n", This, info );

    if (!info) return ASE_InvalidParameter;
    TRACE( "channel %ld, input %ld\n", info->channel, info->isInput );
    if (info->channel < 0 || info->channel >= (info->isInput ? This->inputs : This->outputs))
        return ASE_InvalidParameter;
    info->isActive = This->active[!!info->isInput][info->channel];
    info->channelGroup = 0;
    info->type = ASIOSTFloat32LSB;
    sprintf( info->name, info->isInput ? "In %ld" : "Out %ld", info->channel + 1 );
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_disposeBuffers, 4)
LONG __thiscall asio_disposeBuffers( struct asio *This )
{
    TRACE( "%p\n", This );

    if (!This->buffers) return ASE_InvalidMode;
    asio_stop( This );
    free( This->buffers );
    This->buffers = NULL;
    This->callbacks = NULL;
    memset( This->active, 0, sizeof(This->active) );
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_createBuffers, 20)
LONG __thiscall asio_createBuffers( struct asio *This, ASIOBufferInfo *info, LONG count, LONG frames,
                                    ASIOCallbacks *callbacks )
{
    struct jack_set_buffer_size_params params = { frames };
    LONG i, ch, in;

    TRACE( "%p, %p, %ld, %ld, %p\n", This, info, count, frames, callbacks );

    if (!This->open) return ASE_NotPresent;
    if (!info || count <= 0 || !callbacks || !callbacks->bufferSwitch) return ASE_InvalidParameter;
    for (i = 0; i < count; i++)
    {
        TRACE( "%ld: input %ld, channel %ld\n", i, info[i].isInput, info[i].channelNum );
        if (info[i].channelNum < 0 || info[i].channelNum >= (info[i].isInput ? This->inputs : This->outputs))
            return ASE_InvalidParameter;
    }
    if (This->buffers) asio_disposeBuffers( This );

    if (frames != This->jack.buffer_size && frames > 0 && !WINE_UNIX_CALL( unix_jack_set_buffer_size, &params ))
    {
        UINT32 old_in = This->jack.input_latency, old_out = This->jack.output_latency;

        /* the server applies the new period asynchronously, and the hardware port latencies
         * follow a little later, give both up to 200 ms */
        for (i = 0; i < 20 && !WINE_UNIX_CALL( unix_jack_get_buffer_size, &This->jack ) &&
                    (This->jack.buffer_size != frames ||
                     (This->jack.input_latency == old_in && This->jack.output_latency == old_out)); i++)
            Sleep( 10 );
    }
    if (frames != This->jack.buffer_size)
    {
        WARN( "JACK refused buffer size %ld, it is %u\n", frames, This->jack.buffer_size );
        return ASE_InvalidMode;
    }
    if (!(This->buffers = calloc( 2 * (This->inputs + This->outputs) * frames, sizeof(float) ))) return ASE_NoMemory;

    for (i = 0; i < count; i++)
    {
        in = !!info[i].isInput;
        ch = info[i].channelNum;
        /* layout: in[2][inputs][frames], then out[2][outputs][frames] */
        info[i].buffers[0] = This->buffers + (in ? ch : 2 * This->inputs + ch) * frames;
        info[i].buffers[1] = This->buffers + (in ? This->inputs + ch : 2 * This->inputs + This->outputs + ch) * frames;
        This->active[in][ch] = TRUE;
    }
    This->callbacks = callbacks;
    asio_message( This, kAsioEngineVersion, 0 );
    This->time_info = callbacks->bufferSwitchTimeInfo && asio_message( This, kAsioSupportsTimeInfo, 0 ) == 1;
    TRACE( "time info %u\n", This->time_info );
    return ASE_OK;
}

static HINSTANCE asiojack_instance;

/* hosts such as Live leave the ASIO buffer size to the driver's control panel */
static INT_PTR CALLBACK panel_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    struct asio *This = (struct asio *)GetWindowLongPtrW( dlg, DWLP_USER );
    char text[160];
    DWORD size;
    int i, sel = 0;

    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowLongPtrW( dlg, DWLP_USER, lparam );
        This = (struct asio *)lparam;
        snprintf( text, sizeof(text), "Follow JACK (%u)", This->jack.buffer_size );
        SendDlgItemMessageA( dlg, IDC_BUFFER_SIZE, CB_ADDSTRING, 0, (LPARAM)text );
        for (size = 32, i = 1; size <= 2048; size *= 2, i++)
        {
            snprintf( text, sizeof(text), "%lu samples", size );
            SendDlgItemMessageA( dlg, IDC_BUFFER_SIZE, CB_ADDSTRING, 0, (LPARAM)text );
            if (size == This->buffer_size) sel = i;
        }
        SendDlgItemMessageA( dlg, IDC_BUFFER_SIZE, CB_SETCURSEL, sel, 0 );
        snprintf( text, sizeof(text), "JACK runs at %u Hz with %u samples per period. More settings are in "
                  "HKCU\\Software\\Wine\\ASIO.", This->jack.sample_rate, This->jack.buffer_size );
        SetDlgItemTextA( dlg, IDC_INFO, text );
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wparam) == IDOK)
        {
            sel = SendDlgItemMessageA( dlg, IDC_BUFFER_SIZE, CB_GETCURSEL, 0, 0 );
            size = sel > 0 ? 16 << sel : 0;
            TRACE( "buffer size %lu -> %lu\n", This->buffer_size, size );
            RegSetKeyValueA( HKEY_CURRENT_USER, "Software\\Wine\\ASIO", "BufferSize", REG_DWORD, &size, sizeof(size) );
            EndDialog( dlg, size != This->buffer_size );
            This->buffer_size = size;
        }
        else if (LOWORD(wparam) == IDCANCEL) EndDialog( dlg, 0 );
        return TRUE;
    }
    return FALSE;
}

DEFINE_THISCALL_WRAPPER(asio_controlPanel, 4)
LONG __thiscall asio_controlPanel( struct asio *This )
{
    TRACE( "%p\n", This );

    /* the host reloads the driver and asks for the new preferred buffer size */
    if (DialogBoxParamW( asiojack_instance, MAKEINTRESOURCEW(IDD_PANEL), NULL, panel_proc, (LPARAM)This ) > 0 &&
        This->callbacks)
        asio_message( This, 3 /* kAsioResetRequest */, 0 );
    return ASE_OK;
}

DEFINE_THISCALL_WRAPPER(asio_future, 12)
LONG __thiscall asio_future( struct asio *This, LONG selector, void *opt )
{
    TRACE( "%p, %ld, %p\n", This, selector, opt );

    switch (selector)
    {
    case 1:  /* kAsioEnableTimeCodeRead */
    case 2:  /* kAsioDisableTimeCodeRead */
    case 10: /* kAsioCanTimeInfo */
    case 11: /* kAsioCanTimeCode */
        return ASE_SUCCESS;
    }
    return ASE_InvalidParameter;
}

DEFINE_THISCALL_WRAPPER(asio_outputReady, 4)
LONG __thiscall asio_outputReady( struct asio *This )
{
    TRACE( "%p\n", This );
    return ASE_NotPresent;
}

/* IUnknown methods are stdcall like in any COM interface; only the ASIO methods are thiscall */
static HRESULT WINAPI asio_QueryInterface( struct asio *This, REFIID riid, void **out )
{
    TRACE( "%p, %s, %p\n", This, debugstr_guid(riid), out );

    if (!IsEqualGUID( riid, &IID_IUnknown ) && !IsEqualGUID( riid, &CLSID_WineAsioDriver ))
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement( &This->ref );
    *out = This;
    return S_OK;
}

static ULONG WINAPI asio_AddRef( struct asio *This )
{
    ULONG ref = InterlockedIncrement( &This->ref );
    TRACE( "%p, ref %lu\n", This, ref );
    return ref;
}

static ULONG WINAPI asio_Release( struct asio *This )
{
    ULONG ref = InterlockedDecrement( &This->ref );

    TRACE( "%p, ref %lu\n", This, ref );

    if (ref) return ref;
    asio_disposeBuffers( This );
    if (This->open) WINE_UNIX_CALL( unix_jack_close, NULL );
    free( This );
    return 0;
}

static const void * const asio_vtbl[] =
{
    asio_QueryInterface,
    asio_AddRef,
    asio_Release,
    THISCALL(asio_init),
    THISCALL(asio_getDriverName),
    THISCALL(asio_getDriverVersion),
    THISCALL(asio_getErrorMessage),
    THISCALL(asio_start),
    THISCALL(asio_stop),
    THISCALL(asio_getChannels),
    THISCALL(asio_getLatencies),
    THISCALL(asio_getBufferSize),
    THISCALL(asio_canSampleRate),
    THISCALL(asio_getSampleRate),
    THISCALL(asio_setSampleRate),
    THISCALL(asio_getClockSources),
    THISCALL(asio_setClockSource),
    THISCALL(asio_getSamplePosition),
    THISCALL(asio_getChannelInfo),
    THISCALL(asio_createBuffers),
    THISCALL(asio_disposeBuffers),
    THISCALL(asio_controlPanel),
    THISCALL(asio_future),
    THISCALL(asio_outputReady),
};

static HRESULT WINAPI factory_QueryInterface( IClassFactory *iface, REFIID riid, void **out )
{
    TRACE( "%p, %s, %p\n", iface, debugstr_guid(riid), out );

    if (IsEqualGUID( riid, &IID_IUnknown ) || IsEqualGUID( riid, &IID_IClassFactory ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IClassFactory *iface )
{
    return 2;
}

static ULONG WINAPI factory_Release( IClassFactory *iface )
{
    return 1;
}

static HRESULT WINAPI factory_CreateInstance( IClassFactory *iface, IUnknown *outer, REFIID riid, void **out )
{
    struct asio *This;
    HRESULT hr;

    TRACE( "%p, %p, %s, %p\n", iface, outer, debugstr_guid(riid), out );

    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!(This = calloc( 1, sizeof(*This) ))) return E_OUTOFMEMORY;
    This->vtbl = asio_vtbl;
    This->ref = 1;
    strcpy( This->error, "No error" );
    hr = asio_QueryInterface( This, riid, out );
    asio_Release( This );
    return hr;
}

static HRESULT WINAPI factory_LockServer( IClassFactory *iface, BOOL lock )
{
    TRACE( "%p, %d\n", iface, lock );
    return S_OK;
}

static const IClassFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_CreateInstance,
    factory_LockServer,
};

static IClassFactory factory = { &factory_vtbl };

/***********************************************************************
 *		DllGetClassObject (asiojack.@)
 */
HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    TRACE( "%s, %s, %p\n", debugstr_guid(clsid), debugstr_guid(riid), out );

    if (!IsEqualGUID( clsid, &CLSID_WineAsioDriver ))
    {
        *out = NULL;
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    return factory_QueryInterface( &factory, riid, out );
}

/***********************************************************************
 *		DllMain
 */
BOOL WINAPI DllMain( HINSTANCE instance, DWORD reason, void *reserved )
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls( instance );
    asiojack_instance = instance;
    if (__wine_init_unix_call()) ERR( "failed to load the unix library\n" );
    return TRUE;
}
