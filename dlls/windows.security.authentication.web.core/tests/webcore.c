/*
 * Tests for Windows.Security.Authentication.Web.Core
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

#define COBJMACROS
#include "initguid.h"
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Security_Credentials
#define WIDL_using_Windows_Security_Authentication_Web_Core
#include "windows.security.authentication.web.core.h"

#include "wine/test.h"

#define check_interface( obj, iid ) check_interface_( __LINE__, obj, iid )
static void check_interface_( unsigned int line, void *obj, const IID *iid )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) IUnknown_Release( unk );
}

/* Waits for the operation and checks it completed with a NULL provider, as on a
 * system without web account providers. Windows may have a provider for real ids. */
#define check_no_provider( a, b ) check_no_provider_( __LINE__, a, b )
static void check_no_provider_( unsigned int line, IAsyncOperation_WebAccountProvider *operation, BOOL may_exist )
{
    IWebAccountProvider *provider = (void *)0xdeadbeef;
    AsyncStatus status = Started;
    IAsyncInfo *info;
    int tries;
    HRESULT hr;

    check_interface_( line, operation, &IID_IAgileObject );
    check_interface_( line, operation, &IID_IAsyncOperation_WebAccountProvider );
    hr = IAsyncOperation_WebAccountProvider_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    for (tries = 0; tries < 50 && status == Started; tries++)
    {
        hr = IAsyncInfo_get_Status( info, &status );
        ok_(__FILE__, line)( hr == S_OK, "get_Status returned %#lx.\n", hr );
        if (status == Started) Sleep( 100 );
    }
    ok_(__FILE__, line)( status == Completed || broken( status == Error ), "got status %u.\n", status );

    hr = IAsyncOperation_WebAccountProvider_GetResults( operation, &provider );
    ok_(__FILE__, line)( hr == S_OK || broken( status == Error ), "GetResults returned %#lx.\n", hr );
    ok_(__FILE__, line)( !provider || broken( may_exist || status == Error ), "got provider %p.\n", provider );
    if (provider && provider != (void *)0xdeadbeef) IWebAccountProvider_Release( provider );

    IAsyncInfo_Close( info );
    IAsyncInfo_Release( info );
    IAsyncOperation_WebAccountProvider_Release( operation );
}

static void test_WebAuthenticationCoreManager(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_Security_Authentication_Web_Core_WebAuthenticationCoreManager;
    IWebAuthenticationCoreManagerStatics4 *statics4;
    IAsyncOperation_WebAccountProvider *operation;
    IWebAuthenticationCoreManagerStatics *statics;
    HSTRING str, provider_id, authority;
    IActivationFactory *factory;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IWebAuthenticationCoreManagerStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_QueryInterface( factory, &IID_IWebAuthenticationCoreManagerStatics4, (void **)&statics4 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    WindowsCreateString( L"https://login.microsoft.com", wcslen( L"https://login.microsoft.com" ), &provider_id );
    WindowsCreateString( L"consumers", wcslen( L"consumers" ), &authority );

    hr = IWebAuthenticationCoreManagerStatics_FindAccountProviderWithAuthorityAsync( statics, provider_id, authority, &operation );
    ok( hr == S_OK, "FindAccountProviderWithAuthorityAsync returned %#lx.\n", hr );
    if (hr == S_OK) check_no_provider( operation, TRUE );

    WindowsDeleteString( provider_id );
    WindowsCreateString( L"wine-test-no-such-provider", wcslen( L"wine-test-no-such-provider" ), &provider_id );

    hr = IWebAuthenticationCoreManagerStatics_FindAccountProviderAsync( statics, provider_id, &operation );
    ok( hr == S_OK, "FindAccountProviderAsync returned %#lx.\n", hr );
    if (hr == S_OK) check_no_provider( operation, FALSE );

    hr = IWebAuthenticationCoreManagerStatics4_FindSystemAccountProviderAsync( statics4, provider_id, &operation );
    ok( hr == S_OK, "FindSystemAccountProviderAsync returned %#lx.\n", hr );
    if (hr == S_OK) check_no_provider( operation, FALSE );

    WindowsDeleteString( provider_id );
    WindowsDeleteString( authority );
    IWebAuthenticationCoreManagerStatics4_Release( statics4 );
    IWebAuthenticationCoreManagerStatics_Release( statics );
    IActivationFactory_Release( factory );
}

START_TEST(webcore)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_WebAuthenticationCoreManager();

    RoUninitialize();
}
