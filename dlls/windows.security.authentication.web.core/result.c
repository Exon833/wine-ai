/* WinRT Windows.Security.Authentication.Web.Core results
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

#include "private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(webauth);

/* WebProviderError */

struct provider_error
{
    IWebProviderError IWebProviderError_iface;
    LONG ref;

    UINT32 code;
    HSTRING message;
    IMap_HSTRING_HSTRING *properties;
};

static inline struct provider_error *impl_from_IWebProviderError( IWebProviderError *iface )
{
    return CONTAINING_RECORD( iface, struct provider_error, IWebProviderError_iface );
}

static HRESULT WINAPI error_QueryInterface( IWebProviderError *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IWebProviderError ))
    {
        IWebProviderError_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI error_AddRef( IWebProviderError *iface )
{
    struct provider_error *impl = impl_from_IWebProviderError( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI error_Release( IWebProviderError *iface )
{
    struct provider_error *impl = impl_from_IWebProviderError( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->properties) IMap_HSTRING_HSTRING_Release( impl->properties );
        WindowsDeleteString( impl->message );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( error, IWebProviderError )

static HRESULT WINAPI error_get_ErrorCode( IWebProviderError *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IWebProviderError( iface )->code;
    return S_OK;
}

static HRESULT WINAPI error_get_ErrorMessage( IWebProviderError *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebProviderError( iface )->message, value );
}

static HRESULT WINAPI error_get_Properties( IWebProviderError *iface, IMap_HSTRING_HSTRING **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    IMap_HSTRING_HSTRING_AddRef( (*value = impl_from_IWebProviderError( iface )->properties) );
    return S_OK;
}

static const struct IWebProviderErrorVtbl error_vtbl =
{
    error_QueryInterface,
    error_AddRef,
    error_Release,
    /* IInspectable methods */
    error_GetIids,
    error_GetRuntimeClassName,
    error_GetTrustLevel,
    /* IWebProviderError methods */
    error_get_ErrorCode,
    error_get_ErrorMessage,
    error_get_Properties,
};

static HRESULT provider_error_create( UINT32 code, const WCHAR *message, IWebProviderError **out )
{
    struct provider_error *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IWebProviderError_iface.lpVtbl = &error_vtbl;
    impl->ref = 1;
    impl->code = code;

    if (FAILED(hr = WindowsCreateString( message, message ? wcslen( message ) : 0, &impl->message )) ||
        FAILED(hr = string_map_create( NULL, 0, &impl->properties )))
    {
        error_Release( &impl->IWebProviderError_iface );
        return hr;
    }

    *out = &impl->IWebProviderError_iface;
    return S_OK;
}

/* WebTokenResponse */

struct token_response
{
    IWebTokenResponse IWebTokenResponse_iface;
    LONG ref;

    HSTRING token;
    IWebAccount *account;
    IMap_HSTRING_HSTRING *properties;
};

static inline struct token_response *impl_from_IWebTokenResponse( IWebTokenResponse *iface )
{
    return CONTAINING_RECORD( iface, struct token_response, IWebTokenResponse_iface );
}

static HRESULT WINAPI response_QueryInterface( IWebTokenResponse *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IWebTokenResponse ))
    {
        IWebTokenResponse_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI response_AddRef( IWebTokenResponse *iface )
{
    struct token_response *impl = impl_from_IWebTokenResponse( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI response_Release( IWebTokenResponse *iface )
{
    struct token_response *impl = impl_from_IWebTokenResponse( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->account) IWebAccount_Release( impl->account );
        if (impl->properties) IMap_HSTRING_HSTRING_Release( impl->properties );
        WindowsDeleteString( impl->token );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( response, IWebTokenResponse )

static HRESULT WINAPI response_get_Token( IWebTokenResponse *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebTokenResponse( iface )->token, value );
}

static HRESULT WINAPI response_get_ProviderError( IWebTokenResponse *iface, IWebProviderError **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI response_get_WebAccount( IWebTokenResponse *iface, IWebAccount **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if ((*value = impl_from_IWebTokenResponse( iface )->account)) IWebAccount_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI response_get_Properties( IWebTokenResponse *iface, IMap_HSTRING_HSTRING **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    IMap_HSTRING_HSTRING_AddRef( (*value = impl_from_IWebTokenResponse( iface )->properties) );
    return S_OK;
}

static const struct IWebTokenResponseVtbl response_vtbl =
{
    response_QueryInterface,
    response_AddRef,
    response_Release,
    /* IInspectable methods */
    response_GetIids,
    response_GetRuntimeClassName,
    response_GetTrustLevel,
    /* IWebTokenResponse methods */
    response_get_Token,
    response_get_ProviderError,
    response_get_WebAccount,
    response_get_Properties,
};

static HRESULT token_response_create( IWebAccountProvider *provider, const struct aad_result *result, IWebTokenResponse **out )
{
    const WCHAR *authority = NULL;
    struct token_response *impl;
    HRESULT hr;
    UINT32 i;

    for (i = 0; i < result->prop_count; i++)
        if (!wcscmp( result->props[i].name, L"Authority" )) authority = result->props[i].value;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IWebTokenResponse_iface.lpVtbl = &response_vtbl;
    impl->ref = 1;

    if (FAILED(hr = WindowsCreateString( result->access_token, result->access_token ? wcslen( result->access_token ) : 0, &impl->token )) ||
        FAILED(hr = web_account_create( provider, result->account_id, result->user_name, authority, &impl->account )) ||
        FAILED(hr = string_map_create( result->props, result->prop_count, &impl->properties )))
    {
        response_Release( &impl->IWebTokenResponse_iface );
        return hr;
    }

    *out = &impl->IWebTokenResponse_iface;
    return S_OK;
}

/* WebTokenRequestResult */

struct token_request_result
{
    IWebTokenRequestResult IWebTokenRequestResult_iface;
    LONG ref;

    WebTokenRequestStatus status;
    IVectorView_WebTokenResponse *responses;
    IWebProviderError *error;
};

static inline struct token_request_result *impl_from_IWebTokenRequestResult( IWebTokenRequestResult *iface )
{
    return CONTAINING_RECORD( iface, struct token_request_result, IWebTokenRequestResult_iface );
}

static HRESULT WINAPI result_QueryInterface( IWebTokenRequestResult *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IWebTokenRequestResult ))
    {
        IWebTokenRequestResult_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI result_AddRef( IWebTokenRequestResult *iface )
{
    struct token_request_result *impl = impl_from_IWebTokenRequestResult( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI result_Release( IWebTokenRequestResult *iface )
{
    struct token_request_result *impl = impl_from_IWebTokenRequestResult( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->responses) IVectorView_WebTokenResponse_Release( impl->responses );
        if (impl->error) IWebProviderError_Release( impl->error );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( result, IWebTokenRequestResult )

static HRESULT WINAPI result_get_ResponseData( IWebTokenRequestResult *iface, IVectorView_WebTokenResponse **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    IVectorView_WebTokenResponse_AddRef( (*value = impl_from_IWebTokenRequestResult( iface )->responses) );
    return S_OK;
}

static HRESULT WINAPI result_get_ResponseStatus( IWebTokenRequestResult *iface, WebTokenRequestStatus *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IWebTokenRequestResult( iface )->status;
    return S_OK;
}

static HRESULT WINAPI result_get_ResponseError( IWebTokenRequestResult *iface, IWebProviderError **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if ((*value = impl_from_IWebTokenRequestResult( iface )->error)) IWebProviderError_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI result_InvalidateCacheAsync( IWebTokenRequestResult *iface, IAsyncAction **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static const struct IWebTokenRequestResultVtbl result_vtbl =
{
    result_QueryInterface,
    result_AddRef,
    result_Release,
    /* IInspectable methods */
    result_GetIids,
    result_GetRuntimeClassName,
    result_GetTrustLevel,
    /* IWebTokenRequestResult methods */
    result_get_ResponseData,
    result_get_ResponseStatus,
    result_get_ResponseError,
    result_InvalidateCacheAsync,
};

static WebTokenRequestStatus status_from_error( HRESULT error )
{
    if (SUCCEEDED(error)) return WebTokenRequestStatus_Success;
    if (error == AAD_E_INTERACTION_REQUIRED) return WebTokenRequestStatus_UserInteractionRequired;
    if (error == AAD_E_USER_CANCEL) return WebTokenRequestStatus_UserCancel;
    return WebTokenRequestStatus_ProviderError;
}

HRESULT token_request_result_create( IWebAccountProvider *provider, const struct aad_result *result, IWebTokenRequestResult **out )
{
    static const struct vector_iids iids =
    {
        .vector = &IID_IVector_IInspectable,
        .view = &IID_IVectorView_WebTokenResponse,
        .iterable = &IID_IIterable_WebTokenResponse,
        .iterator = &IID_IIterator_WebTokenResponse,
    };
    struct token_request_result *impl;
    IWebTokenResponse *response;
    IVector_IInspectable *vector;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IWebTokenRequestResult_iface.lpVtbl = &result_vtbl;
    impl->ref = 1;
    impl->status = status_from_error( result->error );

    TRACE( "error %#lx, provider_error %#x, status %d.\n", result->error, result->provider_error, impl->status );

    if (FAILED(hr = vector_create( &iids, (void **)&vector ))) goto failed;
    if (impl->status == WebTokenRequestStatus_Success && SUCCEEDED(hr = token_response_create( provider, result, &response )))
    {
        hr = IVector_IInspectable_Append( vector, (IInspectable *)response );
        IWebTokenResponse_Release( response );
    }
    if (SUCCEEDED(hr)) hr = IVector_IInspectable_GetView( vector, (IVectorView_IInspectable **)&impl->responses );
    IVector_IInspectable_Release( vector );
    if (FAILED(hr)) goto failed;

    if (FAILED(result->error) && FAILED(hr = provider_error_create( result->provider_error, result->error_message, &impl->error )))
        goto failed;

    *out = &impl->IWebTokenRequestResult_iface;
    return S_OK;

failed:
    result_Release( &impl->IWebTokenRequestResult_iface );
    return hr;
}

/* FindAllAccountsResult */

struct find_all_accounts_result
{
    IFindAllAccountsResult IFindAllAccountsResult_iface;
    LONG ref;

    IVectorView_WebAccount *accounts;
};

static inline struct find_all_accounts_result *impl_from_IFindAllAccountsResult( IFindAllAccountsResult *iface )
{
    return CONTAINING_RECORD( iface, struct find_all_accounts_result, IFindAllAccountsResult_iface );
}

static HRESULT WINAPI find_all_QueryInterface( IFindAllAccountsResult *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IFindAllAccountsResult ))
    {
        IFindAllAccountsResult_AddRef( (*out = iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI find_all_AddRef( IFindAllAccountsResult *iface )
{
    struct find_all_accounts_result *impl = impl_from_IFindAllAccountsResult( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI find_all_Release( IFindAllAccountsResult *iface )
{
    struct find_all_accounts_result *impl = impl_from_IFindAllAccountsResult( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IVectorView_WebAccount_Release( impl->accounts );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( find_all, IFindAllAccountsResult )

static HRESULT WINAPI find_all_get_Accounts( IFindAllAccountsResult *iface, IVectorView_WebAccount **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    IVectorView_WebAccount_AddRef( (*value = impl_from_IFindAllAccountsResult( iface )->accounts) );
    return S_OK;
}

static HRESULT WINAPI find_all_get_Status( IFindAllAccountsResult *iface, FindAllWebAccountsStatus *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FindAllWebAccountsStatus_Success;
    return S_OK;
}

static HRESULT WINAPI find_all_get_ProviderError( IFindAllAccountsResult *iface, IWebProviderError **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static const struct IFindAllAccountsResultVtbl find_all_vtbl =
{
    find_all_QueryInterface,
    find_all_AddRef,
    find_all_Release,
    /* IInspectable methods */
    find_all_GetIids,
    find_all_GetRuntimeClassName,
    find_all_GetTrustLevel,
    /* IFindAllAccountsResult methods */
    find_all_get_Accounts,
    find_all_get_Status,
    find_all_get_ProviderError,
};

HRESULT find_all_accounts_result_create( IVectorView_WebAccount *accounts, IFindAllAccountsResult **out )
{
    struct find_all_accounts_result *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IFindAllAccountsResult_iface.lpVtbl = &find_all_vtbl;
    impl->ref = 1;
    IVectorView_WebAccount_AddRef( (impl->accounts = accounts) );

    *out = &impl->IFindAllAccountsResult_iface;
    return S_OK;
}
