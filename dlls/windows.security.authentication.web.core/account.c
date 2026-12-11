/* WinRT Windows.Security.Credentials WebAccountProvider and WebAccount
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

struct web_account_provider
{
    IWebAccountProvider IWebAccountProvider_iface;
    IWebAccountProvider2 IWebAccountProvider2_iface;
    LONG ref;

    HSTRING id;
    HSTRING display_name;
    HSTRING authority;
};

static inline struct web_account_provider *impl_from_IWebAccountProvider( IWebAccountProvider *iface )
{
    return CONTAINING_RECORD( iface, struct web_account_provider, IWebAccountProvider_iface );
}

static HRESULT WINAPI provider_QueryInterface( IWebAccountProvider *iface, REFIID iid, void **out )
{
    struct web_account_provider *impl = impl_from_IWebAccountProvider( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IWebAccountProvider ))
        *out = &impl->IWebAccountProvider_iface;
    else if (IsEqualGUID( iid, &IID_IWebAccountProvider2 ))
        *out = &impl->IWebAccountProvider2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( *out );
    return S_OK;
}

static ULONG WINAPI provider_AddRef( IWebAccountProvider *iface )
{
    struct web_account_provider *impl = impl_from_IWebAccountProvider( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI provider_Release( IWebAccountProvider *iface )
{
    struct web_account_provider *impl = impl_from_IWebAccountProvider( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        WindowsDeleteString( impl->id );
        WindowsDeleteString( impl->display_name );
        WindowsDeleteString( impl->authority );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( provider, IWebAccountProvider )

static HRESULT WINAPI provider_get_Id( IWebAccountProvider *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebAccountProvider( iface )->id, value );
}

static HRESULT WINAPI provider_get_DisplayName( IWebAccountProvider *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebAccountProvider( iface )->display_name, value );
}

static HRESULT WINAPI provider_get_IconUri( IWebAccountProvider *iface, IUriRuntimeClass **value )
{
    FIXME( "iface %p, value %p semi-stub!\n", iface, value );
    *value = NULL;
    return S_OK;
}

static const struct IWebAccountProviderVtbl provider_vtbl =
{
    provider_QueryInterface,
    provider_AddRef,
    provider_Release,
    /* IInspectable methods */
    provider_GetIids,
    provider_GetRuntimeClassName,
    provider_GetTrustLevel,
    /* IWebAccountProvider methods */
    provider_get_Id,
    provider_get_DisplayName,
    provider_get_IconUri,
};

DEFINE_IINSPECTABLE( provider2, IWebAccountProvider2, struct web_account_provider, IWebAccountProvider_iface )

static HRESULT WINAPI provider2_get_DisplayPurpose( IWebAccountProvider2 *iface, HSTRING *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI provider2_get_Authority( IWebAccountProvider2 *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebAccountProvider2( iface )->authority, value );
}

static const struct IWebAccountProvider2Vtbl provider2_vtbl =
{
    provider2_QueryInterface,
    provider2_AddRef,
    provider2_Release,
    /* IInspectable methods */
    provider2_GetIids,
    provider2_GetRuntimeClassName,
    provider2_GetTrustLevel,
    /* IWebAccountProvider2 methods */
    provider2_get_DisplayPurpose,
    provider2_get_Authority,
};

HRESULT web_account_provider_create( const WCHAR *id, const WCHAR *display_name, HSTRING authority, IWebAccountProvider **out )
{
    struct web_account_provider *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IWebAccountProvider_iface.lpVtbl = &provider_vtbl;
    impl->IWebAccountProvider2_iface.lpVtbl = &provider2_vtbl;
    impl->ref = 1;

    if (FAILED(hr = WindowsCreateString( id, wcslen( id ), &impl->id )) ||
        FAILED(hr = WindowsCreateString( display_name, wcslen( display_name ), &impl->display_name )) ||
        FAILED(hr = WindowsDuplicateString( authority, &impl->authority )))
    {
        provider_Release( &impl->IWebAccountProvider_iface );
        return hr;
    }

    *out = &impl->IWebAccountProvider_iface;
    TRACE( "created %p, authority %s.\n", *out, debugstr_hstring( authority ) );
    return S_OK;
}

struct web_account
{
    IWebAccount IWebAccount_iface;
    IWebAccount2 IWebAccount2_iface;
    LONG ref;

    IWebAccountProvider *provider;
    HSTRING id;
    HSTRING user_name;
    IMap_HSTRING_HSTRING *properties;
};

static inline struct web_account *impl_from_IWebAccount( IWebAccount *iface )
{
    return CONTAINING_RECORD( iface, struct web_account, IWebAccount_iface );
}

static HRESULT WINAPI account_QueryInterface( IWebAccount *iface, REFIID iid, void **out )
{
    struct web_account *impl = impl_from_IWebAccount( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IWebAccount ))
        *out = &impl->IWebAccount_iface;
    else if (IsEqualGUID( iid, &IID_IWebAccount2 ))
        *out = &impl->IWebAccount2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( *out );
    return S_OK;
}

static ULONG WINAPI account_AddRef( IWebAccount *iface )
{
    struct web_account *impl = impl_from_IWebAccount( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI account_Release( IWebAccount *iface )
{
    struct web_account *impl = impl_from_IWebAccount( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->provider) IWebAccountProvider_Release( impl->provider );
        if (impl->properties) IMap_HSTRING_HSTRING_Release( impl->properties );
        WindowsDeleteString( impl->id );
        WindowsDeleteString( impl->user_name );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( account, IWebAccount )

static HRESULT WINAPI account_get_WebAccountProvider( IWebAccount *iface, IWebAccountProvider **value )
{
    struct web_account *impl = impl_from_IWebAccount( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if ((*value = impl->provider)) IWebAccountProvider_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI account_get_UserName( IWebAccount *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebAccount( iface )->user_name, value );
}

static HRESULT WINAPI account_get_State( IWebAccount *iface, WebAccountState *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = WebAccountState_Connected;
    return S_OK;
}

static const struct IWebAccountVtbl account_vtbl =
{
    account_QueryInterface,
    account_AddRef,
    account_Release,
    /* IInspectable methods */
    account_GetIids,
    account_GetRuntimeClassName,
    account_GetTrustLevel,
    /* IWebAccount methods */
    account_get_WebAccountProvider,
    account_get_UserName,
    account_get_State,
};

DEFINE_IINSPECTABLE( account2, IWebAccount2, struct web_account, IWebAccount_iface )

static HRESULT WINAPI account2_get_Id( IWebAccount2 *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebAccount2( iface )->id, value );
}

static HRESULT WINAPI account2_get_Properties( IWebAccount2 *iface, IMapView_HSTRING_HSTRING **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return IMap_HSTRING_HSTRING_GetView( impl_from_IWebAccount2( iface )->properties, value );
}

static HRESULT WINAPI account2_GetPictureAsync( IWebAccount2 *iface, WebAccountPictureSize size,
                                                IAsyncOperation_IRandomAccessStream **operation )
{
    FIXME( "iface %p, size %d, operation %p stub!\n", iface, size, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI account2_SignOutAsync( IWebAccount2 *iface, IAsyncAction **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI account2_SignOutWithClientIdAsync( IWebAccount2 *iface, HSTRING client_id, IAsyncAction **operation )
{
    FIXME( "iface %p, client_id %s, operation %p stub!\n", iface, debugstr_hstring( client_id ), operation );
    return E_NOTIMPL;
}

static const struct IWebAccount2Vtbl account2_vtbl =
{
    account2_QueryInterface,
    account2_AddRef,
    account2_Release,
    /* IInspectable methods */
    account2_GetIids,
    account2_GetRuntimeClassName,
    account2_GetTrustLevel,
    /* IWebAccount2 methods */
    account2_get_Id,
    account2_get_Properties,
    account2_GetPictureAsync,
    account2_SignOutAsync,
    account2_SignOutWithClientIdAsync,
};

/* The account id is "<object id>.<tenant id>"; apps read these back from WebAccount.Properties. */
static HRESULT account_properties_create( const WCHAR *id, const WCHAR *user_name, const WCHAR *authority,
                                          IMap_HSTRING_HSTRING **out )
{
    WCHAR *oid = id ? wcsdup( id ) : NULL, *tid = oid ? wcschr( oid, '.' ) : NULL;
    struct aad_param props[4];
    UINT32 count = 0;
    HRESULT hr;

    if (tid) *tid++ = 0;
    if (authority) props[count++] = (struct aad_param){ (WCHAR *)L"Authority", (WCHAR *)authority };
    if (tid) props[count++] = (struct aad_param){ (WCHAR *)L"TenantId", tid };
    if (tid) props[count++] = (struct aad_param){ (WCHAR *)L"OID", oid };
    if (user_name) props[count++] = (struct aad_param){ (WCHAR *)L"UPN", (WCHAR *)user_name };
    hr = string_map_create( props, count, out );
    free( oid );
    return hr;
}

HRESULT web_account_create( IWebAccountProvider *provider, const WCHAR *id, const WCHAR *user_name,
                            const WCHAR *authority, IWebAccount **out )
{
    struct web_account *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IWebAccount_iface.lpVtbl = &account_vtbl;
    impl->IWebAccount2_iface.lpVtbl = &account2_vtbl;
    impl->ref = 1;
    if ((impl->provider = provider)) IWebAccountProvider_AddRef( provider );

    if (FAILED(hr = WindowsCreateString( id, id ? wcslen( id ) : 0, &impl->id )) ||
        FAILED(hr = WindowsCreateString( user_name, user_name ? wcslen( user_name ) : 0, &impl->user_name )) ||
        FAILED(hr = account_properties_create( id, user_name, authority, &impl->properties )))
    {
        account_Release( &impl->IWebAccount_iface );
        return hr;
    }

    *out = &impl->IWebAccount_iface;
    TRACE( "created %p, id %s.\n", *out, debugstr_w( id ) );
    return S_OK;
}
