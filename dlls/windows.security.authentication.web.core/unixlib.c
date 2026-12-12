/*
 * Unix side of the web account provider: the key that protects cached refresh tokens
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

#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "unixlib.h"

/* only a regular file of this user that nobody else can read holds a usable key */
static BOOL read_key( const char *path, BYTE *key )
{
    int fd = open( path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC );
    struct stat st;
    BOOL ret;

    if (fd == -1) return FALSE;
    ret = !fstat( fd, &st ) && S_ISREG( st.st_mode ) && st.st_uid == getuid() && !(st.st_mode & 077)
          && read( fd, key, WEBAUTH_KEY_SIZE ) == WEBAUTH_KEY_SIZE;
    close( fd );
    return ret;
}

/* The key lives outside the prefix, so copying a prefix does not copy it. */
static NTSTATUS get_key( void *args )
{
    struct get_key_params *params = args;
    const char *base = getenv( "XDG_DATA_HOME" ), *dir = "wine-ai";
    char path[PATH_MAX], temp[PATH_MAX + 8], *p;
    BOOL stored;
    int fd;

    /* XDG Base Directory spec: ignore a relative XDG_DATA_HOME, default to $HOME/.local/share,
     * create missing directories with mode 0700. */
    if (!base || base[0] != '/') { base = getenv( "HOME" ); dir = ".local/share/wine-ai"; }
    if (!base || base[0] != '/' || snprintf( path, sizeof(path), "%s/%s/webauth.key", base, dir ) >= sizeof(path))
        return STATUS_OBJECT_PATH_NOT_FOUND;
    for (p = path + 1; (p = strchr( p, '/' )); p++) { *p = 0; mkdir( path, 0700 ); *p = '/'; }
    if (read_key( path, params->key )) return STATUS_SUCCESS;

    /* mkstemp creates mode 0600; link() publishes the whole key at once and fails if another process won */
    snprintf( temp, sizeof(temp), "%s.XXXXXX", path );
    if ((fd = mkstemp( temp )) == -1) return STATUS_ACCESS_DENIED;
    stored = write( fd, params->key, WEBAUTH_KEY_SIZE ) == WEBAUTH_KEY_SIZE && !fsync( fd ) && !link( temp, path );
    close( fd );
    unlink( temp );
    if (stored || read_key( path, params->key )) return STATUS_SUCCESS;
    return STATUS_ACCESS_DENIED;
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    get_key,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_funcs) == unix_funcs_count );

#ifdef _WIN64

const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    get_key,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_wow64_funcs) == unix_funcs_count );

#endif /* _WIN64 */
