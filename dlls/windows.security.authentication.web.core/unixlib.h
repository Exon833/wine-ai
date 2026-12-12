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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wine/unixlib.h"

/* The loader finds the builtin dll, and with it this unix library, by its export name. winebuild only adds
 * ".dll" to names without a dot, so Makefile.in sets the full name with -Wb,-F. */

#define WEBAUTH_KEY_SIZE 32

/* in: new random bytes, stored when there is no key file yet; out: the key in the file.
 * No pointers, so 32-bit callers use the same layout. */
struct get_key_params
{
    BYTE key[WEBAUTH_KEY_SIZE];
};

enum webauth_funcs
{
    unix_get_key,
    unix_funcs_count
};
