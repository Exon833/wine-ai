/* IMap<HSTRING, HSTRING> implementation for request and response properties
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

/* Values may hold tokens: only keys are ever traced. */

struct map_entry
{
    HSTRING key;
    HSTRING value;
};

struct string_map
{
    IMap_HSTRING_HSTRING IMap_HSTRING_HSTRING_iface;
    IMapView_HSTRING_HSTRING IMapView_HSTRING_HSTRING_iface;
    IIterable_IKeyValuePair_HSTRING_HSTRING IIterable_IKeyValuePair_HSTRING_HSTRING_iface;
    LONG ref;

    struct map_entry *entries;
    UINT32 size;
};

static inline struct string_map *impl_from_IMap_HSTRING_HSTRING( IMap_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct string_map, IMap_HSTRING_HSTRING_iface );
}

static struct map_entry *find_entry( struct string_map *map, HSTRING key )
{
    INT32 order;
    UINT32 i;

    for (i = 0; i < map->size; i++)
        if (SUCCEEDED(WindowsCompareStringOrdinal( map->entries[i].key, key, &order )) && !order) return &map->entries[i];
    return NULL;
}

static HRESULT WINAPI map_QueryInterface( IMap_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    struct string_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMap_HSTRING_HSTRING ))
        *out = &impl->IMap_HSTRING_HSTRING_iface;
    else if (IsEqualGUID( iid, &IID_IMapView_HSTRING_HSTRING ))
        *out = &impl->IMapView_HSTRING_HSTRING_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING ))
        *out = &impl->IIterable_IKeyValuePair_HSTRING_HSTRING_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( *out );
    return S_OK;
}

static ULONG WINAPI map_AddRef( IMap_HSTRING_HSTRING *iface )
{
    struct string_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI map_Release( IMap_HSTRING_HSTRING *iface )
{
    struct string_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMap_HSTRING_HSTRING_Clear( iface );
        free( impl->entries );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( map, IMap_HSTRING_HSTRING )

static HRESULT WINAPI map_Lookup( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING *value )
{
    struct map_entry *entry = find_entry( impl_from_IMap_HSTRING_HSTRING( iface ), key );

    TRACE( "iface %p, key %s, found %d.\n", iface, debugstr_hstring( key ), !!entry );

    if (!entry) return E_BOUNDS;
    return WindowsDuplicateString( entry->value, value );
}

static HRESULT WINAPI map_get_Size( IMap_HSTRING_HSTRING *iface, UINT32 *size )
{
    TRACE( "iface %p, size %p.\n", iface, size );
    *size = impl_from_IMap_HSTRING_HSTRING( iface )->size;
    return S_OK;
}

static HRESULT WINAPI map_HasKey( IMap_HSTRING_HSTRING *iface, HSTRING key, boolean *found )
{
    *found = !!find_entry( impl_from_IMap_HSTRING_HSTRING( iface ), key );
    TRACE( "iface %p, key %s, found %d.\n", iface, debugstr_hstring( key ), *found );
    return S_OK;
}

static HRESULT WINAPI map_GetView( IMap_HSTRING_HSTRING *iface, IMapView_HSTRING_HSTRING **view )
{
    struct string_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );

    TRACE( "iface %p, view %p.\n", iface, view );

    /* shortcut: the view is live, not a snapshot; nobody modifies the maps after handing out views. */
    IMapView_HSTRING_HSTRING_AddRef( (*view = &impl->IMapView_HSTRING_HSTRING_iface) );
    return S_OK;
}

static HRESULT WINAPI map_Insert( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING value, boolean *replaced )
{
    struct string_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    struct map_entry *entry, *entries;
    HSTRING copy;
    HRESULT hr;

    TRACE( "iface %p, key %s, replaced %p.\n", iface, debugstr_hstring( key ), replaced );

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    if ((*replaced = !!(entry = find_entry( impl, key ))))
    {
        WindowsDeleteString( entry->value );
        entry->value = copy;
        return S_OK;
    }

    if (!(entries = realloc( impl->entries, (impl->size + 1) * sizeof(*entries) )))
    {
        WindowsDeleteString( copy );
        return E_OUTOFMEMORY;
    }
    impl->entries = entries;
    entry = &entries[impl->size];
    if (FAILED(hr = WindowsDuplicateString( key, &entry->key )))
    {
        WindowsDeleteString( copy );
        return hr;
    }
    entry->value = copy;
    impl->size++;
    return S_OK;
}

static HRESULT WINAPI map_Remove( IMap_HSTRING_HSTRING *iface, HSTRING key )
{
    struct string_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );
    struct map_entry *entry = find_entry( impl, key );

    TRACE( "iface %p, key %s.\n", iface, debugstr_hstring( key ) );

    if (!entry) return E_BOUNDS;
    WindowsDeleteString( entry->key );
    WindowsDeleteString( entry->value );
    /* keep the order, live iterators index into it */
    memmove( entry, entry + 1, (impl->entries + --impl->size - entry) * sizeof(*entry) );
    return S_OK;
}

static HRESULT WINAPI map_Clear( IMap_HSTRING_HSTRING *iface )
{
    struct string_map *impl = impl_from_IMap_HSTRING_HSTRING( iface );

    TRACE( "iface %p.\n", iface );

    while (impl->size--)
    {
        WindowsDeleteString( impl->entries[impl->size].key );
        WindowsDeleteString( impl->entries[impl->size].value );
    }
    impl->size = 0;
    return S_OK;
}

static const struct IMap_HSTRING_HSTRINGVtbl map_vtbl =
{
    map_QueryInterface,
    map_AddRef,
    map_Release,
    /* IInspectable methods */
    map_GetIids,
    map_GetRuntimeClassName,
    map_GetTrustLevel,
    /* IMap<HSTRING, HSTRING> methods */
    map_Lookup,
    map_get_Size,
    map_HasKey,
    map_GetView,
    map_Insert,
    map_Remove,
    map_Clear,
};

DEFINE_IINSPECTABLE( map_view, IMapView_HSTRING_HSTRING, struct string_map, IMap_HSTRING_HSTRING_iface )

static HRESULT WINAPI map_view_Lookup( IMapView_HSTRING_HSTRING *iface, HSTRING key, HSTRING *value )
{
    struct string_map *impl = impl_from_IMapView_HSTRING_HSTRING( iface );
    return IMap_HSTRING_HSTRING_Lookup( &impl->IMap_HSTRING_HSTRING_iface, key, value );
}

static HRESULT WINAPI map_view_get_Size( IMapView_HSTRING_HSTRING *iface, UINT32 *size )
{
    struct string_map *impl = impl_from_IMapView_HSTRING_HSTRING( iface );
    return IMap_HSTRING_HSTRING_get_Size( &impl->IMap_HSTRING_HSTRING_iface, size );
}

static HRESULT WINAPI map_view_HasKey( IMapView_HSTRING_HSTRING *iface, HSTRING key, boolean *found )
{
    struct string_map *impl = impl_from_IMapView_HSTRING_HSTRING( iface );
    return IMap_HSTRING_HSTRING_HasKey( &impl->IMap_HSTRING_HSTRING_iface, key, found );
}

static HRESULT WINAPI map_view_Split( IMapView_HSTRING_HSTRING *iface, IMapView_HSTRING_HSTRING **first,
                                      IMapView_HSTRING_HSTRING **second )
{
    FIXME( "iface %p, first %p, second %p stub!\n", iface, first, second );
    *first = *second = NULL;
    return S_OK;
}

static const struct IMapView_HSTRING_HSTRINGVtbl map_view_vtbl =
{
    map_view_QueryInterface,
    map_view_AddRef,
    map_view_Release,
    /* IInspectable methods */
    map_view_GetIids,
    map_view_GetRuntimeClassName,
    map_view_GetTrustLevel,
    /* IMapView<HSTRING, HSTRING> methods */
    map_view_Lookup,
    map_view_get_Size,
    map_view_HasKey,
    map_view_Split,
};

/* A key/value pair handed out by the iterator; holds its own copies of the strings. */
struct key_value_pair
{
    IKeyValuePair_HSTRING_HSTRING IKeyValuePair_HSTRING_HSTRING_iface;
    LONG ref;
    HSTRING key;
    HSTRING value;
};

static inline struct key_value_pair *impl_from_IKeyValuePair_HSTRING_HSTRING( IKeyValuePair_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct key_value_pair, IKeyValuePair_HSTRING_HSTRING_iface );
}

static HRESULT WINAPI pair_QueryInterface( IKeyValuePair_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IKeyValuePair_HSTRING_HSTRING ))
    {
        IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI pair_AddRef( IKeyValuePair_HSTRING_HSTRING *iface )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_HSTRING_HSTRING( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI pair_Release( IKeyValuePair_HSTRING_HSTRING *iface )
{
    struct key_value_pair *impl = impl_from_IKeyValuePair_HSTRING_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->key );
        WindowsDeleteString( impl->value );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( pair, IKeyValuePair_HSTRING_HSTRING )

static HRESULT WINAPI pair_get_Key( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *key )
{
    TRACE( "iface %p, key %p.\n", iface, key );
    return WindowsDuplicateString( impl_from_IKeyValuePair_HSTRING_HSTRING( iface )->key, key );
}

static HRESULT WINAPI pair_get_Value( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl_from_IKeyValuePair_HSTRING_HSTRING( iface )->value, value );
}

static const struct IKeyValuePair_HSTRING_HSTRINGVtbl pair_vtbl =
{
    pair_QueryInterface,
    pair_AddRef,
    pair_Release,
    /* IInspectable methods */
    pair_GetIids,
    pair_GetRuntimeClassName,
    pair_GetTrustLevel,
    /* IKeyValuePair<HSTRING, HSTRING> methods */
    pair_get_Key,
    pair_get_Value,
};

static HRESULT pair_create( const struct map_entry *entry, IKeyValuePair_HSTRING_HSTRING **out )
{
    struct key_value_pair *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IKeyValuePair_HSTRING_HSTRING_iface.lpVtbl = &pair_vtbl;
    impl->ref = 1;
    if (FAILED(hr = WindowsDuplicateString( entry->key, &impl->key )) ||
        FAILED(hr = WindowsDuplicateString( entry->value, &impl->value )))
    {
        IKeyValuePair_HSTRING_HSTRING_Release( &impl->IKeyValuePair_HSTRING_HSTRING_iface );
        return hr;
    }
    *out = &impl->IKeyValuePair_HSTRING_HSTRING_iface;
    return S_OK;
}

/* Iterates a map by index; keeps the map alive. */
struct map_iterator
{
    IIterator_IKeyValuePair_HSTRING_HSTRING IIterator_IKeyValuePair_HSTRING_HSTRING_iface;
    LONG ref;
    struct string_map *map;
    UINT32 index;
};

static inline struct map_iterator *impl_from_IIterator_IKeyValuePair_HSTRING_HSTRING( IIterator_IKeyValuePair_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct map_iterator, IIterator_IKeyValuePair_HSTRING_HSTRING_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_IKeyValuePair_HSTRING_HSTRING ))
    {
        IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_IKeyValuePair_HSTRING_HSTRING *iface )
{
    struct map_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_HSTRING( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI iterator_Release( IIterator_IKeyValuePair_HSTRING_HSTRING *iface )
{
    struct map_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IMap_HSTRING_HSTRING_Release( &impl->map->IMap_HSTRING_HSTRING_iface );
        free( impl );
    }
    return ref;
}

DEFINE_IINSPECTABLE_STUBS( iterator, IIterator_IKeyValuePair_HSTRING_HSTRING )

static HRESULT WINAPI iterator_get_Current( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, IKeyValuePair_HSTRING_HSTRING **value )
{
    struct map_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_HSTRING( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (impl->index >= impl->map->size) return E_BOUNDS;
    return pair_create( &impl->map->entries[impl->index], value );
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, boolean *value )
{
    struct map_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_HSTRING( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->index < impl->map->size;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, boolean *value )
{
    struct map_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_HSTRING( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    if (impl->index < impl->map->size) impl->index++;
    *value = impl->index < impl->map->size;
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, UINT32 items_size,
                                        IKeyValuePair_HSTRING_HSTRING **items, UINT32 *count )
{
    struct map_iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_HSTRING( iface );
    HRESULT hr;
    UINT32 i;

    TRACE( "iface %p, items_size %u, items %p, count %p.\n", iface, items_size, items, count );

    for (i = 0; i < items_size && impl->index + i < impl->map->size; i++)
    {
        if (FAILED(hr = pair_create( &impl->map->entries[impl->index + i], &items[i] )))
        {
            while (i) IKeyValuePair_HSTRING_HSTRING_Release( items[--i] );
            return hr;
        }
    }
    impl->index += i;
    *count = i;
    return S_OK;
}

static const struct IIterator_IKeyValuePair_HSTRING_HSTRINGVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator<IKeyValuePair<HSTRING, HSTRING>> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

DEFINE_IINSPECTABLE( map_iterable, IIterable_IKeyValuePair_HSTRING_HSTRING, struct string_map, IMap_HSTRING_HSTRING_iface )

static HRESULT WINAPI map_iterable_First( IIterable_IKeyValuePair_HSTRING_HSTRING *iface,
                                          IIterator_IKeyValuePair_HSTRING_HSTRING **value )
{
    struct string_map *map = impl_from_IIterable_IKeyValuePair_HSTRING_HSTRING( iface );
    struct map_iterator *impl;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IIterator_IKeyValuePair_HSTRING_HSTRING_iface.lpVtbl = &iterator_vtbl;
    impl->ref = 1;
    impl->map = map;
    IMap_HSTRING_HSTRING_AddRef( &map->IMap_HSTRING_HSTRING_iface );
    *value = &impl->IIterator_IKeyValuePair_HSTRING_HSTRING_iface;
    return S_OK;
}

static const struct IIterable_IKeyValuePair_HSTRING_HSTRINGVtbl map_iterable_vtbl =
{
    map_iterable_QueryInterface,
    map_iterable_AddRef,
    map_iterable_Release,
    /* IInspectable methods */
    map_iterable_GetIids,
    map_iterable_GetRuntimeClassName,
    map_iterable_GetTrustLevel,
    /* IIterable<IKeyValuePair<HSTRING, HSTRING>> methods */
    map_iterable_First,
};

HRESULT string_map_create( const struct aad_param *params, UINT32 count, IMap_HSTRING_HSTRING **out )
{
    struct string_map *impl;
    HSTRING key, value;
    boolean replaced;
    HRESULT hr = S_OK;
    UINT32 i;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMap_HSTRING_HSTRING_iface.lpVtbl = &map_vtbl;
    impl->IMapView_HSTRING_HSTRING_iface.lpVtbl = &map_view_vtbl;
    impl->IIterable_IKeyValuePair_HSTRING_HSTRING_iface.lpVtbl = &map_iterable_vtbl;
    impl->ref = 1;

    for (i = 0; SUCCEEDED(hr) && i < count; i++)
    {
        if (FAILED(hr = WindowsCreateString( params[i].name, wcslen( params[i].name ), &key ))) break;
        if (SUCCEEDED(hr = WindowsCreateString( params[i].value, params[i].value ? wcslen( params[i].value ) : 0, &value )))
        {
            hr = IMap_HSTRING_HSTRING_Insert( &impl->IMap_HSTRING_HSTRING_iface, key, value, &replaced );
            WindowsDeleteString( value );
        }
        WindowsDeleteString( key );
    }
    if (FAILED(hr))
    {
        IMap_HSTRING_HSTRING_Release( &impl->IMap_HSTRING_HSTRING_iface );
        return hr;
    }

    *out = &impl->IMap_HSTRING_HSTRING_iface;
    return S_OK;
}

void free_params( struct aad_param *params, UINT32 count )
{
    while (count--)
    {
        free( params[count].name );
        free( params[count].value );
    }
    free( params );
}

/* Copies the entries of one of our maps; WebTokenRequest only hands out our own maps. */
HRESULT string_map_get_params( IMap_HSTRING_HSTRING *map, struct aad_param **params, UINT32 *count )
{
    struct string_map *impl = impl_from_IMap_HSTRING_HSTRING( map );
    UINT32 i;

    *params = NULL;
    *count = 0;
    if (map->lpVtbl != &map_vtbl) return E_INVALIDARG;
    if (!impl->size) return S_OK;
    if (!(*params = calloc( impl->size, sizeof(**params) ))) return E_OUTOFMEMORY;

    for (i = 0; i < impl->size; i++)
    {
        (*params)[i].name = wcsdup( WindowsGetStringRawBuffer( impl->entries[i].key, NULL ) );
        (*params)[i].value = wcsdup( WindowsGetStringRawBuffer( impl->entries[i].value, NULL ) );
        if (!(*params)[i].name || !(*params)[i].value)
        {
            free_params( *params, i + 1 );
            *params = NULL;
            return E_OUTOFMEMORY;
        }
    }
    *count = impl->size;
    return S_OK;
}
