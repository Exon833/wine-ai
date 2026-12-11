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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(webauth);

/* Behaves like Windows with no web account providers installed: every
 * provider lookup completes with a NULL provider. */

struct core_manager_statics
{
    IActivationFactory IActivationFactory_iface;
    IWebAuthenticationCoreManagerStatics IWebAuthenticationCoreManagerStatics_iface;
    IWebAuthenticationCoreManagerStatics4 IWebAuthenticationCoreManagerStatics4_iface;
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

static HRESULT find_no_provider( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    return S_OK; /* empty result: the operation completes with a NULL WebAccountProvider */
}

static HRESULT find_provider_async( IAsyncOperation_WebAccountProvider **operation )
{
    return async_operation_inspectable_create( &IID_IAsyncOperation_WebAccountProvider, NULL, NULL, find_no_provider,
                                               (IAsyncOperation_IInspectable **)operation );
}

DEFINE_IINSPECTABLE( statics, IWebAuthenticationCoreManagerStatics, struct core_manager_statics, IActivationFactory_iface )

static HRESULT WINAPI statics_GetTokenSilentlyAsync( IWebAuthenticationCoreManagerStatics *iface, IWebTokenRequest *request,
                                                     IAsyncOperation_WebTokenRequestResult **operation )
{
    FIXME( "iface %p, request %p, operation %p stub!\n", iface, request, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_GetTokenSilentlyWithWebAccountAsync( IWebAuthenticationCoreManagerStatics *iface, IWebTokenRequest *request,
                                                                   IWebAccount *account, IAsyncOperation_WebTokenRequestResult **operation )
{
    FIXME( "iface %p, request %p, account %p, operation %p stub!\n", iface, request, account, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_RequestTokenAsync( IWebAuthenticationCoreManagerStatics *iface, IWebTokenRequest *request,
                                                 IAsyncOperation_WebTokenRequestResult **operation )
{
    FIXME( "iface %p, request %p, operation %p stub!\n", iface, request, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_RequestTokenWithWebAccountAsync( IWebAuthenticationCoreManagerStatics *iface, IWebTokenRequest *request,
                                                               IWebAccount *account, IAsyncOperation_WebTokenRequestResult **operation )
{
    FIXME( "iface %p, request %p, account %p, operation %p stub!\n", iface, request, account, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_FindAccountAsync( IWebAuthenticationCoreManagerStatics *iface, IWebAccountProvider *provider,
                                                HSTRING account_id, IAsyncOperation_WebAccount **operation )
{
    FIXME( "iface %p, provider %p, account_id %s, operation %p stub!\n", iface, provider, debugstr_hstring( account_id ), operation );
    if (!provider) return E_INVALIDARG;
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_FindAccountProviderAsync( IWebAuthenticationCoreManagerStatics *iface, HSTRING provider_id,
                                                        IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, operation %p.\n", iface, debugstr_hstring( provider_id ), operation );
    return find_provider_async( operation );
}

static HRESULT WINAPI statics_FindAccountProviderWithAuthorityAsync( IWebAuthenticationCoreManagerStatics *iface, HSTRING provider_id,
                                                                     HSTRING authority, IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, authority %s, operation %p.\n", iface, debugstr_hstring( provider_id ),
           debugstr_hstring( authority ), operation );
    return find_provider_async( operation );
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
    FIXME( "iface %p, provider %p, operation %p stub!\n", iface, provider, operation );
    if (!provider) return E_INVALIDARG;
    return E_NOTIMPL;
}

static HRESULT WINAPI statics4_FindAllAccountsWithClientIdAsync( IWebAuthenticationCoreManagerStatics4 *iface, IWebAccountProvider *provider,
                                                                 HSTRING client_id, IAsyncOperation_FindAllAccountsResult **operation )
{
    FIXME( "iface %p, provider %p, client_id %s, operation %p stub!\n", iface, provider, debugstr_hstring( client_id ), operation );
    if (!provider) return E_INVALIDARG;
    return E_NOTIMPL;
}

static HRESULT WINAPI statics4_FindSystemAccountProviderAsync( IWebAuthenticationCoreManagerStatics4 *iface, HSTRING provider_id,
                                                               IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, operation %p.\n", iface, debugstr_hstring( provider_id ), operation );
    return find_provider_async( operation );
}

static HRESULT WINAPI statics4_FindSystemAccountProviderWithAuthorityAsync( IWebAuthenticationCoreManagerStatics4 *iface, HSTRING provider_id,
                                                                            HSTRING authority, IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, authority %s, operation %p.\n", iface, debugstr_hstring( provider_id ),
           debugstr_hstring( authority ), operation );
    return find_provider_async( operation );
}

static HRESULT WINAPI statics4_FindSystemAccountProviderWithAuthorityForUserAsync( IWebAuthenticationCoreManagerStatics4 *iface, HSTRING provider_id,
                                                                                   HSTRING authority, IUser *user,
                                                                                   IAsyncOperation_WebAccountProvider **operation )
{
    TRACE( "iface %p, provider_id %s, authority %s, user %p, operation %p.\n", iface, debugstr_hstring( provider_id ),
           debugstr_hstring( authority ), user, operation );
    return find_provider_async( operation );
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

static struct core_manager_statics core_manager_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
    {&statics4_vtbl},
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

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}
