/* WinRT Windows.Security.Authentication.Web.Core WebTokenRequest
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

struct token_request
{
    IWebTokenRequest IWebTokenRequest_iface;
    IWebTokenRequest2 IWebTokenRequest2_iface;
    IWebTokenRequest3 IWebTokenRequest3_iface;
    LONG ref;

    IWebAccountProvider *provider;
    HSTRING scope;
    HSTRING client_id;
    WebTokenRequestPromptType prompt_type;
    IMap_HSTRING_HSTRING *properties;
    IMap_HSTRING_HSTRING *app_properties;
    HSTRING correlation_id;
};

static inline struct token_request *impl_from_IWebTokenRequest( IWebTokenRequest *iface )
{
    return CONTAINING_RECORD( iface, struct token_request, IWebTokenRequest_iface );
}

static HRESULT WINAPI request_QueryInterface( IWebTokenRequest *iface, REFIID iid, void **out )
{
    struct token_request *impl = impl_from_IWebTokenRequest( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IWebTokenRequest ))
        *out = &impl->IWebTokenRequest_iface;
    else if (IsEqualGUID( iid, &IID_IWebTokenRequest2 ))
        *out = &impl->IWebTokenRequest2_iface;
    else if (IsEqualGUID( iid, &IID_IWebTokenRequest3 ))
        *out = &impl->IWebTokenRequest3_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( *out );
    return S_OK;
}

static ULONG WINAPI request_AddRef( IWebTokenRequest *iface )
{
    struct token_request *impl = impl_from_IWebTokenRequest( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI request_Release( IWebTokenRequest *iface )
{
    struct token_request *impl = impl_from_IWebTokenRequest( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->provider) IWebAccountProvider_Release( impl->provider );
        if (impl->properties) IMap_HSTRING_HSTRING_Release( impl->properties );
        if (impl->app_properties) IMap_HSTRING_HSTRING_Release( impl->app_properties );
        WindowsDeleteString( impl->scope );
        WindowsDeleteString( impl->client_id );
        WindowsDeleteString( impl->correlation_id );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( request, IWebTokenRequest )

static HRESULT WINAPI request_get_WebAccountProvider( IWebTokenRequest *iface, IWebAccountProvider **value )
{
    struct token_request *impl = impl_from_IWebTokenRequest( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if ((*value = impl->provider)) IWebAccountProvider_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI request_get_Scope( IWebTokenRequest *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebTokenRequest( iface )->scope, value );
}

static HRESULT WINAPI request_get_ClientId( IWebTokenRequest *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebTokenRequest( iface )->client_id, value );
}

static HRESULT WINAPI request_get_PromptType( IWebTokenRequest *iface, WebTokenRequestPromptType *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl_from_IWebTokenRequest( iface )->prompt_type;
    return S_OK;
}

static HRESULT WINAPI request_get_Properties( IWebTokenRequest *iface, IMap_HSTRING_HSTRING **value )
{
    struct token_request *impl = impl_from_IWebTokenRequest( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    IMap_HSTRING_HSTRING_AddRef( (*value = impl->properties) );
    return S_OK;
}

static const struct IWebTokenRequestVtbl request_vtbl =
{
    request_QueryInterface,
    request_AddRef,
    request_Release,
    /* IInspectable methods */
    request_GetIids,
    request_GetRuntimeClassName,
    request_GetTrustLevel,
    /* IWebTokenRequest methods */
    request_get_WebAccountProvider,
    request_get_Scope,
    request_get_ClientId,
    request_get_PromptType,
    request_get_Properties,
};

DEFINE_IINSPECTABLE( request2, IWebTokenRequest2, struct token_request, IWebTokenRequest_iface )

static HRESULT WINAPI request2_get_AppProperties( IWebTokenRequest2 *iface, IMap_HSTRING_HSTRING **value )
{
    struct token_request *impl = impl_from_IWebTokenRequest2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    IMap_HSTRING_HSTRING_AddRef( (*value = impl->app_properties) );
    return S_OK;
}

static const struct IWebTokenRequest2Vtbl request2_vtbl =
{
    request2_QueryInterface,
    request2_AddRef,
    request2_Release,
    /* IInspectable methods */
    request2_GetIids,
    request2_GetRuntimeClassName,
    request2_GetTrustLevel,
    /* IWebTokenRequest2 methods */
    request2_get_AppProperties,
};

DEFINE_IINSPECTABLE( request3, IWebTokenRequest3, struct token_request, IWebTokenRequest_iface )

static HRESULT WINAPI request3_get_CorrelationId( IWebTokenRequest3 *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IWebTokenRequest3( iface )->correlation_id, value );
}

static HRESULT WINAPI request3_put_CorrelationId( IWebTokenRequest3 *iface, HSTRING value )
{
    struct token_request *impl = impl_from_IWebTokenRequest3( iface );
    HSTRING copy;
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    WindowsDeleteString( impl->correlation_id );
    impl->correlation_id = copy;
    return S_OK;
}

static const struct IWebTokenRequest3Vtbl request3_vtbl =
{
    request3_QueryInterface,
    request3_AddRef,
    request3_Release,
    /* IInspectable methods */
    request3_GetIids,
    request3_GetRuntimeClassName,
    request3_GetTrustLevel,
    /* IWebTokenRequest3 methods */
    request3_get_CorrelationId,
    request3_put_CorrelationId,
};

static HRESULT token_request_create( IWebAccountProvider *provider, HSTRING scope, HSTRING client_id,
                                     WebTokenRequestPromptType prompt_type, IWebTokenRequest **out )
{
    struct token_request *impl;
    HRESULT hr;

    TRACE( "provider %p, scope %s, client_id %s, prompt_type %d.\n", provider, debugstr_hstring( scope ),
           debugstr_hstring( client_id ), prompt_type );

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IWebTokenRequest_iface.lpVtbl = &request_vtbl;
    impl->IWebTokenRequest2_iface.lpVtbl = &request2_vtbl;
    impl->IWebTokenRequest3_iface.lpVtbl = &request3_vtbl;
    impl->ref = 1;
    impl->prompt_type = prompt_type;
    if ((impl->provider = provider)) IWebAccountProvider_AddRef( provider );

    if (FAILED(hr = WindowsDuplicateString( scope, &impl->scope )) ||
        FAILED(hr = WindowsDuplicateString( client_id, &impl->client_id )) ||
        FAILED(hr = string_map_create( NULL, 0, &impl->properties )) ||
        FAILED(hr = string_map_create( NULL, 0, &impl->app_properties )))
    {
        request_Release( &impl->IWebTokenRequest_iface );
        return hr;
    }

    *out = &impl->IWebTokenRequest_iface;
    TRACE( "created %p.\n", *out );
    return S_OK;
}

struct token_request_factory
{
    IActivationFactory IActivationFactory_iface;
    IWebTokenRequestFactory IWebTokenRequestFactory_iface;
    LONG ref;
};

static inline struct token_request_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct token_request_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct token_request_factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IWebTokenRequestFactory ))
        *out = &impl->IWebTokenRequestFactory_iface;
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
    struct token_request_factory *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct token_request_factory *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( factory, IActivationFactory )

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p: WebTokenRequest has no default constructor.\n", iface, instance );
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

DEFINE_IINSPECTABLE( request_factory, IWebTokenRequestFactory, struct token_request_factory, IActivationFactory_iface )

static HRESULT WINAPI request_factory_Create( IWebTokenRequestFactory *iface, IWebAccountProvider *provider, HSTRING scope,
                                              HSTRING client_id, IWebTokenRequest **value )
{
    return token_request_create( provider, scope, client_id, WebTokenRequestPromptType_Default, value );
}

static HRESULT WINAPI request_factory_CreateWithPromptType( IWebTokenRequestFactory *iface, IWebAccountProvider *provider, HSTRING scope,
                                                            HSTRING client_id, WebTokenRequestPromptType prompt_type,
                                                            IWebTokenRequest **value )
{
    return token_request_create( provider, scope, client_id, prompt_type, value );
}

static HRESULT WINAPI request_factory_CreateWithProvider( IWebTokenRequestFactory *iface, IWebAccountProvider *provider,
                                                          IWebTokenRequest **value )
{
    return token_request_create( provider, NULL, NULL, WebTokenRequestPromptType_Default, value );
}

static HRESULT WINAPI request_factory_CreateWithScope( IWebTokenRequestFactory *iface, IWebAccountProvider *provider, HSTRING scope,
                                                       IWebTokenRequest **value )
{
    return token_request_create( provider, scope, NULL, WebTokenRequestPromptType_Default, value );
}

static const struct IWebTokenRequestFactoryVtbl request_factory_vtbl =
{
    request_factory_QueryInterface,
    request_factory_AddRef,
    request_factory_Release,
    /* IInspectable methods */
    request_factory_GetIids,
    request_factory_GetRuntimeClassName,
    request_factory_GetTrustLevel,
    /* IWebTokenRequestFactory methods */
    request_factory_Create,
    request_factory_CreateWithPromptType,
    request_factory_CreateWithProvider,
    request_factory_CreateWithScope,
};

static struct token_request_factory token_request_factory_impl =
{
    {&factory_vtbl},
    {&request_factory_vtbl},
    1,
};

IActivationFactory *token_request_factory = &token_request_factory_impl.IActivationFactory_iface;
