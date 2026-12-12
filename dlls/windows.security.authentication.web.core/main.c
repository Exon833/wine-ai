/* WinRT Windows.Security.Authentication.Web.Core Implementation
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

#include "initguid.h"
#include "private.h"
#include "webauthenticationcoremanagerinterop.h"
#include "winreg.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(webauth);

/* The only provider is Microsoft Entra ID (work or school accounts), served by aad.c.
 * Microsoft account (consumers) and other providers are looked up as NULL, as wine-ai
 * has no provider for them. */

static const WCHAR aad_provider_id[] = L"https://login.microsoft.com";
static const WCHAR aad_authority_url[] = L"https://login.microsoftonline.com/";

struct core_manager_statics
{
    IActivationFactory IActivationFactory_iface;
    IWebAuthenticationCoreManagerStatics IWebAuthenticationCoreManagerStatics_iface;
    IWebAuthenticationCoreManagerStatics4 IWebAuthenticationCoreManagerStatics4_iface;
    IWebAuthenticationCoreManagerInterop IWebAuthenticationCoreManagerInterop_iface;
    LONG ref;
};

static inline struct core_manager_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct core_manager_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct core_manager_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IWebAuthenticationCoreManagerStatics ))
        *out = &impl->IWebAuthenticationCoreManagerStatics_iface;
    else if (IsEqualGUID( iid, &IID_IWebAuthenticationCoreManagerStatics4 ))
        *out = &impl->IWebAuthenticationCoreManagerStatics4_iface;
    else if (IsEqualGUID( iid, &IID_IWebAuthenticationCoreManagerInterop ))
        *out = &impl->IWebAuthenticationCoreManagerInterop_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( *out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct core_manager_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct core_manager_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

static BOOL is_guid( const WCHAR *str )
{
    unsigned int i;

    if (wcslen( str ) != 36) return FALSE;
    for (i = 0; i < 36; i++)
        if (i == 8 || i == 13 || i == 18 || i == 23 ? str[i] != '-' : !iswxdigit( str[i] )) return FALSE;
    return TRUE;
}

/* "organizations", a tenant id or domain, or a https://login.microsoftonline.com/<tenant> URL */
static BOOL is_aad_authority( const WCHAR *authority )
{
    if (!wcsnicmp( authority, aad_authority_url, wcslen( aad_authority_url ) ))
        return !!wcsnicmp( authority + wcslen( aad_authority_url ), L"consumers", 9 );
    if (!wcsicmp( authority, L"organizations" ) || is_guid( authority )) return TRUE;
    return wcschr( authority, '.' ) && !wcschr( authority, '/' );
}

/* Sign-in goes to Microsoft's servers, so the user turns it on: DWORD Enabled = 1 in HKCU\Software\Wine\WebAuth. */
static BOOL is_aad_provider_enabled(void)
{
    DWORD enabled = 0, size = sizeof(enabled);
    static int once;

    if (!RegGetValueW( HKEY_CURRENT_USER, L"Software\\Wine\\WebAuth", L"Enabled", RRF_RT_REG_DWORD, NULL, &enabled, &size )
        && enabled) return TRUE;
    if (!once++) FIXME( "work or school account sign-in is off, turn it on with: "
           "wine reg add HKCU\\Software\\Wine\\WebAuth /v Enabled /t REG_DWORD /d 1 /f\n" );
    return FALSE;
}

static HRESULT find_provider_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    if (!invoker) return S_OK; /* the operation completes with a NULL WebAccountProvider */
    result->vt = VT_UNKNOWN;
    IUnknown_AddRef( (result->punkVal = invoker) );
    return S_OK;
}

static HRESULT find_provider_async( HSTRING provider_id, HSTRING authority, IAsyncOperation_WebAccountProvider **operation )
{
    IWebAccountProvider *provider = NULL;
    HRESULT hr;

    if (!operation) return E_POINTER;
    if (authority && !wcsicmp( WindowsGetStringRawBuffer( provider_id, NULL ), aad_provider_id ) &&
        is_aad_authority( WindowsGetStringRawBuffer( authority, NULL ) ) && is_aad_provider_enabled() &&
        FAILED(hr = web_account_provider_create( aad_provider_id, L"Work or school account", authority, &provider )))
        return hr;

    hr = async_operation_inspectable_create( &IID_IAsyncOperation_WebAccountProvider, (IUnknown *)provider, NULL,
                                             find_provider_callback, (IAsyncOperation_IInspectable **)operation );
    if (provider) IWebAccountProvider_Release( provider );
    return hr;
}

/* What a token or account operation needs, copied when the operation starts. */
struct token_args
{
    IUnknown IUnknown_iface;
    LONG ref;

    IWebAccountProvider *provider;
    WCHAR *authority;
    WCHAR *client_id;
    WCHAR *scope;
    WCHAR *account_id;
    struct aad_param *params;
    UINT32 param_count;
    HWND parent;
    BOOL interactive;
    BOOL force_prompt;
};

static inline struct token_args *impl_from_IUnknown( IUnknown *iface )
{
    return CONTAINING_RECORD( iface, struct token_args, IUnknown_iface );
}

static HRESULT WINAPI token_args_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ))
    {
        IUnknown_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI token_args_AddRef( IUnknown *iface )
{
    return InterlockedIncrement( &impl_from_IUnknown( iface )->ref );
}

static ULONG WINAPI token_args_Release( IUnknown *iface )
{
    struct token_args *impl = impl_from_IUnknown( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IWebAccountProvider_Release( impl->provider );
        free( impl->authority );
        free( impl->client_id );
        free( impl->scope );
        free( impl->account_id );
        free_params( impl->params, impl->param_count );
        free( impl );
    }
    return ref;
}

static const IUnknownVtbl token_args_vtbl =
{
    token_args_QueryInterface,
    token_args_AddRef,
    token_args_Release,
};

static WCHAR *hstring_dup( HSTRING str )
{
    return wcsdup( WindowsGetStringRawBuffer( str, NULL ) );
}

static HRESULT token_args_create( IWebAccountProvider *provider, HSTRING account_id, struct token_args **out )
{
    struct token_args *args;

    if (!is_aad_provider_enabled()) return E_INVALIDARG; /* as for a NULL provider */
    if (!(args = calloc( 1, sizeof(*args) ))) return E_OUTOFMEMORY;
    args->IUnknown_iface.lpVtbl = &token_args_vtbl;
    args->ref = 1;
    IWebAccountProvider_AddRef( (args->provider = provider) );
    if (account_id && !(args->account_id = hstring_dup( account_id )))
    {
        token_args_Release( &args->IUnknown_iface );
        return E_OUTOFMEMORY;
    }

    *out = args;
    return S_OK;
}

/* The engine wants a URL; providers keep the authority the app gave, e.g. "organizations". */
static HRESULT get_authority_url( IWebAccountProvider *provider, WCHAR **url )
{
    IWebAccountProvider2 *provider2;
    const WCHAR *authority;
    HSTRING str;
    HRESULT hr;

    if (FAILED(hr = IWebAccountProvider_QueryInterface( provider, &IID_IWebAccountProvider2, (void **)&provider2 ))) return hr;
    hr = IWebAccountProvider2_get_Authority( provider2, &str );
    IWebAccountProvider2_Release( provider2 );
    if (FAILED(hr)) return hr;

    authority = WindowsGetStringRawBuffer( str, NULL );
    if (!wcsnicmp( authority, L"https://", 8 )) *url = wcsdup( authority );
    else if ((*url = malloc( (wcslen( aad_authority_url ) + wcslen( authority ) + 1) * sizeof(WCHAR) )))
        swprintf( *url, wcslen( aad_authority_url ) + wcslen( authority ) + 1, L"%s%s", aad_authority_url, authority );
    WindowsDeleteString( str );
    return *url ? S_OK : E_OUTOFMEMORY;
}

static HRESULT request_token_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct token_args *args = impl_from_IUnknown( param );
    struct aad_request request =
    {
        .authority = args->authority,
        .client_id = args->client_id,
        .scope = args->scope,
        .account_id = args->account_id,
        .params = args->params,
        .param_count = args->param_count,
        .parent = args->parent,
        .interactive = args->interactive,
        .force_prompt = args->force_prompt,
    };
    struct aad_result token = {0};
    IWebTokenRequestResult *token_result;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING; /* the engine blocks, run it on a worker thread */

    TRACE( "authority %s, client_id %s, scope %s, account_id %s, params %u, interactive %d.\n", debugstr_w( args->authority ),
           debugstr_w( args->client_id ), debugstr_w( args->scope ), debugstr_w( args->account_id ), args->param_count,
           args->interactive );

    if (FAILED(hr = aad_acquire_token( &request, &token )) && SUCCEEDED(token.error)) token.error = hr;
    if (SUCCEEDED(hr = token_request_result_create( args->provider, &token, &token_result )))
    {
        result->vt = VT_UNKNOWN;
        result->punkVal = (IUnknown *)token_result;
    }
    aad_free_result( &token );
    return hr;
}

static HRESULT request_token_async( IWebTokenRequest *request, IWebAccount *account, HWND parent, BOOL interactive,
                                    REFIID iid, void **operation )
{
    WebTokenRequestPromptType prompt_type;
    IAsyncOperation_IInspectable *async;
    IMap_HSTRING_HSTRING *properties;
    IWebAccountProvider *provider;
    HSTRING client_id, scope, account_id = NULL;
    struct token_args *args;
    IWebAccount2 *account2;
    HRESULT hr;

    if (!request || !operation) return E_POINTER;
    if (FAILED(hr = IWebTokenRequest_get_WebAccountProvider( request, &provider ))) return hr;
    if (!provider) return E_INVALIDARG;

    if (account && SUCCEEDED(hr = IWebAccount_QueryInterface( account, &IID_IWebAccount2, (void **)&account2 )))
    {
        hr = IWebAccount2_get_Id( account2, &account_id );
        IWebAccount2_Release( account2 );
    }
    if (SUCCEEDED(hr)) hr = token_args_create( provider, account_id, &args );
    IWebAccountProvider_Release( provider );
    WindowsDeleteString( account_id );
    if (FAILED(hr)) return hr;

    args->parent = parent;
    args->interactive = interactive;
    if (SUCCEEDED(hr = IWebTokenRequest_get_PromptType( request, &prompt_type )))
        args->force_prompt = prompt_type == WebTokenRequestPromptType_ForceAuthentication;
    if (SUCCEEDED(hr) && SUCCEEDED(hr = IWebTokenRequest_get_ClientId( request, &client_id )))
    {
        if (!(args->client_id = hstring_dup( client_id ))) hr = E_OUTOFMEMORY;
        WindowsDeleteString( client_id );
    }
    if (SUCCEEDED(hr) && SUCCEEDED(hr = IWebTokenRequest_get_Scope( request, &scope )))
    {
        if (!(args->scope = hstring_dup( scope ))) hr = E_OUTOFMEMORY;
        WindowsDeleteString( scope );
    }
    if (SUCCEEDED(hr) && SUCCEEDED(hr = IWebTokenRequest_get_Properties( request, &properties )))
    {
        hr = string_map_get_params( properties, &args->params, &args->param_count );
        IMap_HSTRING_HSTRING_Release( properties );
    }
    if (SUCCEEDED(hr)) hr = get_authority_url( args->provider, &args->authority );

    if (SUCCEEDED(hr) && SUCCEEDED(hr = async_operation_inspectable_create( &IID_IAsyncOperation_WebTokenRequestResult, NULL,
                                                                            &args->IUnknown_iface, request_token_callback, &async )))
    {
        hr = IAsyncOperation_IInspectable_QueryInterface( async, iid, operation );
        IAsyncOperation_IInspectable_Release( async );
    }
    token_args_Release( &args->IUnknown_iface );
    return hr;
}

static HRESULT find_account_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct token_args *args = impl_from_IUnknown( param );
    struct aad_account *accounts;
    IWebAccount *account;
    UINT32 count, i;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING; /* the cache may be slow: never block the caller */
    if (FAILED(hr = aad_enum_accounts( &accounts, &count ))) return hr;
    for (i = 0; i < count; i++) if (args->account_id && !wcscmp( accounts[i].account_id, args->account_id )) break;
    TRACE( "account_id %s, found %d.\n", debugstr_w( args->account_id ), i < count );

    if (i < count && SUCCEEDED(hr = web_account_create( args->provider, accounts[i].account_id, accounts[i].user_name,
                                                       accounts[i].authority, &account )))
    {
        result->vt = VT_UNKNOWN;
        result->punkVal = (IUnknown *)account;
    }
    aad_free_accounts( accounts, count );
    return hr;
}

static HRESULT find_all_accounts_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    static const struct vector_iids iids =
    {
        .vector = &IID_IVector_IInspectable,
        .view = &IID_IVectorView_WebAccount,
        .iterable = &IID_IIterable_WebAccount,
        .iterator = &IID_IIterator_WebAccount,
    };
    struct token_args *args = impl_from_IUnknown( param );
    IFindAllAccountsResult *find_result;
    IVectorView_WebAccount *view;
    struct aad_account *accounts;
    IVector_IInspectable *vector;
    IWebAccount *account;
    UINT32 count, i;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING; /* the cache may be slow: never block the caller */
    if (FAILED(hr = aad_enum_accounts( &accounts, &count ))) return hr;
    TRACE( "found %u accounts.\n", count );

    if (SUCCEEDED(hr = vector_create( &iids, (void **)&vector )))
    {
        for (i = 0; SUCCEEDED(hr) && i < count; i++)
        {
            if (FAILED(hr = web_account_create( args->provider, accounts[i].account_id, accounts[i].user_name,
                                                accounts[i].authority, &account ))) break;
            hr = IVector_IInspectable_Append( vector, (IInspectable *)account );
            IWebAccount_Release( account );
        }
        if (SUCCEEDED(hr)) hr = IVector_IInspectable_GetView( vector, (IVectorView_IInspectable **)&view );
        IVector_IInspectable_Release( vector );
    }
    aad_free_accounts( accounts, count );
    if (FAILED(hr)) return hr;

    hr = find_all_accounts_result_create( view, &find_result );
    IVectorView_WebAccount_Release( view );
    if (SUCCEEDED(hr))
    {
        result->vt = VT_UNKNOWN;
        result->punkVal = (IUnknown *)find_result;
    }
    return hr;
}

static HRESULT find_accounts_async( IWebAccountProvider *provider, HSTRING account_id, const GUID *iid,
                                    async_operation_callback callback, IAsyncOperation_IInspectable **operation )
{
    struct token_args *args;
    HRESULT hr;

    if (!operation) return E_POINTER;
    if (!provider) return E_INVALIDARG;
    if (FAILED(hr = token_args_create( provider, account_id, &args ))) return hr;
    hr = async_operation_inspectable_create( iid, NULL, &args->IUnknown_iface, callback, operation );
    token_args_Release( &args->IUnknown_iface );
    return hr;
}

DEFINE_IINSPECTABLE( statics, IWebAuthenticationCoreManagerStatics, struct core_manager_statics, IActivationFactory_iface )

static HRESULT WINAPI statics_GetTokenSilentlyAsync( IWebAuthenticationCoreManagerStatics *iface, IWebTokenRequest *request,
                                                     IAsyncOperation_WebTokenRequestResult **operation )
{
    TRACE( "iface %p, request %p, operation %p.\n", iface, request, operation );
    return request_token_async( request, NULL, NULL, FALSE, &IID_IAsyncOperation_WebTokenRequestResult, (void **)operation );
}

static HRESULT WINAPI statics_GetTokenSilentlyWithWebAccountAsync( IWebAuthenticationCoreManagerStatics *iface, IWebTokenRequest *request,
                                                                   IWebAccount *account, IAsyncOperation_WebTokenRequestResult **operation )
{
    TRACE( "iface %p, request %p, account %p, operation %p.\n", iface, request, account, operation );
    return request_token_async( request, account, NULL, FALSE, &IID_IAsyncOperation_WebTokenRequestResult, (void **)operation );
}

static HRESULT WINAPI statics_RequestTokenAsync( IWebAuthenticationCoreManagerStatics *iface, IWebTokenRequest *request,
                                                 IAsyncOperation_WebTokenRequestResult **operation )
{
    TRACE( "iface %p, request %p, operation %p.\n", iface, request, operation );
    return request_token_async( request, NULL, NULL, TRUE, &IID_IAsyncOperation_WebTokenRequestResult, (void **)operation );
}

static HRESULT WINAPI statics_RequestTokenWithWebAccountAsync( IWebAuthenticationCoreManagerStatics *iface, IWebTokenRequest *request,
                                                               IWebAccount *account, IAsyncOperation_WebTokenRequestResult **operation )
{
    TRACE( "iface %p, request %p, account %p, operation %p.\n", iface, request, account, operation );
    return request_token_async( request, account, NULL, TRUE, &IID_IAsyncOperation_WebTokenRequestResult, (void **)operation );
}

static HRESULT WINAPI statics_FindAccountAsync( IWebAuthenticationCoreManagerStatics *iface, IWebAccountProvider *provider,
                                                HSTRING account_id, IAsyncOperation_WebAccount **operation )
{
    TRACE( "iface %p, provider %p, account_id %s, operation %p.\n", iface, provider, debugstr_hstring( account_id ), operation );
    return find_accounts_async( provider, account_id, &IID_IAsyncOperation_WebAccount, find_account_callback,
                                (IAsyncOperation_IInspectable **)operation );
}

static HRESULT WINAPI statics_FindAccountProviderAsync( IWebAuthenticationCoreManagerStatics *iface, HSTRING provider_id,
                                                        IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, operation %p.\n", iface, debugstr_hstring( provider_id ), operation );
    return find_provider_async( provider_id, NULL, operation );
}

static HRESULT WINAPI statics_FindAccountProviderWithAuthorityAsync( IWebAuthenticationCoreManagerStatics *iface, HSTRING provider_id,
                                                                     HSTRING authority, IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, authority %s, operation %p.\n", iface, debugstr_hstring( provider_id ),
           debugstr_hstring( authority ), operation );
    return find_provider_async( provider_id, authority, operation );
}

static const struct IWebAuthenticationCoreManagerStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IWebAuthenticationCoreManagerStatics methods */
    statics_GetTokenSilentlyAsync,
    statics_GetTokenSilentlyWithWebAccountAsync,
    statics_RequestTokenAsync,
    statics_RequestTokenWithWebAccountAsync,
    statics_FindAccountAsync,
    statics_FindAccountProviderAsync,
    statics_FindAccountProviderWithAuthorityAsync,
};

DEFINE_IINSPECTABLE( statics4, IWebAuthenticationCoreManagerStatics4, struct core_manager_statics, IActivationFactory_iface )

static HRESULT WINAPI statics4_FindAllAccountsAsync( IWebAuthenticationCoreManagerStatics4 *iface, IWebAccountProvider *provider,
                                                     IAsyncOperation_FindAllAccountsResult **operation )
{
    TRACE( "iface %p, provider %p, operation %p.\n", iface, provider, operation );
    return find_accounts_async( provider, NULL, &IID_IAsyncOperation_FindAllAccountsResult, find_all_accounts_callback,
                                (IAsyncOperation_IInspectable **)operation );
}

static HRESULT WINAPI statics4_FindAllAccountsWithClientIdAsync( IWebAuthenticationCoreManagerStatics4 *iface, IWebAccountProvider *provider,
                                                                 HSTRING client_id, IAsyncOperation_FindAllAccountsResult **operation )
{
    TRACE( "iface %p, provider %p, client_id %s, operation %p.\n", iface, provider, debugstr_hstring( client_id ), operation );
    /* accounts are shared between clients: the broker offers every app the accounts already signed in,
     * https://learn.microsoft.com/en-us/entra/msal/dotnet/acquiring-tokens/desktop-mobile/wam#what-is-a-broker */
    return find_accounts_async( provider, NULL, &IID_IAsyncOperation_FindAllAccountsResult, find_all_accounts_callback,
                                (IAsyncOperation_IInspectable **)operation );
}

static HRESULT WINAPI statics4_FindSystemAccountProviderAsync( IWebAuthenticationCoreManagerStatics4 *iface, HSTRING provider_id,
                                                               IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, operation %p.\n", iface, debugstr_hstring( provider_id ), operation );
    return find_provider_async( provider_id, NULL, operation );
}

static HRESULT WINAPI statics4_FindSystemAccountProviderWithAuthorityAsync( IWebAuthenticationCoreManagerStatics4 *iface, HSTRING provider_id,
                                                                            HSTRING authority, IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, authority %s, operation %p.\n", iface, debugstr_hstring( provider_id ),
           debugstr_hstring( authority ), operation );
    return find_provider_async( provider_id, authority, operation );
}

static HRESULT WINAPI statics4_FindSystemAccountProviderWithAuthorityForUserAsync( IWebAuthenticationCoreManagerStatics4 *iface, HSTRING provider_id,
                                                                                   HSTRING authority, IUser *user,
                                                                                   IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, authority %s, user %p, operation %p.\n", iface, debugstr_hstring( provider_id ),
           debugstr_hstring( authority ), user, operation );
    return find_provider_async( provider_id, authority, operation );
}

static const struct IWebAuthenticationCoreManagerStatics4Vtbl statics4_vtbl =
{
    statics4_QueryInterface,
    statics4_AddRef,
    statics4_Release,
    /* IInspectable methods */
    statics4_GetIids,
    statics4_GetRuntimeClassName,
    statics4_GetTrustLevel,
    /* IWebAuthenticationCoreManagerStatics4 methods */
    statics4_FindAllAccountsAsync,
    statics4_FindAllAccountsWithClientIdAsync,
    statics4_FindSystemAccountProviderAsync,
    statics4_FindSystemAccountProviderWithAuthorityAsync,
    statics4_FindSystemAccountProviderWithAuthorityForUserAsync,
};

DEFINE_IINSPECTABLE( interop, IWebAuthenticationCoreManagerInterop, struct core_manager_statics, IActivationFactory_iface )

static HRESULT interop_request_token( IInspectable *request_insp, IInspectable *account_insp, HWND window, REFIID iid, void **operation )
{
    IWebTokenRequest *request;
    IWebAccount *account = NULL;
    HRESULT hr;

    if (!request_insp) return E_INVALIDARG;
    if (FAILED(hr = IInspectable_QueryInterface( request_insp, &IID_IWebTokenRequest, (void **)&request ))) return hr;
    if (!account_insp || SUCCEEDED(hr = IInspectable_QueryInterface( account_insp, &IID_IWebAccount, (void **)&account )))
        hr = request_token_async( request, account, window, TRUE, iid, operation );
    if (account) IWebAccount_Release( account );
    IWebTokenRequest_Release( request );
    return hr;
}

static HRESULT WINAPI interop_RequestTokenForWindowAsync( IWebAuthenticationCoreManagerInterop *iface, HWND window, IInspectable *request,
                                                          REFIID iid, void **operation )
{
    TRACE( "iface %p, window %p, request %p, iid %s, operation %p.\n", iface, window, request, debugstr_guid( iid ), operation );
    return interop_request_token( request, NULL, window, iid, operation );
}

static HRESULT WINAPI interop_RequestTokenWithWebAccountForWindowAsync( IWebAuthenticationCoreManagerInterop *iface, HWND window,
                                                                        IInspectable *request, IInspectable *account,
                                                                        REFIID iid, void **operation )
{
    TRACE( "iface %p, window %p, request %p, account %p, iid %s, operation %p.\n", iface, window, request, account,
           debugstr_guid( iid ), operation );
    return interop_request_token( request, account, window, iid, operation );
}

static const struct IWebAuthenticationCoreManagerInteropVtbl interop_vtbl =
{
    interop_QueryInterface,
    interop_AddRef,
    interop_Release,
    /* IInspectable methods */
    interop_GetIids,
    interop_GetRuntimeClassName,
    interop_GetTrustLevel,
    /* IWebAuthenticationCoreManagerInterop methods */
    interop_RequestTokenForWindowAsync,
    interop_RequestTokenWithWebAccountForWindowAsync,
};

static struct core_manager_statics core_manager_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
    {&statics4_vtbl},
    {&interop_vtbl},
    1,
};

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *name = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "class %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;
    if (!wcscmp( name, RuntimeClass_Windows_Security_Authentication_Web_Core_WebAuthenticationCoreManager ))
        IActivationFactory_QueryInterface( &core_manager_statics.IActivationFactory_iface, &IID_IActivationFactory, (void **)factory );
    if (!wcscmp( name, RuntimeClass_Windows_Security_Authentication_Web_Core_WebTokenRequest ))
        IActivationFactory_QueryInterface( token_request_factory, &IID_IActivationFactory, (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}
