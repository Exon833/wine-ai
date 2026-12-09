/*
 * Copyright 2020 Nikolay Sivov for CodeWeavers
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
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "initguid.h"
#include "objidl.h"
#include "dcomp.h"
#include "wine/wined3d.h"
#include "wine/winedxgi.h"
#include "wine/debug.h"
#include "wine/list.h"

WINE_DEFAULT_DEBUG_CHANNEL(dcomp);

/* shortcut: the visual tree is not composed. Swapchain content is presented straight to the target
 * window by dxgi, so offsets, transforms, clips and the z-order of several swapchains are ignored,
 * and surfaces, transforms, clips, effects and animations cannot be created. Detaching a root or
 * a target does not unbind its swapchains; only SetContent and releasing the visual do. Upgrade when an
 * application needs more than one full-window swapchain per target. No locking: callers are
 * expected to use one device from one thread. */

#define STUB(type, name, ...) \
static HRESULT STDMETHODCALLTYPE name(type *iface, __VA_ARGS__) \
{ \
    FIXME("iface %p stub!\n", iface); \
    return E_NOTIMPL; \
}

struct composition_visual
{
    IDCompositionVisual2 IDCompositionVisual2_iface;
    LONG refcount;
    IUnknown *content;
    struct composition_visual *parent;
    struct list children; /* bottom to top */
    struct list entry;
};

struct composition_device
{
    IDCompositionDevice IDCompositionDevice_iface;
    IDCompositionDesktopDevice IDCompositionDesktopDevice_iface;
    LONG refcount;
    struct list targets;
};

struct composition_target
{
    IDCompositionTarget IDCompositionTarget_iface;
    LONG refcount;
    HWND window;
    struct composition_visual *root;
    struct composition_device *device;
    struct list entry;
};

static void set_content_window(IUnknown *content, HWND window)
{
    IDXGISwapChain1 *swapchain;

    if (FAILED(IUnknown_QueryInterface(content, &IID_IDXGISwapChain1, (void **)&swapchain)))
    {
        FIXME("Unsupported content %p.\n", content);
        return;
    }
    IDXGISwapChain1_SetPrivateData(swapchain, &WINE_DXGI_COMPOSITION_WINDOW, window ? sizeof(window) : 0,
            window ? &window : NULL);
    IDXGISwapChain1_Release(swapchain);
}

/* IDCompositionVisual2 */

static const IDCompositionVisual2Vtbl visual_vtbl;

static struct composition_visual *impl_from_IDCompositionVisual2(IDCompositionVisual2 *iface)
{
    return CONTAINING_RECORD(iface, struct composition_visual, IDCompositionVisual2_iface);
}

static struct composition_visual *unsafe_impl_from_IDCompositionVisual(IDCompositionVisual *iface)
{
    if (!iface || iface->lpVtbl != (const IDCompositionVisualVtbl *)&visual_vtbl)
        return NULL;
    return impl_from_IDCompositionVisual2((IDCompositionVisual2 *)iface);
}

static void visual_bind(struct composition_visual *visual, HWND window)
{
    struct composition_visual *child;

    if (visual->content)
        set_content_window(visual->content, window);
    LIST_FOR_EACH_ENTRY(child, &visual->children, struct composition_visual, entry)
        visual_bind(child, window);
}

static HRESULT STDMETHODCALLTYPE visual_QueryInterface(IDCompositionVisual2 *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IDCompositionVisual2) || IsEqualGUID(iid, &IID_IDCompositionVisual)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        IDCompositionVisual2_AddRef(*out = iface);
        return S_OK;
    }

    WARN("%s not implemented.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE visual_AddRef(IDCompositionVisual2 *iface)
{
    struct composition_visual *visual = impl_from_IDCompositionVisual2(iface);
    ULONG refcount = InterlockedIncrement(&visual->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);
    return refcount;
}

static ULONG STDMETHODCALLTYPE visual_Release(IDCompositionVisual2 *iface)
{
    struct composition_visual *visual = impl_from_IDCompositionVisual2(iface);
    ULONG refcount = InterlockedDecrement(&visual->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        IDCompositionVisual2_RemoveAllVisuals(iface);
        IDCompositionVisual2_SetContent(iface, NULL);
        free(visual);
    }
    return refcount;
}

STUB(IDCompositionVisual2, visual_SetOffsetXAnimation, IDCompositionAnimation *animation)
STUB(IDCompositionVisual2, visual_SetOffsetYAnimation, IDCompositionAnimation *animation)

static HRESULT STDMETHODCALLTYPE visual_SetOffsetX(IDCompositionVisual2 *iface, float offset_x)
{
    TRACE("iface %p, offset_x %.8e, ignored.\n", iface, offset_x);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetOffsetY(IDCompositionVisual2 *iface, float offset_y)
{
    TRACE("iface %p, offset_y %.8e, ignored.\n", iface, offset_y);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetTransformObject(IDCompositionVisual2 *iface,
        IDCompositionTransform *transform)
{
    TRACE("iface %p, transform %p, ignored.\n", iface, transform);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetTransform(IDCompositionVisual2 *iface, const D2D_MATRIX_3X2_F *matrix)
{
    TRACE("iface %p, matrix %p, ignored.\n", iface, matrix);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetTransformParent(IDCompositionVisual2 *iface, IDCompositionVisual *visual)
{
    TRACE("iface %p, visual %p, ignored.\n", iface, visual);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetEffect(IDCompositionVisual2 *iface, IDCompositionEffect *effect)
{
    TRACE("iface %p, effect %p, ignored.\n", iface, effect);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetBitmapInterpolationMode(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_BITMAP_INTERPOLATION_MODE mode)
{
    TRACE("iface %p, mode %#x, ignored.\n", iface, mode);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetBorderMode(IDCompositionVisual2 *iface, enum DCOMPOSITION_BORDER_MODE mode)
{
    TRACE("iface %p, mode %#x, ignored.\n", iface, mode);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetClipObject(IDCompositionVisual2 *iface, IDCompositionClip *clip)
{
    TRACE("iface %p, clip %p, ignored.\n", iface, clip);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetClip(IDCompositionVisual2 *iface, const D2D_RECT_F *rect)
{
    TRACE("iface %p, rect %p, ignored.\n", iface, rect);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetContent(IDCompositionVisual2 *iface, IUnknown *content)
{
    struct composition_visual *visual = impl_from_IDCompositionVisual2(iface);

    TRACE("iface %p, content %p.\n", iface, content);

    if (content)
        IUnknown_AddRef(content);
    if (visual->content)
    {
        set_content_window(visual->content, NULL);
        IUnknown_Release(visual->content);
    }
    visual->content = content;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_AddVisual(IDCompositionVisual2 *iface, IDCompositionVisual *child_iface,
        BOOL insert_above, IDCompositionVisual *reference_iface)
{
    struct composition_visual *visual = impl_from_IDCompositionVisual2(iface);
    struct composition_visual *child = unsafe_impl_from_IDCompositionVisual(child_iface);
    struct composition_visual *reference = unsafe_impl_from_IDCompositionVisual(reference_iface), *ancestor;

    TRACE("iface %p, child %p, insert_above %d, reference %p.\n", iface, child_iface, insert_above, reference_iface);

    if (!child || child->parent || (reference_iface && (!reference || reference->parent != visual)))
        return E_INVALIDARG;
    for (ancestor = visual; ancestor; ancestor = ancestor->parent)
    {
        if (ancestor == child)
            return E_INVALIDARG;
    }

    /* Without a reference, "above" means below all siblings and "below" means above them. */
    if (!reference)
        insert_above ? list_add_head(&visual->children, &child->entry) : list_add_tail(&visual->children, &child->entry);
    else
        insert_above ? list_add_after(&reference->entry, &child->entry) : list_add_before(&reference->entry, &child->entry);
    IDCompositionVisual2_AddRef(&child->IDCompositionVisual2_iface);
    child->parent = visual;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_RemoveVisual(IDCompositionVisual2 *iface, IDCompositionVisual *child_iface)
{
    struct composition_visual *visual = impl_from_IDCompositionVisual2(iface);
    struct composition_visual *child = unsafe_impl_from_IDCompositionVisual(child_iface);

    TRACE("iface %p, child %p.\n", iface, child_iface);

    if (!child || child->parent != visual)
        return E_INVALIDARG;
    list_remove(&child->entry);
    child->parent = NULL;
    IDCompositionVisual2_Release(&child->IDCompositionVisual2_iface);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_RemoveAllVisuals(IDCompositionVisual2 *iface)
{
    struct composition_visual *visual = impl_from_IDCompositionVisual2(iface), *child, *next;

    TRACE("iface %p.\n", iface);

    LIST_FOR_EACH_ENTRY_SAFE(child, next, &visual->children, struct composition_visual, entry)
        IDCompositionVisual2_RemoveVisual(iface, (IDCompositionVisual *)&child->IDCompositionVisual2_iface);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetCompositeMode(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_COMPOSITE_MODE mode)
{
    TRACE("iface %p, mode %#x, ignored.\n", iface, mode);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetOpacityMode(IDCompositionVisual2 *iface, enum DCOMPOSITION_OPACITY_MODE mode)
{
    TRACE("iface %p, mode %#x, ignored.\n", iface, mode);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE visual_SetBackFaceVisibility(IDCompositionVisual2 *iface,
        enum DCOMPOSITION_BACKFACE_VISIBILITY visibility)
{
    TRACE("iface %p, visibility %#x, ignored.\n", iface, visibility);
    return S_OK;
}

static const IDCompositionVisual2Vtbl visual_vtbl =
{
    visual_QueryInterface,
    visual_AddRef,
    visual_Release,
    visual_SetOffsetXAnimation,
    visual_SetOffsetX,
    visual_SetOffsetYAnimation,
    visual_SetOffsetY,
    visual_SetTransformObject,
    visual_SetTransform,
    visual_SetTransformParent,
    visual_SetEffect,
    visual_SetBitmapInterpolationMode,
    visual_SetBorderMode,
    visual_SetClipObject,
    visual_SetClip,
    visual_SetContent,
    visual_AddVisual,
    visual_RemoveVisual,
    visual_RemoveAllVisuals,
    visual_SetCompositeMode,
    visual_SetOpacityMode,
    visual_SetBackFaceVisibility,
};

static HRESULT create_visual(IDCompositionVisual2 **out)
{
    struct composition_visual *visual;

    if (!out)
        return E_INVALIDARG;
    if (!(visual = calloc(1, sizeof(*visual))))
        return E_OUTOFMEMORY;
    visual->IDCompositionVisual2_iface.lpVtbl = &visual_vtbl;
    visual->refcount = 1;
    list_init(&visual->children);
    *out = &visual->IDCompositionVisual2_iface;
    TRACE("Created visual %p.\n", visual);
    return S_OK;
}

/* IDCompositionTarget */

static struct composition_target *impl_from_IDCompositionTarget(IDCompositionTarget *iface)
{
    return CONTAINING_RECORD(iface, struct composition_target, IDCompositionTarget_iface);
}

static HRESULT STDMETHODCALLTYPE target_QueryInterface(IDCompositionTarget *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IDCompositionTarget) || IsEqualGUID(iid, &IID_IUnknown))
    {
        IDCompositionTarget_AddRef(*out = iface);
        return S_OK;
    }

    WARN("%s not implemented.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE target_AddRef(IDCompositionTarget *iface)
{
    struct composition_target *target = impl_from_IDCompositionTarget(iface);
    ULONG refcount = InterlockedIncrement(&target->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);
    return refcount;
}

static ULONG STDMETHODCALLTYPE target_Release(IDCompositionTarget *iface)
{
    struct composition_target *target = impl_from_IDCompositionTarget(iface);
    ULONG refcount = InterlockedDecrement(&target->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        list_remove(&target->entry);
        if (target->root)
            IDCompositionVisual2_Release(&target->root->IDCompositionVisual2_iface);
        IDCompositionDevice_Release(&target->device->IDCompositionDevice_iface);
        free(target);
    }
    return refcount;
}

static HRESULT STDMETHODCALLTYPE target_SetRoot(IDCompositionTarget *iface, IDCompositionVisual *visual)
{
    struct composition_target *target = impl_from_IDCompositionTarget(iface);
    struct composition_visual *root = unsafe_impl_from_IDCompositionVisual(visual);

    TRACE("iface %p, visual %p.\n", iface, visual);

    if (visual && !root)
        return E_INVALIDARG;
    if (root)
        IDCompositionVisual2_AddRef(&root->IDCompositionVisual2_iface);
    if (target->root)
        IDCompositionVisual2_Release(&target->root->IDCompositionVisual2_iface);
    target->root = root;
    return S_OK;
}

static const IDCompositionTargetVtbl target_vtbl =
{
    target_QueryInterface,
    target_AddRef,
    target_Release,
    target_SetRoot,
};

/* IDCompositionDesktopDevice */

static struct composition_device *impl_from_IDCompositionDesktopDevice(IDCompositionDesktopDevice *iface)
{
    return CONTAINING_RECORD(iface, struct composition_device, IDCompositionDesktopDevice_iface);
}

static HRESULT STDMETHODCALLTYPE desktop_device_QueryInterface(IDCompositionDesktopDevice *iface,
        REFIID iid, void **out)
{
    struct composition_device *device = impl_from_IDCompositionDesktopDevice(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IDCompositionDesktopDevice) || IsEqualGUID(iid, &IID_IDCompositionDevice2))
        *out = &device->IDCompositionDesktopDevice_iface;
    else if (IsEqualGUID(iid, &IID_IDCompositionDevice) || IsEqualGUID(iid, &IID_IUnknown))
        *out = &device->IDCompositionDevice_iface;
    else
    {
        WARN("%s not implemented.\n", debugstr_guid(iid));
        *out = NULL;
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG STDMETHODCALLTYPE desktop_device_AddRef(IDCompositionDesktopDevice *iface)
{
    struct composition_device *device = impl_from_IDCompositionDesktopDevice(iface);
    ULONG refcount = InterlockedIncrement(&device->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);
    return refcount;
}

static ULONG STDMETHODCALLTYPE desktop_device_Release(IDCompositionDesktopDevice *iface)
{
    struct composition_device *device = impl_from_IDCompositionDesktopDevice(iface);
    ULONG refcount = InterlockedDecrement(&device->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
        free(device);
    return refcount;
}

static HRESULT STDMETHODCALLTYPE desktop_device_Commit(IDCompositionDesktopDevice *iface)
{
    struct composition_device *device = impl_from_IDCompositionDesktopDevice(iface);
    struct composition_target *target;

    TRACE("iface %p.\n", iface);

    LIST_FOR_EACH_ENTRY(target, &device->targets, struct composition_target, entry)
    {
        if (target->root)
            visual_bind(target->root, target->window);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE desktop_device_WaitForCommitCompletion(IDCompositionDesktopDevice *iface)
{
    TRACE("iface %p.\n", iface);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE desktop_device_GetFrameStatistics(IDCompositionDesktopDevice *iface,
        DCOMPOSITION_FRAME_STATISTICS *stats)
{
    TRACE("iface %p, stats %p.\n", iface, stats);

    if (!stats)
        return E_INVALIDARG;
    memset(stats, 0, sizeof(*stats));
    QueryPerformanceCounter(&stats->currentTime);
    QueryPerformanceFrequency(&stats->timeFrequency);
    stats->lastFrameTime = stats->currentTime;
    /* shortcut: assumes a 60 Hz display, query the monitor when timing matters. */
    stats->currentCompositionRate.Numerator = 60;
    stats->currentCompositionRate.Denominator = 1;
    stats->nextEstimatedFrameTime.QuadPart = stats->currentTime.QuadPart + stats->timeFrequency.QuadPart / 60;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE desktop_device_CreateVisual(IDCompositionDesktopDevice *iface,
        IDCompositionVisual2 **visual)
{
    TRACE("iface %p, visual %p.\n", iface, visual);
    return create_visual(visual);
}

STUB(IDCompositionDesktopDevice, desktop_device_CreateSurfaceFactory, IUnknown *rendering_device,
        IDCompositionSurfaceFactory **factory)
STUB(IDCompositionDesktopDevice, desktop_device_CreateSurface, UINT width, UINT height, DXGI_FORMAT format,
        DXGI_ALPHA_MODE alpha_mode, IDCompositionSurface **surface)
STUB(IDCompositionDesktopDevice, desktop_device_CreateVirtualSurface, UINT width, UINT height, DXGI_FORMAT format,
        DXGI_ALPHA_MODE alpha_mode, IDCompositionVirtualSurface **surface)
STUB(IDCompositionDesktopDevice, desktop_device_CreateTranslateTransform, IDCompositionTranslateTransform **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateScaleTransform, IDCompositionScaleTransform **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateRotateTransform, IDCompositionRotateTransform **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateSkewTransform, IDCompositionSkewTransform **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateMatrixTransform, IDCompositionMatrixTransform **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateTransformGroup, IDCompositionTransform **transforms,
        UINT count, IDCompositionTransform **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateTranslateTransform3D, IDCompositionTranslateTransform3D **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateScaleTransform3D, IDCompositionScaleTransform3D **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateRotateTransform3D, IDCompositionRotateTransform3D **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateMatrixTransform3D, IDCompositionMatrixTransform3D **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateTransform3DGroup, IDCompositionTransform3D **transforms,
        UINT count, IDCompositionTransform3D **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateEffectGroup, IDCompositionEffectGroup **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateRectangleClip, IDCompositionRectangleClip **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateAnimation, IDCompositionAnimation **out)
STUB(IDCompositionDesktopDevice, desktop_device_CreateSurfaceFromHandle, HANDLE handle, IUnknown **surface)
STUB(IDCompositionDesktopDevice, desktop_device_CreateSurfaceFromHwnd, HWND window, IUnknown **surface)

static HRESULT STDMETHODCALLTYPE desktop_device_CreateTargetForHwnd(IDCompositionDesktopDevice *iface,
        HWND window, BOOL topmost, IDCompositionTarget **out)
{
    struct composition_device *device = impl_from_IDCompositionDesktopDevice(iface);
    struct composition_target *target;

    TRACE("iface %p, window %p, topmost %d, out %p.\n", iface, window, topmost, out);

    if (!out)
        return E_INVALIDARG;
    *out = NULL;
    if (!IsWindow(window))
        return E_INVALIDARG;
    if (!(target = calloc(1, sizeof(*target))))
        return E_OUTOFMEMORY;
    target->IDCompositionTarget_iface.lpVtbl = &target_vtbl;
    target->refcount = 1;
    target->window = window;
    IDCompositionDevice_AddRef(&(target->device = device)->IDCompositionDevice_iface);
    list_add_tail(&device->targets, &target->entry);
    *out = &target->IDCompositionTarget_iface;
    TRACE("Created target %p.\n", target);
    return S_OK;
}

static const IDCompositionDesktopDeviceVtbl desktop_device_vtbl =
{
    desktop_device_QueryInterface,
    desktop_device_AddRef,
    desktop_device_Release,
    desktop_device_Commit,
    desktop_device_WaitForCommitCompletion,
    desktop_device_GetFrameStatistics,
    desktop_device_CreateVisual,
    desktop_device_CreateSurfaceFactory,
    desktop_device_CreateSurface,
    desktop_device_CreateVirtualSurface,
    desktop_device_CreateTranslateTransform,
    desktop_device_CreateScaleTransform,
    desktop_device_CreateRotateTransform,
    desktop_device_CreateSkewTransform,
    desktop_device_CreateMatrixTransform,
    desktop_device_CreateTransformGroup,
    desktop_device_CreateTranslateTransform3D,
    desktop_device_CreateScaleTransform3D,
    desktop_device_CreateRotateTransform3D,
    desktop_device_CreateMatrixTransform3D,
    desktop_device_CreateTransform3DGroup,
    desktop_device_CreateEffectGroup,
    desktop_device_CreateRectangleClip,
    desktop_device_CreateAnimation,
    desktop_device_CreateTargetForHwnd,
    desktop_device_CreateSurfaceFromHandle,
    desktop_device_CreateSurfaceFromHwnd,
};

/* IDCompositionDevice, forwarded to the desktop device. */

static IDCompositionDesktopDevice *desktop_from_IDCompositionDevice(IDCompositionDevice *iface)
{
    return &CONTAINING_RECORD(iface, struct composition_device, IDCompositionDevice_iface)->IDCompositionDesktopDevice_iface;
}

static HRESULT STDMETHODCALLTYPE device_QueryInterface(IDCompositionDevice *iface, REFIID iid, void **out)
{
    return desktop_device_QueryInterface(desktop_from_IDCompositionDevice(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE device_AddRef(IDCompositionDevice *iface)
{
    return desktop_device_AddRef(desktop_from_IDCompositionDevice(iface));
}

static ULONG STDMETHODCALLTYPE device_Release(IDCompositionDevice *iface)
{
    return desktop_device_Release(desktop_from_IDCompositionDevice(iface));
}

static HRESULT STDMETHODCALLTYPE device_Commit(IDCompositionDevice *iface)
{
    return desktop_device_Commit(desktop_from_IDCompositionDevice(iface));
}

static HRESULT STDMETHODCALLTYPE device_WaitForCommitCompletion(IDCompositionDevice *iface)
{
    return desktop_device_WaitForCommitCompletion(desktop_from_IDCompositionDevice(iface));
}

static HRESULT STDMETHODCALLTYPE device_GetFrameStatistics(IDCompositionDevice *iface,
        DCOMPOSITION_FRAME_STATISTICS *stats)
{
    return desktop_device_GetFrameStatistics(desktop_from_IDCompositionDevice(iface), stats);
}

static HRESULT STDMETHODCALLTYPE device_CreateTargetForHwnd(IDCompositionDevice *iface,
        HWND window, BOOL topmost, IDCompositionTarget **target)
{
    return desktop_device_CreateTargetForHwnd(desktop_from_IDCompositionDevice(iface), window, topmost, target);
}

static HRESULT STDMETHODCALLTYPE device_CreateVisual(IDCompositionDevice *iface, IDCompositionVisual **visual)
{
    TRACE("iface %p, visual %p.\n", iface, visual);
    return create_visual((IDCompositionVisual2 **)visual);
}

STUB(IDCompositionDevice, device_CreateSurface, UINT width, UINT height, DXGI_FORMAT format,
        DXGI_ALPHA_MODE alpha_mode, IDCompositionSurface **surface)
STUB(IDCompositionDevice, device_CreateVirtualSurface, UINT width, UINT height, DXGI_FORMAT format,
        DXGI_ALPHA_MODE alpha_mode, IDCompositionVirtualSurface **surface)
STUB(IDCompositionDevice, device_CreateSurfaceFromHandle, HANDLE handle, IUnknown **surface)
STUB(IDCompositionDevice, device_CreateSurfaceFromHwnd, HWND window, IUnknown **surface)
STUB(IDCompositionDevice, device_CreateTranslateTransform, IDCompositionTranslateTransform **out)
STUB(IDCompositionDevice, device_CreateScaleTransform, IDCompositionScaleTransform **out)
STUB(IDCompositionDevice, device_CreateRotateTransform, IDCompositionRotateTransform **out)
STUB(IDCompositionDevice, device_CreateSkewTransform, IDCompositionSkewTransform **out)
STUB(IDCompositionDevice, device_CreateMatrixTransform, IDCompositionMatrixTransform **out)
STUB(IDCompositionDevice, device_CreateTransformGroup, IDCompositionTransform **transforms,
        UINT count, IDCompositionTransform **out)
STUB(IDCompositionDevice, device_CreateTranslateTransform3D, IDCompositionTranslateTransform3D **out)
STUB(IDCompositionDevice, device_CreateScaleTransform3D, IDCompositionScaleTransform3D **out)
STUB(IDCompositionDevice, device_CreateRotateTransform3D, IDCompositionRotateTransform3D **out)
STUB(IDCompositionDevice, device_CreateMatrixTransform3D, IDCompositionMatrixTransform3D **out)
STUB(IDCompositionDevice, device_CreateTransform3DGroup, IDCompositionTransform3D **transforms,
        UINT count, IDCompositionTransform3D **out)
STUB(IDCompositionDevice, device_CreateEffectGroup, IDCompositionEffectGroup **out)
STUB(IDCompositionDevice, device_CreateRectangleClip, IDCompositionRectangleClip **out)
STUB(IDCompositionDevice, device_CreateAnimation, IDCompositionAnimation **out)

static HRESULT STDMETHODCALLTYPE device_CheckDeviceState(IDCompositionDevice *iface, BOOL *valid)
{
    TRACE("iface %p, valid %p.\n", iface, valid);

    if (!valid)
        return E_INVALIDARG;
    *valid = TRUE;
    return S_OK;
}

static const IDCompositionDeviceVtbl device_vtbl =
{
    device_QueryInterface,
    device_AddRef,
    device_Release,
    device_Commit,
    device_WaitForCommitCompletion,
    device_GetFrameStatistics,
    device_CreateTargetForHwnd,
    device_CreateVisual,
    device_CreateSurface,
    device_CreateVirtualSurface,
    device_CreateSurfaceFromHandle,
    device_CreateSurfaceFromHwnd,
    device_CreateTranslateTransform,
    device_CreateScaleTransform,
    device_CreateRotateTransform,
    device_CreateSkewTransform,
    device_CreateMatrixTransform,
    device_CreateTransformGroup,
    device_CreateTranslateTransform3D,
    device_CreateScaleTransform3D,
    device_CreateRotateTransform3D,
    device_CreateMatrixTransform3D,
    device_CreateTransform3DGroup,
    device_CreateEffectGroup,
    device_CreateRectangleClip,
    device_CreateAnimation,
    device_CheckDeviceState,
};

static HRESULT create_device(REFIID iid, void **out)
{
    struct composition_device *device;
    HRESULT hr;

    if (!out)
        return E_INVALIDARG;
    *out = NULL;
    if (!(device = calloc(1, sizeof(*device))))
        return E_OUTOFMEMORY;
    device->IDCompositionDevice_iface.lpVtbl = &device_vtbl;
    device->IDCompositionDesktopDevice_iface.lpVtbl = &desktop_device_vtbl;
    device->refcount = 1;
    list_init(&device->targets);

    hr = IDCompositionDevice_QueryInterface(&device->IDCompositionDevice_iface, iid, out);
    IDCompositionDevice_Release(&device->IDCompositionDevice_iface);
    TRACE("Created device %p, hr %#lx.\n", device, hr);
    return hr;
}

/* The rendering device is only needed for surfaces, which are not implemented. */

HRESULT WINAPI DCompositionCreateDevice(IDXGIDevice *dxgi_device, REFIID iid, void **device)
{
    TRACE("%p, %s, %p.\n", dxgi_device, debugstr_guid(iid), device);

    return create_device(iid, device);
}

HRESULT WINAPI DCompositionCreateDevice2(IUnknown *rendering_device, REFIID iid, void **device)
{
    TRACE("%p, %s, %p.\n", rendering_device, debugstr_guid(iid), device);

    return create_device(iid, device);
}

HRESULT WINAPI DCompositionCreateDevice3(IUnknown *rendering_device, REFIID iid, void **device)
{
    TRACE("%p, %s, %p.\n", rendering_device, debugstr_guid(iid), device);

    return create_device(iid, device);
}
