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

#pragma once

#if USE(ACCELERATED_SURFACE)

#include "MessageReceiver.h"
#include "RendererBufferIdentifier.h"
#include <WebCore/IntRect.h>
#include <WebCore/ShareableBitmap.h>
#include <wtf/HashMap.h>
#include <wtf/RefCounted.h>
#include <wtf/TZoneMalloc.h>
#include <wtf/WeakPtr.h>
#include <wtf/win/Win32Handle.h>
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace WebKit {

class WebPageProxy;
class WebProcessProxy;

// Receives the frames rendered by the web process AcceleratedSurface and shows the most recent
// one in the view window. Frames are D3D11 textures presented with a DXGI swap chain, or shared
// memory buffers painted with GDI when the web process can't render with D3D11.
class AcceleratedBackingStore final : public IPC::MessageReceiver, public RefCounted<AcceleratedBackingStore> {
    WTF_MAKE_TZONE_ALLOCATED(AcceleratedBackingStore);
    WTF_MAKE_NONCOPYABLE(AcceleratedBackingStore);
public:
    using Rects = Vector<WebCore::IntRect, 1>;

    static Ref<AcceleratedBackingStore> create(WebPageProxy&, HWND);
    ~AcceleratedBackingStore();

    void ref() const final { RefCounted::ref(); }
    void deref() const final { RefCounted::deref(); }

    void updateSurfaceID(uint64_t);

    // Paints the area of the committed buffer that intersects the given rect, in window coordinates.
    // Returns false if there is nothing to paint.
    bool paint(HDC, const WebCore::IntRect&);

private:
    AcceleratedBackingStore(WebPageProxy&, HWND);

    // The buffers are rendered with the device scale factor, which can differ from the intrinsic
    // device scale factor of the window when a custom one is set, so they might need to be scaled.
    float bufferScaleForWindow() const;

    // IPC::MessageReceiver.
    void didReceiveMessage(IPC::Connection&, IPC::Decoder&) override;

    void didCreateSHMBuffer(RendererBufferIdentifier, WebCore::ShareableBitmapHandle&&);
    void didCreateD3DTexture(RendererBufferIdentifier, Win32Handle&&, uint64_t adapterLUID);
    void didDestroyBuffer(RendererBufferIdentifier);
    void frame(RendererBufferIdentifier, Rects&&);
    void frameDone();
    void releaseBuffer(RendererBufferIdentifier);

    bool paintSHMBuffer(HDC, const WebCore::IntRect&);
    bool ensureD3DDevice(uint64_t adapterLUID);
    bool ensureSwapChain(const WebCore::IntSize&);
    bool present(ID3D11Texture2D*);
    void waitForPendingCopy();

    WeakPtr<WebPageProxy> m_webPage;
    HWND m_window { nullptr };
    uint64_t m_surfaceID { 0 };
    WeakPtr<WebProcessProxy> m_legacyMainFrameProcess;
    HashMap<RendererBufferIdentifier, Ref<WebCore::ShareableBitmap>> m_buffers;
    HashMap<RendererBufferIdentifier, Microsoft::WRL::ComPtr<ID3D11Texture2D>> m_textures;
    std::optional<RendererBufferIdentifier> m_committedBufferID;
    bool m_frameDonePending { false };

    uint64_t m_adapterLUID { 0 };
    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_deviceContext;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
    WebCore::IntSize m_swapChainSize;
    // Signaled when the GPU has finished copying the last presented texture.
    Microsoft::WRL::ComPtr<ID3D11Query> m_copyQuery;
    bool m_copyPending { false };
};

} // namespace WebKit

#endif // USE(ACCELERATED_SURFACE)
