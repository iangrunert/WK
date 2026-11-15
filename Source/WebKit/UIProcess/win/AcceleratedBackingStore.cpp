/*
 * Copyright (C) 2026 Ian Grunert
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. AND ITS CONTRIBUTORS ``AS IS''
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL APPLE INC. OR ITS CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "config.h"
#include "AcceleratedBackingStore.h"

#if USE(ACCELERATED_SURFACE)

#include "AcceleratedBackingStoreMessages.h"
#include "AcceleratedSurfaceMessages.h"
#include "WebPageProxy.h"
#include "WebProcessProxy.h"
#include <WebCore/BitmapInfo.h>
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <wtf/TZoneMallocInlines.h>

namespace WebKit {

WTF_MAKE_TZONE_ALLOCATED_IMPL(AcceleratedBackingStore);

Ref<AcceleratedBackingStore> AcceleratedBackingStore::create(WebPageProxy& webPage, HWND window)
{
    return adoptRef(*new AcceleratedBackingStore(webPage, window));
}

AcceleratedBackingStore::AcceleratedBackingStore(WebPageProxy& webPage, HWND window)
    : m_webPage(webPage)
    , m_window(window)
{
}

AcceleratedBackingStore::~AcceleratedBackingStore()
{
    updateSurfaceID(0);
}

void AcceleratedBackingStore::updateSurfaceID(uint64_t surfaceID)
{
    // Surface IDs are only unique within a web process, so after a process swap
    // the new surface can have the same ID as the previous one.
    RefPtr process = m_webPage && surfaceID ? &m_webPage->legacyMainFrameProcess() : nullptr;
    if (m_surfaceID == surfaceID && m_legacyMainFrameProcess.get() == process.get())
        return;

    if (m_surfaceID) {
        if (m_frameDonePending)
            frameDone();
        waitForPendingCopy();
        m_committedBufferID = std::nullopt;
        m_buffers.clear();
        m_textures.clear();
        if (RefPtr legacyMainFrameProcess = m_legacyMainFrameProcess.get())
            legacyMainFrameProcess->removeMessageReceiver(Messages::AcceleratedBackingStore::messageReceiverName(), m_surfaceID);
        m_legacyMainFrameProcess = nullptr;
    }

    m_surfaceID = surfaceID;
    if (process) {
        m_legacyMainFrameProcess = *process;
        process->addMessageReceiver(Messages::AcceleratedBackingStore::messageReceiverName(), m_surfaceID, *this);
    }
}

void AcceleratedBackingStore::didCreateSHMBuffer(RendererBufferIdentifier id, WebCore::ShareableBitmap::Handle&& handle)
{
    RefPtr bitmap = WebCore::ShareableBitmap::create(WTF::move(handle), WebCore::SharedMemory::Protection::ReadOnly);
    if (!bitmap)
        return;

    m_buffers.set(id, bitmap.releaseNonNull());
}

void AcceleratedBackingStore::didCreateD3DTexture(RendererBufferIdentifier id, Win32Handle&& handle, uint64_t adapterLUID)
{
    if (!handle || !ensureD3DDevice(adapterLUID))
        return;

    Microsoft::WRL::ComPtr<ID3D11Device1> device;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (FAILED(m_device.As(&device)) || FAILED(device->OpenSharedResource1(handle.get(), IID_PPV_ARGS(&texture)))) {
        WTFLogAlways("AcceleratedBackingStore: failed to open the shared D3D11 texture");
        return;
    }

    m_textures.set(id, WTF::move(texture));
}

void AcceleratedBackingStore::didDestroyBuffer(RendererBufferIdentifier id)
{
    m_buffers.remove(id);
    if (m_textures.remove(id))
        waitForPendingCopy();
    if (m_committedBufferID == id)
        m_committedBufferID = std::nullopt;
}

void AcceleratedBackingStore::frame(RendererBufferIdentifier bufferID, Rects&& damageRects)
{
    if (auto texture = m_textures.get(bufferID)) {
        auto previousBufferID = std::exchange(m_committedBufferID, bufferID);
        if (previousBufferID && *previousBufferID != bufferID) {
            // The web process can render into the previous buffer again once it's released,
            // so the GPU must be done copying it to the swap chain.
            waitForPendingCopy();
            releaseBuffer(*previousBufferID);
        }
        present(texture.Get());
        frameDone();
        return;
    }

    if (!m_buffers.contains(bufferID)) {
        frameDone();
        return;
    }

    auto previousBufferID = std::exchange(m_committedBufferID, bufferID);
    if (previousBufferID && *previousBufferID != bufferID)
        releaseBuffer(*previousBufferID);

    // The web process is told the frame is done once it has been painted, which throttles
    // rendering to the rate at which the view is actually updated.
    m_frameDonePending = true;

    if (damageRects.isEmpty())
        ::InvalidateRect(m_window, nullptr, FALSE);
    else {
        float scale = bufferScaleForWindow();
        for (const auto& rect : damageRects) {
            WebCore::FloatRect windowRect = rect;
            windowRect.scale(1 / scale);
            RECT damage = enclosingIntRect(windowRect);
            ::InvalidateRect(m_window, &damage, FALSE);
        }
    }

    // A window that is not visible receives no WM_PAINT, so don't wait for one.
    if (!::IsWindowVisible(m_window) || ::IsIconic(m_window))
        frameDone();
}

bool AcceleratedBackingStore::paint(HDC hdc, const WebCore::IntRect& dirtyRect)
{
    if (m_committedBufferID) {
        if (auto texture = m_textures.get(*m_committedBufferID))
            return present(texture.Get());
    }

    return paintSHMBuffer(hdc, dirtyRect);
}

bool AcceleratedBackingStore::ensureD3DDevice(uint64_t adapterLUID)
{
    if (m_device && m_adapterLUID == adapterLUID)
        return true;

    waitForPendingCopy();
    m_textures.clear();
    m_swapChain = nullptr;
    m_copyQuery = nullptr;
    m_deviceContext = nullptr;
    m_device = nullptr;
    m_adapterLUID = adapterLUID;

    // The textures can only be opened on the adapter they were created on.
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    LUID luid { static_cast<DWORD>(adapterLUID), static_cast<LONG>(adapterLUID >> 32) };
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter)))) {
        WTFLogAlways("AcceleratedBackingStore: failed to find the adapter of the web process");
        return false;
    }

    HRESULT result = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &m_device, nullptr, &m_deviceContext);
    if (FAILED(result)) {
        WTFLogAlways("AcceleratedBackingStore: failed to create D3D11 device: 0x%08lx", result);
        return false;
    }

    D3D11_QUERY_DESC queryDescription { D3D11_QUERY_EVENT, 0 };
    if (FAILED(m_device->CreateQuery(&queryDescription, &m_copyQuery))) {
        m_device = nullptr;
        m_deviceContext = nullptr;
        return false;
    }

    return true;
}

bool AcceleratedBackingStore::ensureSwapChain(const WebCore::IntSize& size)
{
    if (m_swapChain) {
        if (size == m_swapChainSize)
            return true;
        if (SUCCEEDED(m_swapChain->ResizeBuffers(0, size.width(), size.height(), DXGI_FORMAT_UNKNOWN, 0))) {
            m_swapChainSize = size;
            return true;
        }
        m_swapChain = nullptr;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (FAILED(m_device.As(&dxgiDevice)) || FAILED(dxgiDevice->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))))
        return false;

    // The buffers are rendered with the device scale factor and stretched to the window, which
    // uses the intrinsic one.
    DXGI_SWAP_CHAIN_DESC1 description = { };
    description.Width = size.width();
    description.Height = size.height();
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.Scaling = DXGI_SCALING_STRETCH;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    HRESULT result = factory->CreateSwapChainForHwnd(m_device.Get(), m_window, &description, nullptr, nullptr, &m_swapChain);
    if (FAILED(result)) {
        // Flip model swap chains might not be supported for child windows.
        description.BufferCount = 1;
        description.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        result = factory->CreateSwapChainForHwnd(m_device.Get(), m_window, &description, nullptr, nullptr, &m_swapChain);
    }
    if (FAILED(result)) {
        WTFLogAlways("AcceleratedBackingStore: failed to create swap chain: 0x%08lx", result);
        return false;
    }

    factory->MakeWindowAssociation(m_window, DXGI_MWA_NO_WINDOW_CHANGES);
    m_swapChainSize = size;
    return true;
}

bool AcceleratedBackingStore::present(ID3D11Texture2D* texture)
{
    D3D11_TEXTURE2D_DESC description;
    texture->GetDesc(&description);
    if (!ensureSwapChain({ static_cast<int>(description.Width), static_cast<int>(description.Height) }))
        return false;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))))
        return false;

    m_deviceContext->CopyResource(backBuffer.Get(), texture);
    m_deviceContext->End(m_copyQuery.Get());
    m_copyPending = true;
    m_swapChain->Present(1, 0);
    return true;
}

void AcceleratedBackingStore::waitForPendingCopy()
{
    if (!m_copyPending)
        return;

    m_copyPending = false;
    while (m_deviceContext->GetData(m_copyQuery.Get(), nullptr, 0, 0) == S_FALSE)
        ::SwitchToThread();
}

bool AcceleratedBackingStore::paintSHMBuffer(HDC hdc, const WebCore::IntRect& dirtyRect)
{
    RefPtr<WebCore::ShareableBitmap> bitmap;
    if (m_committedBufferID)
        bitmap = m_buffers.get(*m_committedBufferID);

    bool painted = false;
    if (bitmap) {
        WebCore::IntRect bufferRect({ }, bitmap->size());
        auto bitmapInfo = WebCore::BitmapInfo::create(bitmap->size());
        bitmapInfo.bmiHeader.biWidth = bitmap->bytesPerRow() / 4;
        // The buffer rows are stored top to bottom.
        bitmapInfo.bmiHeader.biHeight = -bufferRect.height();

        float scale = bufferScaleForWindow();
        if (scale == 1) {
            auto rect = intersection(dirtyRect, bufferRect);
            if (!rect.isEmpty()) {
                ::SetDIBitsToDevice(hdc, rect.x(), rect.y(), rect.width(), rect.height(),
                    rect.x(), rect.y(), 0, bufferRect.height(), bitmap->span().data(), &bitmapInfo, DIB_RGB_COLORS);
                painted = true;
            }
        } else {
            // Stretch the whole buffer over the window, the paint DC is already clipped to the dirty region.
            auto windowSize = WebCore::roundedIntSize(WebCore::FloatSize(bufferRect.size()) / scale);
            if (dirtyRect.intersects(WebCore::IntRect({ }, windowSize))) {
                int previousMode = ::SetStretchBltMode(hdc, HALFTONE);
                ::SetBrushOrgEx(hdc, 0, 0, nullptr);
                ::StretchDIBits(hdc, 0, 0, windowSize.width(), windowSize.height(),
                    0, 0, bufferRect.width(), bufferRect.height(), bitmap->span().data(), &bitmapInfo, DIB_RGB_COLORS, SRCCOPY);
                ::SetStretchBltMode(hdc, previousMode);
                painted = true;
            }
        }
    }

    if (m_frameDonePending)
        frameDone();

    return painted;
}

float AcceleratedBackingStore::bufferScaleForWindow() const
{
    RefPtr webPage = m_webPage.get();
    if (!webPage || !webPage->intrinsicDeviceScaleFactor())
        return 1;
    return webPage->deviceScaleFactor() / webPage->intrinsicDeviceScaleFactor();
}

void AcceleratedBackingStore::frameDone()
{
    m_frameDonePending = false;
    if (RefPtr legacyMainFrameProcess = m_legacyMainFrameProcess.get())
        legacyMainFrameProcess->send(Messages::AcceleratedSurface::FrameDone(), m_surfaceID);
}

void AcceleratedBackingStore::releaseBuffer(RendererBufferIdentifier id)
{
    if (RefPtr legacyMainFrameProcess = m_legacyMainFrameProcess.get())
        legacyMainFrameProcess->send(Messages::AcceleratedSurface::ReleaseBuffer(id), m_surfaceID);
}

} // namespace WebKit

#endif // USE(ACCELERATED_SURFACE)
