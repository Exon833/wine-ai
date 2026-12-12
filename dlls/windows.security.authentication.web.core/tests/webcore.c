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
#include "winreg.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Security_Credentials
#define WIDL_using_Windows_Security_Authentication_Web_Core
#include "windows.security.authentication.web.core.h"
#include "webauthenticationcoremanagerinterop.h"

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

#define wait_async( a ) wait_async_( __LINE__, a )
static AsyncStatus wait_async_( unsigned int line, void *operation )
{
    AsyncStatus status = Started;
    IAsyncInfo *info;
    int tries;
    HRESULT hr;

    hr = IUnknown_QueryInterface( (IUnknown *)operation, &IID_IAsyncInfo, (void **)&info );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    for (tries = 0; tries < 50 && status == Started; tries++)
    {
        hr = IAsyncInfo_get_Status( info, &status );
        ok_(__FILE__, line)( hr == S_OK, "get_Status returned %#lx.\n", hr );
        if (status == Started) Sleep( 100 );
    }
    IAsyncInfo_Release( info );
    return status;
}

static HSTRING create_hstring( const WCHAR *str )
{
    HSTRING ret;
    WindowsCreateString( str, wcslen( str ), &ret );
    return ret;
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

#define check_silent_status( a, b, c ) check_silent_status_( __LINE__, a, b, c )
static void check_silent_status_( unsigned int line, IWebAuthenticationCoreManagerStatics *statics, IWebTokenRequest *request,
                                  WebTokenRequestStatus expected )
{
    IAsyncOperation_WebTokenRequestResult *token_operation;
    IVectorView_WebTokenResponse *responses;
    WebTokenRequestStatus request_status;
    IWebTokenRequestResult *token_result;
    AsyncStatus status;
    UINT32 size;
    HRESULT hr;

    hr = IWebAuthenticationCoreManagerStatics_GetTokenSilentlyAsync( statics, request, &token_operation );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    status = wait_async_( line, token_operation );
    ok_(__FILE__, line)( status == Completed, "got status %u.\n", status );
    hr = IAsyncOperation_WebTokenRequestResult_GetResults( token_operation, &token_result );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncOperation_WebTokenRequestResult_Release( token_operation );
    hr = IWebTokenRequestResult_get_ResponseStatus( token_result, &request_status );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( request_status == expected, "got status %d.\n", request_status );
    hr = IWebTokenRequestResult_get_ResponseData( token_result, &responses );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_WebTokenResponse_get_Size( responses, &size );
    ok_(__FILE__, line)( hr == S_OK && !size, "got hr %#lx, size %u.\n", hr, size );
    IVectorView_WebTokenResponse_Release( responses );
    IWebTokenRequestResult_Release( token_result );
}

static void test_work_account_provider(void)
{
    static const WCHAR *request_class = RuntimeClass_Windows_Security_Authentication_Web_Core_WebTokenRequest;
    static const WCHAR *manager_class = RuntimeClass_Windows_Security_Authentication_Web_Core_WebAuthenticationCoreManager;
    IAsyncOperation_WebAccountProvider *operation;
    IWebAuthenticationCoreManagerStatics *statics;
    IWebTokenRequestFactory *request_factory;
    DWORD enabled = 1, old_enabled, old_size = sizeof(old_enabled);
    IWebAccountProvider2 *provider2;
    IWebAccountProvider *provider;
    IIterator_IKeyValuePair_HSTRING_HSTRING *iterator;
    IIterable_IKeyValuePair_HSTRING_HSTRING *iterable;
    IKeyValuePair_HSTRING_HSTRING *pair;
    IMap_HSTRING_HSTRING *map;
    IWebTokenRequest *request;
    HSTRING str, key, value;
    boolean found, replaced;
    AsyncStatus status;
    UINT32 size;
    HKEY webauth_key = NULL;
    HRESULT hr;
    INT32 order;

    str = create_hstring( manager_class );
    hr = RoGetActivationFactory( str, &IID_IWebAuthenticationCoreManagerStatics, (void **)&statics );
    WindowsDeleteString( str );
    if (hr == REGDB_E_CLASSNOTREG) return;
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    str = create_hstring( request_class );
    hr = RoGetActivationFactory( str, &IID_IWebTokenRequestFactory, (void **)&request_factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    str = create_hstring( L"https://login.microsoft.com" );
    value = create_hstring( L"organizations" );
    if (winetest_platform_is_wine)
    {
        /* Wine only has the provider when the user turns it on */
        RegCreateKeyExW( HKEY_CURRENT_USER, L"Software\\Wine\\WebAuth", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &webauth_key, NULL );
        if (RegQueryValueExW( webauth_key, L"Enabled", NULL, NULL, (BYTE *)&old_enabled, &old_size )) old_size = 0;
        RegDeleteValueW( webauth_key, L"Enabled" );
        hr = IWebAuthenticationCoreManagerStatics_FindAccountProviderWithAuthorityAsync( statics, str, value, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (hr == S_OK) check_no_provider( operation, FALSE );
        hr = IWebAuthenticationCoreManagerStatics_FindAccountProviderAsync( statics, str, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (hr == S_OK) check_no_provider( operation, FALSE );
        RegSetValueExW( webauth_key, L"Enabled", 0, REG_DWORD, (BYTE *)&enabled, sizeof(enabled) );
    }
    hr = IWebAuthenticationCoreManagerStatics_FindAccountProviderWithAuthorityAsync( statics, str, value, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    WindowsDeleteString( value );
    status = wait_async( operation );
    ok( status == Completed, "got status %u.\n", status );
    provider = NULL;
    hr = IAsyncOperation_WebAccountProvider_GetResults( operation, &provider );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncOperation_WebAccountProvider_Release( operation );
    ok( !!provider, "got NULL provider.\n" );
    if (!provider) goto done;

    hr = IWebAccountProvider_get_Id( provider, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"https://login.microsoft.com" ), "got id %s.\n",
        debugstr_hstring( str ) );
    WindowsDeleteString( str );
    hr = IWebAccountProvider_QueryInterface( provider, &IID_IWebAccountProvider2, (void **)&provider2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IWebAccountProvider2_get_Authority( provider2, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"organizations" ), "got authority %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );
    IWebAccountProvider2_Release( provider2 );

    str = create_hstring( L"wine-test-scope" );
    value = create_hstring( L"00000000-0000-0000-0000-000000000000" );
    hr = IWebTokenRequestFactory_Create( request_factory, provider, str, value, &request );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    WindowsDeleteString( value );
    check_interface( request, &IID_IWebTokenRequest2 );
    check_interface( request, &IID_IWebTokenRequest3 );

    hr = IWebTokenRequest_get_ClientId( request, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"00000000-0000-0000-0000-000000000000" ), "got %s.\n",
        debugstr_hstring( str ) );
    WindowsDeleteString( str );

    hr = IWebTokenRequest_get_Properties( request, &map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    key = create_hstring( L"resource" );
    value = create_hstring( L"https://wine.test" );
    found = TRUE;
    hr = IMap_HSTRING_HSTRING_HasKey( map, key, &found );
    ok( hr == S_OK && !found, "got hr %#lx, found %d.\n", hr, found );
    hr = IMap_HSTRING_HSTRING_Lookup( map, key, &str );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IMap_HSTRING_HSTRING_Insert( map, key, value, &replaced );
    ok( hr == S_OK && !replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
    hr = IMap_HSTRING_HSTRING_Insert( map, key, value, &replaced );
    ok( hr == S_OK && replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
    hr = IMap_HSTRING_HSTRING_get_Size( map, &size );
    ok( hr == S_OK && size == 1, "got hr %#lx, size %u.\n", hr, size );
    IMap_HSTRING_HSTRING_Release( map );

    hr = IWebTokenRequest_get_Properties( request, &map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMap_HSTRING_HSTRING_Lookup( map, key, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCompareStringOrdinal( str, value, &order );
    ok( !order, "got %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );

    hr = IMap_HSTRING_HSTRING_QueryInterface( map, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterable_IKeyValuePair_HSTRING_HSTRING_First( iterable, &iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IIterable_IKeyValuePair_HSTRING_HSTRING_Release( iterable );
    found = FALSE;
    hr = IIterator_IKeyValuePair_HSTRING_HSTRING_get_HasCurrent( iterator, &found );
    ok( hr == S_OK && found, "got hr %#lx, found %d.\n", hr, found );
    hr = IIterator_IKeyValuePair_HSTRING_HSTRING_get_Current( iterator, &pair );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IKeyValuePair_HSTRING_HSTRING_get_Key( pair, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCompareStringOrdinal( str, key, &order );
    ok( !order, "got %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );
    IKeyValuePair_HSTRING_HSTRING_Release( pair );
    found = TRUE;
    hr = IIterator_IKeyValuePair_HSTRING_HSTRING_MoveNext( iterator, &found );
    ok( hr == S_OK && !found, "got hr %#lx, found %d.\n", hr, found );
    IIterator_IKeyValuePair_HSTRING_HSTRING_Release( iterator );

    WindowsDeleteString( key );
    WindowsDeleteString( value );

    /* no account is signed in, so a silent request needs the user */
    check_silent_status( statics, request, WebTokenRequestStatus_UserInteractionRequired );

    if (winetest_platform_is_wine)
    {
        /* Wine checks the app's own redirect_uri first: https, or http on the loopback address */
        key = create_hstring( L"redirect_uri" );
        value = create_hstring( L"http://wine.test/callback" );
        hr = IMap_HSTRING_HSTRING_Insert( map, key, value, &replaced );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( value );
        check_silent_status( statics, request, WebTokenRequestStatus_ProviderError );
        value = create_hstring( L"http://localhost:8400/callback" );
        hr = IMap_HSTRING_HSTRING_Insert( map, key, value, &replaced );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( value );
        check_silent_status( statics, request, WebTokenRequestStatus_UserInteractionRequired );
        WindowsDeleteString( key );
    }
    IMap_HSTRING_HSTRING_Release( map );

    IWebTokenRequest_Release( request );
    IWebAccountProvider_Release( provider );
done:
    if (webauth_key && old_size) RegSetValueExW( webauth_key, L"Enabled", 0, REG_DWORD, (BYTE *)&old_enabled, sizeof(old_enabled) );
    else if (webauth_key) RegDeleteValueW( webauth_key, L"Enabled" );
    if (webauth_key) RegCloseKey( webauth_key );
    IWebTokenRequestFactory_Release( request_factory );
    IWebAuthenticationCoreManagerStatics_Release( statics );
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
    check_interface( factory, &IID_IWebAuthenticationCoreManagerInterop );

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
    test_work_account_provider();

    RoUninitialize();
}
