/*
 * DirectComposition tests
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
#include "d3d11.h"
#include "dxgi1_2.h"
#include "dcomp.h"
#include "wine/test.h"

static HRESULT (WINAPI *pDCompositionCreateDevice2)(IUnknown *rendering_device, REFIID iid, void **device);

static HWND create_window(void)
{
    return CreateWindowA("static", "dcomp test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
            0, 0, 320, 240, NULL, NULL, NULL, NULL);
}

static void test_device(void)
{
    IDCompositionDesktopDevice *desktop_device;
    IDCompositionDevice2 *device2;
    IDCompositionDevice *device;
    BOOL valid = FALSE;
    HRESULT hr;

    hr = DCompositionCreateDevice(NULL, &IID_IDCompositionDevice, (void **)&device);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionDevice_CheckDeviceState(device, &valid);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(valid, "Device is not valid.\n");
    hr = IDCompositionDevice_Commit(device);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionDevice_WaitForCommitCompletion(device);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IDCompositionDevice_Release(device);

    if (!pDCompositionCreateDevice2)
    {
        win_skip("DCompositionCreateDevice2() is not available.\n");
        return;
    }
    hr = pDCompositionCreateDevice2(NULL, &IID_IDCompositionDesktopDevice, (void **)&desktop_device);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionDesktopDevice_QueryInterface(desktop_device, &IID_IDCompositionDevice2, (void **)&device2);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionDevice2_Commit(device2);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IDCompositionDevice2_Release(device2);
    IDCompositionDesktopDevice_Release(desktop_device);
}

static void test_visual_tree(void)
{
    IDCompositionVisual *root, *child;
    IDCompositionDevice *device;
    IDCompositionTarget *target;
    HWND window;
    HRESULT hr;

    window = create_window();
    hr = DCompositionCreateDevice(NULL, &IID_IDCompositionDevice, (void **)&device);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    hr = IDCompositionDevice_CreateVisual(device, &root);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(device, &child);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    hr = IDCompositionVisual_AddVisual(root, child, FALSE, NULL);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionVisual_RemoveVisual(root, child);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionVisual_RemoveVisual(root, child);
    ok(FAILED(hr), "Got hr %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(root, child, TRUE, NULL);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionVisual_AddVisual(child, root, TRUE, NULL);
    ok(FAILED(hr), "Got hr %#lx.\n", hr);
    hr = IDCompositionVisual_SetOffsetX(child, 10.0f);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionVisual_SetOffsetY(child, 20.0f);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    hr = IDCompositionDevice_CreateTargetForHwnd(device, window, TRUE, &target);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionTarget_SetRoot(target, root);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionDevice_Commit(device);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionTarget_SetRoot(target, NULL);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    IDCompositionTarget_Release(target);
    IDCompositionVisual_Release(child);
    IDCompositionVisual_Release(root);
    IDCompositionDevice_Release(device);
    DestroyWindow(window);
}

static void test_composition_swapchain(void)
{
    static const float red[] = {1.0f, 0.0f, 0.0f, 1.0f};
    DXGI_SWAP_CHAIN_DESC1 desc =
    {
        .Width = 64, .Height = 64, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc.Count = 1,
        .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .Scaling = DXGI_SCALING_STRETCH,
        .SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, .AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED,
    };
    ID3D11DeviceContext *context;
    ID3D11RenderTargetView *rtv;
    IDCompositionDevice *device;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    IDXGISwapChain1 *swapchain;
    IDXGIDevice *dxgi_device;
    ID3D11Texture2D *buffer;
    IDXGIFactory2 *factory;
    ID3D11Device *d3d11;
    IDXGIAdapter *adapter;
    HWND window;
    HRESULT hr;

    if (FAILED(hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            NULL, 0, D3D11_SDK_VERSION, &d3d11, NULL, &context)))
    {
        skip("Failed to create a D3D11 device, hr %#lx.\n", hr);
        return;
    }
    ID3D11Device_QueryInterface(d3d11, &IID_IDXGIDevice, (void **)&dxgi_device);
    IDXGIDevice_GetAdapter(dxgi_device, &adapter);
    hr = IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory);
    IDXGIAdapter_Release(adapter);
    if (FAILED(hr))
    {
        win_skip("IDXGIFactory2 is not available.\n");
        goto done;
    }

    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)d3d11, &desc, NULL, &swapchain);
    ok(hr == DXGI_ERROR_INVALID_CALL, "Got hr %#lx.\n", hr);
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.Width = 0;
    hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)d3d11, &desc, NULL, &swapchain);
    ok(hr == DXGI_ERROR_INVALID_CALL, "Got hr %#lx.\n", hr);
    desc.Width = 64;
    hr = IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)d3d11, &desc, NULL, &swapchain);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IDXGIFactory2_Release(factory);

    window = create_window();
    hr = DCompositionCreateDevice(dxgi_device, &IID_IDCompositionDevice, (void **)&device);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateTargetForHwnd(device, window, TRUE, &target);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionDevice_CreateVisual(device, &visual);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionVisual_SetContent(visual, (IUnknown *)swapchain);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionTarget_SetRoot(target, visual);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDCompositionDevice_Commit(device);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    hr = IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = ID3D11Device_CreateRenderTargetView(d3d11, (ID3D11Resource *)buffer, NULL, &rtv);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ID3D11DeviceContext_ClearRenderTargetView(context, rtv, red);
    hr = IDXGISwapChain1_Present(swapchain, 0, 0);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ID3D11RenderTargetView_Release(rtv);
    ID3D11Texture2D_Release(buffer);

    hr = IDCompositionVisual_SetContent(visual, NULL);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IDXGISwapChain1_Present(swapchain, 0, 0);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    IDCompositionVisual_Release(visual);
    IDCompositionTarget_Release(target);
    IDCompositionDevice_Release(device);
    IDXGISwapChain1_Release(swapchain);
    DestroyWindow(window);
done:
    IDXGIDevice_Release(dxgi_device);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(d3d11);
}

START_TEST(dcomp)
{
    pDCompositionCreateDevice2 = (void *)GetProcAddress(GetModuleHandleA("dcomp.dll"), "DCompositionCreateDevice2");

    test_device();
    test_visual_tree();
    test_composition_swapchain();
}
