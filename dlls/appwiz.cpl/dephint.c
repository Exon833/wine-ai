/*
 * Dependency hints: tell the user which winetricks verb provides a missing
 * Windows component. Keyed only on the component's name, never on the program.
 * Started by the loader and mscoree as "control.exe appwiz.cpl dependency_hint:<names>".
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
#include <stdio.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "winreg.h"
#include "wine/debug.h"
#include "appwiz.h"
#include "res.h"

WINE_DEFAULT_DEBUG_CHANNEL(dephint);

/* Components Wine has no builtin for. Facts (file -> verb) taken from winetricks 20260125. */
static const struct dependency
{
    const WCHAR *name;   /* missing DLL, or .NET runtime version */
    const WCHAR *verb;   /* winetricks verb that installs it */
    const WCHAR *title;
} dependencies[] =
{
    { L"msvbvm60.dll",     L"vb6run",    L"Visual Basic 6 runtime" },
    { L"msvbvm50.dll",     L"vb5run",    L"Visual Basic 5 runtime" },
    { L"vb40032.dll",      L"vb4run",    L"Visual Basic 4 runtime" },
    { L"mfc40.dll",        L"mfc40",     L"Microsoft Foundation Classes 4.0" },
    { L"mfc40u.dll",       L"mfc40",     L"Microsoft Foundation Classes 4.0" },
    { L"mfc42.dll",        L"mfc42",     L"Visual C++ 6 MFC library" },
    { L"mfc42u.dll",       L"mfc42",     L"Visual C++ 6 MFC library" },
    { L"mfc70.dll",        L"mfc70",     L"Visual C++ 2002 MFC library" },
    { L"mfc70u.dll",       L"mfc70",     L"Visual C++ 2002 MFC library" },
    { L"mfc71.dll",        L"vcrun2003", L"Visual C++ 2003 libraries" },
    { L"mfc71u.dll",       L"vcrun2003", L"Visual C++ 2003 libraries" },
    { L"mfc80.dll",        L"vcrun2005", L"Visual C++ 2005 libraries" },
    { L"mfc80u.dll",       L"vcrun2005", L"Visual C++ 2005 libraries" },
    { L"mfc90.dll",        L"vcrun2008", L"Visual C++ 2008 libraries" },
    { L"mfc90u.dll",       L"vcrun2008", L"Visual C++ 2008 libraries" },
    { L"mfc100.dll",       L"vcrun2010", L"Visual C++ 2010 libraries" },
    { L"mfc100u.dll",      L"vcrun2010", L"Visual C++ 2010 libraries" },
    { L"mfc110.dll",       L"vcrun2012", L"Visual C++ 2012 libraries" },
    { L"mfc110u.dll",      L"vcrun2012", L"Visual C++ 2012 libraries" },
    { L"mfc120.dll",       L"vcrun2013", L"Visual C++ 2013 libraries" },
    { L"mfc120u.dll",      L"vcrun2013", L"Visual C++ 2013 libraries" },
    { L"mfc140.dll",       L"vcrun2022", L"Visual C++ 2015-2022 libraries" },
    { L"mfc140u.dll",      L"vcrun2022", L"Visual C++ 2015-2022 libraries" },
    { L"mfcm140.dll",      L"vcrun2022", L"Visual C++ 2015-2022 libraries" },
    { L"mfcm140u.dll",     L"vcrun2022", L"Visual C++ 2015-2022 libraries" },
    { L"vcamp140.dll",     L"vcrun2022", L"Visual C++ 2015-2022 libraries" },
    { L"physxloader.dll",  L"physx",     L"NVIDIA PhysX System Software" },
    { L"xlive.dll",        L"gfw",       L"Games for Windows Live" },
    { L"openal32.dll",     L"openal",    L"OpenAL runtime" },
    { L"xnanative.dll",    L"xna40",     L"XNA Framework 4.0" },
    /* .NET Framework runtimes, requested by a .NET program when no CLR (e.g. Wine Mono) is installed */
    { L"v1.1.4322",        L"dotnet11",  L".NET Framework 1.1" },
    { L"v2.0.50727",       L"dotnet35",  L".NET Framework 2.0-3.5" },
    { L"v4.0.30319",       L"dotnet48",  L".NET Framework 4.x" },
};

static const struct dependency *find_dependency( const WCHAR *name, size_t length )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(dependencies); i++)
        if (!wcsnicmp( dependencies[i].name, name, length ) && !dependencies[i].name[length])
            return &dependencies[i];
    return NULL;
}

/* names: missing components separated by ';'. Shows each winetricks verb once per prefix. */
void show_dependency_hint( const WCHAR *names )
{
    WCHAR lines[1024] = L"", format[512], title[128], text[ARRAY_SIZE(lines) + ARRAY_SIZE(format)];
    DWORD enabled = 1, shown = 1, size = sizeof(enabled);
    const struct dependency *dependency;
    const WCHAR *name;
    size_t length, used;
    HKEY key;

    if (RegCreateKeyExW( HKEY_CURRENT_USER, L"Software\\Wine\\DependencyHints", 0, NULL, 0,
                         KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &key, NULL ))
        return;
    RegQueryValueExW( key, L"Enabled", NULL, NULL, (BYTE *)&enabled, &size );
    if (!enabled)
    {
        TRACE( "hints are turned off, not showing %s\n", debugstr_w(names) );
        RegCloseKey( key );
        return;
    }

    for (name = names; *name; name += length + (name[length] == ';'))
    {
        length = wcscspn( name, L";" );
        if (!(dependency = find_dependency( name, length )))
        {
            TRACE( "%s: no winetricks verb known\n", debugstr_wn(name, length) );
            continue;
        }
        if (!RegQueryValueExW( key, dependency->verb, NULL, NULL, NULL, NULL ))
        {
            TRACE( "%s: hint for %s was already shown\n", debugstr_wn(name, length), debugstr_w(dependency->verb) );
            continue;
        }
        TRACE( "%s: showing hint for %s\n", debugstr_wn(name, length), debugstr_w(dependency->verb) );
        RegSetValueExW( key, dependency->verb, 0, REG_DWORD, (BYTE *)&shown, sizeof(shown) );
        used = wcslen( lines );
        swprintf( lines + used, ARRAY_SIZE(lines) - used, L"%s (%.*s):\n    winetricks %s\n\n",
                  dependency->title, (int)length, name, dependency->verb );
    }
    RegCloseKey( key );
    if (!lines[0]) return;

    LoadStringW( hInst, IDS_DEPENDENCY_HINT, format, ARRAY_SIZE(format) );
    LoadStringW( hInst, IDS_DEPENDENCY_HINT_TITLE, title, ARRAY_SIZE(title) );
    swprintf( text, ARRAY_SIZE(text), format, lines );
    MessageBoxW( NULL, text, title, MB_OK | MB_ICONWARNING | MB_SETFOREGROUND );
}
