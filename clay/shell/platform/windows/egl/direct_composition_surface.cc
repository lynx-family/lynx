// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/platform/windows/egl/direct_composition_surface.h"

#include <dxgi1_5.h>

#include <utility>

#include "base/include/fml/message_loop.h"
#include "clay/gfx/geometry/rect.h"
#include "clay/shell/platform/windows/egl/egl.h"

namespace {

RECT ToRECT(const clay::Rect& rect) {
  RECT r;
  r.left = rect.x();
  r.right = rect.MaxX();
  r.top = rect.y();
  r.bottom = rect.MaxY();
  return r;
}

clay::Rect NormalizeDamageRect(const std::optional<clay::Rect>& region,
                               const clay::Rect& full_rect,
                               bool force_full_damage) {
  if (force_full_damage || !region.has_value()) {
    return full_rect;
  }
  clay::Rect damage_rect = *region;
  damage_rect.Intersect(full_rect);
  return damage_rect;
}

}  // namespace

namespace clay {
namespace egl {

DirectCompositionSurface::DirectCompositionSurface(
    EGLDisplay display, EGLContext context, EGLConfig config,
    EGLNativeWindowType window,
    Microsoft::WRL::ComPtr<IDCompositionDevice2> device, int width, int height,
    bool enable_display_p3, std::shared_ptr<ChildWindowWin> platform_child)
    : WindowSurface(display, context, config, window, width, height),
      enable_display_p3_(enable_display_p3),
      dcomp_device_(device),
      platform_owns_child_(platform_child != nullptr),
      child_window_(std::move(platform_child)) {
  // DirectComposition renders into DXGI swap-chain backbuffers wrapped as
  // temporary EGL pbuffers. EGL_BUFFER_AGE_EXT on those pbuffers does not
  // describe the DXGI backbuffer age, so use Surface's manual buffer history.
  supports_buffer_age_ = false;
  d3d11_device_ = QueryD3D11DeviceObjectFromANGLE(display);
}

DirectCompositionSurface::~DirectCompositionSurface() { Destroy(); }

bool DirectCompositionSurface::Initialize() {
  if (display_ == EGL_NO_DISPLAY) {
    FML_LOG(ERROR) << "Trying to create surface with invalid display.";
    return false;
  }

  if (!child_window_) {
    child_window_ =
        std::make_shared<ChildWindowWin>(window_, enable_display_p3_);
  }

  if (!child_window_->window()) {
    FML_LOG(ERROR) << "Trying to Initial child window failed.";
    return false;
  }

  if (!dcomp_device_) {
    FML_LOG(ERROR) << "DirectComposition device is null.";
    return false;
  }
  if (!d3d11_device_) {
    FML_LOG(ERROR) << "D3D11 device queried from ANGLE is null.";
    return false;
  }

  if (enable_display_p3_ && !p3_presenter_.Initialize(d3d11_device_.Get())) {
    FML_LOG(WARNING) << "Display P3 presenter initialization failed.";
    return false;
  }

  HRESULT hr;
  Microsoft::WRL::ComPtr<IDCompositionDesktopDevice> desktop_device;
  hr = dcomp_device_.As(&desktop_device);
  if (FAILED(hr) || !desktop_device) {
    FML_LOG(ERROR) << "Query IDCompositionDesktopDevice failed with error 0x"
                   << std::hex << hr;
    return false;
  }

  hr = desktop_device->CreateTargetForHwnd(
      static_cast<HWND>(child_window_->window()), TRUE, &dcomp_target_);
  if (FAILED(hr)) {
    FML_LOG(ERROR) << "CreateTargetForHwnd failed with error 0x" << std::hex
                   << hr;
    return false;
  }
  hr = dcomp_device_->CreateVisual(&dcomp_root_visual_);
  if (FAILED(hr) || !dcomp_root_visual_) {
    FML_LOG(ERROR) << "CreateVisual failed with error 0x" << std::hex << hr;
    return false;
  }
  hr = dcomp_target_->SetRoot(dcomp_root_visual_.Get());
  if (FAILED(hr)) {
    FML_LOG(ERROR) << "SetRoot failed with error 0x" << std::hex << hr;
    return false;
  }
  // A visual inherits the interpolation mode of the parent visual by default.
  // If no visuals set the interpolation mode, the default for the entire visual
  // tree is nearest neighbor interpolation.
  // Set the interpolation mode to Linear to get a better upscaling quality.
  dcomp_root_visual_->SetBitmapInterpolationMode(
      DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
  EGLint pbuffer_attribs[] = {
      EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE,
  };

  default_surface_ =
      eglCreatePbufferSurface(display_, config_, pbuffer_attribs);
  if (default_surface_ == EGL_NO_SURFACE) {
    WINDOWS_LOG_EGL_ERROR;
    return false;
  }

  // Validate the real swap chain, working texture and ANGLE import before
  // exposing a P3 surface. A failure here lets Manager create an sRGB surface.
  if (enable_display_p3_ && width() > 0 && height() > 0) {
    if (!SetDrawRectangle(clay::Rect(size_))) {
      return false;
    }
    // Initialization runs before the render context is bound on the raster
    // thread; do not make that context current here.
    if (eglDestroySurface(display_, real_surface_) != EGL_TRUE) {
      WINDOWS_LOG_EGL_ERROR;
      return false;
    }
    real_surface_ = nullptr;
    draw_texture_.Reset();
  }
  is_valid_ = true;
  return true;
}

bool DirectCompositionSurface::Destroy() {
  retry_.Reset();
  first_frame_->Reset();
  // Ensure the surface is not current before destroying it.
  const bool result = ::eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE,
                                       EGL_NO_CONTEXT) == EGL_TRUE;
  if (!result) {
    WINDOWS_LOG_EGL_ERROR;
  }
  if (default_surface_) {
    if (!eglDestroySurface(display_, default_surface_)) {
      FML_LOG(ERROR) << "eglDestroySurface failed with error";
    }
    default_surface_ = nullptr;
  }
  if (real_surface_) {
    if (!eglDestroySurface(display_, real_surface_)) {
      FML_LOG(ERROR) << "eglDestroySurface failed with error";
    }
    real_surface_ = nullptr;
  }
  if (dcomp_target_) {
    dcomp_target_->SetRoot(nullptr);
    dcomp_target_.Reset();
  }
  if (dcomp_root_visual_) {
    dcomp_root_visual_->RemoveAllVisuals();
    dcomp_root_visual_.Reset();
  }
  draw_texture_.Reset();
  p3_texture_.Reset();
  p3_contents_valid_ = false;
  swap_chain_.Reset();
  // Releasing DirectComposition resources leaves pending changes on the device.
  // Commit the cleanup to avoid a black window after a DWM restart.
  if (dcomp_device_) {
    HRESULT hr = dcomp_device_->Commit();
    if (FAILED(hr)) {
      FML_LOG(ERROR) << "DirectComposition cleanup Commit failed with error 0x"
                     << std::hex << hr;
    }
  }
  pending_swap_rect_.reset();

  is_valid_ = false;
  return result;
}

bool DirectCompositionSurface::MakeCurrent() {
  if (::eglMakeCurrent(display_, GetHandle(), GetHandle(), context_) !=
      EGL_TRUE) {
    WINDOWS_LOG_EGL_ERROR;
    return false;
  }
  return true;
}

void DirectCompositionSurface::InvalidateBufferAge() {
  p3_contents_valid_ = false;
  for (auto& buffer : buffers_) {
    buffer.age = 0;
  }
}

bool DirectCompositionSurface::SwapBuffers() {
  const bool has_draw_texture = draw_texture_ != nullptr;
  bool swap_result = ReleaseDrawTexture(false);
  if (swap_result && has_draw_texture) {
    p3_contents_valid_ = enable_display_p3_;
    AddDamageRegionWithManualBufferRotation(*pending_present_damage_region_);
  } else if (!swap_result) {
    InvalidateBufferAge();
  }
  pending_present_damage_region_.reset();
  pending_swap_rect_.reset();
  return swap_result;
}

bool DirectCompositionSurface::Resize(int width, int height) {
  retry_.Reset();
  first_frame_->Reset();
  pending_present_damage_region_.reset();
  pending_swap_rect_.reset();
  // This will release indirect references to swap chain (|real_surface_|) by
  // binding |default_surface_| as the default framebuffer.
  if (!ReleaseDrawTexture(true /* will_discard */)) {
    InvalidateBufferAge();
    return false;
  }
  if (size_.width() != width || size_.height() != height) {
    size_ = {width, height};
  }
  if (!platform_owns_child_) {
    child_window_->Resize(width, height);
  }

  p3_texture_.Reset();
  p3_contents_valid_ = false;
  // ResizeBuffers can't change alpha blending mode.
  if (swap_chain_) {
    UINT count = buffer_count();
    DXGI_FORMAT format = enable_display_p3_ ? DXGI_FORMAT_R16G16B16A16_FLOAT
                                            : DXGI_FORMAT_B8G8R8A8_UNORM;
    UINT flags =
        IsSwapChainTearingSupported() ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    HRESULT hr =
        swap_chain_->ResizeBuffers(count, width, height, format, flags);
    if (!SUCCEEDED(hr)) {
      FML_DLOG(ERROR) << "ResizeBuffers failed with error 0x" << std::hex << hr;
      swap_chain_.Reset();
    } else if (!MakeCurrent() || !SetVSyncEnabled(vsync_enabled())) {
      // Surfaces block until the v-blank by default.
      // Failing to update the vsync might result in unnecessary blocking.
      // This regresses performance but not correctness.
      FML_LOG(ERROR) << "Surface resize failed to set vsync";
    }
  }
  // ResizeBuffers invalidates the manually tracked backbuffer ages, even when
  // the requested dimensions are unchanged.
  return Surface::Resize(width, height);
}

const EGLSurface& DirectCompositionSurface::GetHandle() const {
  return real_surface_ ? real_surface_ : default_surface_;
}

std::optional<clay::Rect> DirectCompositionSurface::GetDamageRegion() const {
  if (!first_frame_->IsCommitted()) {
    return std::nullopt;
  }
  // P3 draws into one persistent working texture, not rotating backbuffers.
  if (enable_display_p3_) {
    return p3_contents_valid_ ? std::make_optional(clay::Rect{}) : std::nullopt;
  }
  uint32_t age = buffers_[current_buffer_index_].age;
  if (age == 0) {
    return std::nullopt;
  }

  --age;
  clay::Rect res = {};
  for (size_t i = 0; i < buffers_.size(); i++) {
    if (buffers_[i].age > 0 && buffers_[i].age <= age) {
      res.Unite(buffers_[i].damage);
    }
  }
  return res;
}

void DirectCompositionSurface::SetDamageRegion(const clay::Rect& region) {
  // A second Present on a not-yet-attached flip chain can fill its buffers
  // and stall the very thread that must commit it. Replay the latest scene
  // once the attachment is published, even when animation has stopped.
  if (retry_.DeferDrawIfPending() || first_frame_->DeferDrawIfPending()) {
    InvalidateBufferAge();
    return;
  }
  clay::Rect full_rect(size_);
  clay::Rect logical_damage_rect =
      NormalizeDamageRect(region, full_rect,
                          !first_frame_->IsCommitted() || !swap_chain_ ||
                              (enable_display_p3_ && !p3_contents_valid_));
  if (!enable_display_p3_ && logical_damage_rect.IsEmpty()) {
    // Nothing will be painted. Leave the swap chain and its buffer ages alone.
    return;
  }

  if (!SetDrawRectangle(logical_damage_rect)) {
    return;
  }
  pending_swap_rect_ = logical_damage_rect;
  if (::eglMakeCurrent(display_, GetHandle(), GetHandle(), context_) !=
      EGL_TRUE) {
    WINDOWS_LOG_EGL_ERROR;
  }
}

void DirectCompositionSurface::SetPresentDamageRegion(
    const clay::Rect& region) {
  pending_present_damage_region_ = region;
}

namespace {
HRESULT CommitPresentedFrame(
    bool first, DCompFirstFrame& first_frame,
    const fml::RefPtr<fml::TaskRunner>& runner,
    const Microsoft::WRL::ComPtr<ID3D11Device>& device,
    const Microsoft::WRL::ComPtr<IDCompositionVisual2>& visual,
    const Microsoft::WRL::ComPtr<IDXGISwapChain1>& chain,
    const Microsoft::WRL::ComPtr<IDCompositionDevice2>& compositor,
    HWND window) {
  if (!first) {
    return compositor->Commit();
  }
  Microsoft::WRL::ComPtr<IDXGIDevice2> dxgi;
  HRESULT hr = device.As(&dxgi);
  if (FAILED(hr)) {
    return hr;
  }
  return first_frame.Begin(
      [&dxgi](HANDLE event) { return dxgi->EnqueueSetEvent(event); },
      [runner](DCompFirstFrame::Task task) {
        runner->PostTask(std::move(task));
      },
      [device, visual, chain, compositor]() -> HRESULT {
        // DXGI also signals the event when the device is removed.
        HRESULT status = device->GetDeviceRemovedReason();
        if (SUCCEEDED(status)) {
          status = visual->SetContent(chain.Get());
        }
        if (SUCCEEDED(status)) {
          status = compositor->Commit();
        }
        if (FAILED(status)) {
          FML_LOG(ERROR) << "DirectComposition first commit failed: 0x"
                         << std::hex << status;
        }
        return status;
      },
      [window] {
        RedrawWindow(window, nullptr, nullptr,
                     RDW_INTERNALPAINT | RDW_NOCHILDREN);
      });
}
}  // namespace

bool DirectCompositionSurface::ReleaseDrawTexture(bool will_discard) {
  // Submit ANGLE's writes before the D3D pass samples the working texture.
  if (enable_display_p3_ && real_surface_ && !will_discard) {
    glFlush();
  }
  EGLSurface egl_surface = real_surface_;
  real_surface_ = nullptr;

  // If MakeCurrent fails (probably lost device), we'll want to return failure,
  // but we still want to reset the rest of the state for consistency.
  const bool result = ::eglMakeCurrent(display_, GetHandle(), GetHandle(),
                                       context_) == EGL_TRUE;
  if (!result) {
    LogEGLError("Failed to make current in ReleaseDrawTexture");
  }

  if (egl_surface) {
    if (eglDestroySurface(display_, egl_surface) != EGL_TRUE) {
      LogEGLError("Failed to destroy draw surface in ReleaseDrawTexture");
    }
  }

  HRESULT hr;
  if (draw_texture_) {
    draw_texture_.Reset();
    if (!will_discard) {
      if (!swap_chain_) {
        FML_LOG(ERROR) << "Cannot present DirectComposition surface without a "
                          "swap chain.";
        return false;
      }
      if (enable_display_p3_) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> back_buffer;
        if (!result ||
            FAILED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(&back_buffer))) ||
            !p3_presenter_.Present(p3_texture_.Get(), back_buffer.Get(),
                                   child_window_->sdr_white_scale())) {
          FML_LOG(ERROR) << "Display P3 conversion failed.";
          return false;
        }
      }
      const bool first_swap = !first_frame_->IsCommitted();
      const clay::Rect full_rect(size_);
      pending_present_damage_region_ = NormalizeDamageRect(
          pending_present_damage_region_, full_rect, first_swap);

      const bool use_swap_chain_tearing = IsSwapChainTearingSupported();
      UINT interval =
          first_swap || !vsync_enabled() || use_swap_chain_tearing ? 0 : 1;
      UINT flags = DXGI_PRESENT_DO_NOT_WAIT |
                   (use_swap_chain_tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);

      // The root transform compensates for the GL render target orientation.
      // In the displayed DXGI buffer, damage is already relative to the
      // top-left of the client area.
      const clay::Rect present_rect =
          enable_display_p3_ ? full_rect
                             : pending_swap_rect_.value_or(full_rect);
      auto* loop = fml::MessageLoop::IsInitializedForCurrentThread();
      if (!result || !loop) {
        return false;
      }
      auto runner = loop->GetTaskRunner();
      auto redraw = [window = window_] {
        RedrawWindow(window, nullptr, nullptr,
                     RDW_INTERNALPAINT | RDW_NOCHILDREN);
      };
      // Only retain the frame description on a rejected submission. Keep the
      // fast path free of heap allocations and COM captures on ordinary frames.
      auto present = [interval, flags, present_rect](IDXGISwapChain1* chain) {
        DXGI_PRESENT_PARAMETERS params{};
        RECT dirty = ToRECT(present_rect);
        if (!present_rect.IsEmpty()) {
          params.DirtyRectsCount = 1;
          params.pDirtyRects = &dirty;
        }
        return chain->Present1(interval, flags, &params);
      };
      hr = present(swap_chain_.Get());
      if (hr != DXGI_ERROR_WAS_STILL_DRAWING) {
        if (hr == S_OK) {
          hr = CommitPresentedFrame(first_swap, *first_frame_, runner,
                                    d3d11_device_, dcomp_root_visual_,
                                    swap_chain_, dcomp_device_, window_);
        }
        if (FAILED(hr)) {
          FML_LOG(ERROR) << "DirectComposition presentation failed: 0x"
                         << std::hex << hr;
        }
        return hr == S_OK;
      }
      retry_.Schedule(
          [present, first_swap, first = first_frame_, device = d3d11_device_,
           visual = dcomp_root_visual_, chain = swap_chain_,
           compositor = dcomp_device_, runner, window = window_]() -> HRESULT {
            HRESULT status = device->GetDeviceRemovedReason();
            if (SUCCEEDED(status)) {
              status = present(chain.Get());
            }
            if (status == S_OK) {
              status = CommitPresentedFrame(first_swap, *first, runner, device,
                                            visual, chain, compositor, window);
            }
            if (FAILED(status) && status != DXGI_ERROR_WAS_STILL_DRAWING) {
              FML_LOG(ERROR)
                  << "Deferred DirectComposition presentation failed: 0x"
                  << std::hex << status;
            }
            return status;
          },
          [runner](unsigned ms, DCompFirstFrame::Task task) {
            runner->PostDelayedTask(std::move(task),
                                    fml::TimeDelta::FromMilliseconds(ms));
          },
          redraw);
      // DXGI did not rotate buffers. Invalidate history rather than recording
      // a rejected frame; the retained buffer is not rebound until accepted.
      return false;
    }
  }
  return result;
}

bool DirectCompositionSurface::SetDrawRectangle(const clay::Rect& rectangle) {
  auto rect = clay::Rect(size_);
  if (!rect.Contains(rectangle)) {
    FML_DLOG(ERROR)
        << "Draw rectangle must be contained within size of surface";
    return false;
  }

  if (draw_texture_) {
    FML_DLOG(ERROR)
        << "SetDrawRectangle must be called only once per swap buffers";
    return false;
  }

  if (rect != rectangle && !swap_chain_) {
    FML_DLOG(ERROR) << "First draw to surface must draw to everything";
    return false;
  }

  DXGI_FORMAT dxgi_format = enable_display_p3_ ? DXGI_FORMAT_R16G16B16A16_FLOAT
                                               : DXGI_FORMAT_B8G8R8A8_UNORM;

  if (!swap_chain_) {
    if (!d3d11_device_) {
      FML_LOG(ERROR) << "Cannot create DirectComposition swap chain without a "
                        "D3D11 device.";
      return false;
    }
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
    HRESULT hr = d3d11_device_.As(&dxgi_device);
    if (FAILED(hr) || !dxgi_device) {
      FML_LOG(ERROR) << "Query IDXGIDevice failed with error 0x" << std::hex
                     << hr;
      return false;
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter> dxgi_adapter;
    hr = dxgi_device->GetAdapter(&dxgi_adapter);
    if (FAILED(hr) || !dxgi_adapter) {
      FML_LOG(ERROR) << "GetAdapter failed with error 0x" << std::hex << hr;
      return false;
    }
    Microsoft::WRL::ComPtr<IDXGIFactory2> dxgi_factory;
    hr = dxgi_adapter->GetParent(IID_PPV_ARGS(&dxgi_factory));
    if (FAILED(hr) || !dxgi_factory) {
      FML_LOG(ERROR) << "GetParent IDXGIFactory2 failed with error 0x"
                     << std::hex << hr;
      return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = width();
    desc.Height = height();
    desc.Format = dxgi_format;
    desc.SampleDesc.Count = 1;
    desc.BufferCount = buffer_count();
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode =
        has_alpha_ ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_IGNORE;
    desc.Flags =
        IsSwapChainTearingSupported() ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    hr = dxgi_factory->CreateSwapChainForComposition(d3d11_device_.Get(), &desc,
                                                     nullptr, &swap_chain_);
    retry_.Reset();
    first_frame_->Reset();
    if (FAILED(hr) || !swap_chain_) {
      FML_LOG(ERROR) << "CreateSwapChainForComposition failed. "
                     << "hr=0x" << std::hex << hr
                     << ", d3d11_device_=" << d3d11_device_.Get()
                     << ", swap_chain_=" << swap_chain_.Get();
      return false;
    }
    if (enable_display_p3_ &&
        !P3Presenter::ConfigureSwapChain(swap_chain_.Get())) {
      FML_LOG(ERROR) << "FP16 scRGB swap chain is not supported.";
      swap_chain_.Reset();
      return false;
    }
    // Attach only after this generation's first GPU event. Commit applies
    // device-wide, so an unrelated visual's commit must not publish it early.
  }
  HRESULT hr = S_OK;
  if (enable_display_p3_) {
    if (!p3_texture_) {
      D3D11_TEXTURE2D_DESC desc = {};
      desc.Width = width();
      desc.Height = height();
      desc.MipLevels = desc.ArraySize = 1;
      desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      desc.SampleDesc.Count = 1;
      desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
      hr = d3d11_device_->CreateTexture2D(&desc, nullptr, &p3_texture_);
      p3_contents_valid_ = false;
    }
    draw_texture_ = p3_texture_;
  } else {
    hr = swap_chain_->GetBuffer(0, IID_PPV_ARGS(&draw_texture_));
  }
  if (FAILED(hr) || !draw_texture_) {
    FML_LOG(ERROR) << "GetBuffer failed with error 0x" << std::hex << hr;
    return false;
  }

  std::vector<EGLint> pbuffer_attribs = {
      EGL_WIDTH, static_cast<EGLint>(width()), EGL_HEIGHT,
      static_cast<EGLint>(height()), EGL_NONE};

  EGLClientBuffer buffer =
      reinterpret_cast<EGLClientBuffer>(draw_texture_.Get());
  real_surface_ = eglCreatePbufferFromClientBuffer(
      display_, EGL_D3D_TEXTURE_ANGLE, buffer, config_, pbuffer_attribs.data());

  if (!real_surface_) {
    WINDOWS_LOG_EGL_ERROR;
    if (enable_display_p3_) {
      draw_texture_.Reset();
      p3_contents_valid_ = false;
    }
    return false;
  }

  return true;
}

bool DirectCompositionSurface::IsSwapChainTearingSupported() {
  static const bool supported = [=] {
    Microsoft::WRL::ComPtr<ID3D11Device> d3d11_device = d3d11_device_;
    if (!d3d11_device) {
      return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
    HRESULT hr = d3d11_device.As(&dxgi_device);
    if (FAILED(hr)) {
      FML_LOG(ERROR) << "Failed to query IDXGIDevice from d3d11_device. hr=0x"
                     << std::hex << hr;
      return false;
    }

    Microsoft::WRL::ComPtr<IDXGIAdapter> dxgi_adapter;
    hr = dxgi_device->GetAdapter(&dxgi_adapter);
    if (FAILED(hr)) {
      FML_LOG(ERROR) << "Failed to get IDXGIAdapter from IDXGIDevice. hr=0x"
                     << std::hex << hr;
      return false;
    }

    Microsoft::WRL::ComPtr<IDXGIFactory5> dxgi_factory;
    hr = dxgi_adapter->GetParent(IID_PPV_ARGS(&dxgi_factory));
    if (FAILED(hr)) {
      FML_LOG(ERROR) << "Failed to get IDXGIFactory5 from IDXGIAdapter. hr=0x"
                     << std::hex << hr;
      return false;
    }

    BOOL present_allow_tearing = FALSE;
    hr = dxgi_factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                           &present_allow_tearing,
                                           sizeof(present_allow_tearing));
    if (FAILED(hr)) {
      FML_LOG(ERROR)
          << "Failed to check DXGI_FEATURE_PRESENT_ALLOW_TEARING. hr=0x"
          << std::hex << hr;
      return false;
    }

    return present_allow_tearing == TRUE;
  }();

  return supported;
}

Microsoft::WRL::ComPtr<ID3D11Device>
DirectCompositionSurface::QueryD3D11DeviceObjectFromANGLE(
    EGLDisplay egl_display) {
  if (egl_display == EGL_NO_DISPLAY) {
    LogEGLError("Failed to retrieve EGLDisplay");
    return nullptr;
  }

  intptr_t egl_device = 0;
  if (!eglQueryDisplayAttribEXT(egl_display, EGL_DEVICE_EXT, &egl_device)) {
    LogEGLError("eglQueryDisplayAttribEXT failed");
    return nullptr;
  }

  if (!egl_device) {
    LogEGLError("Failed to retrieve EGLDeviceEXT");
    return nullptr;
  }
  intptr_t device = 0;
  if (!eglQueryDeviceAttribEXT(reinterpret_cast<EGLDeviceEXT>(egl_device),
                               EGL_D3D11_DEVICE_ANGLE, &device)) {
    LogEGLError("eglQueryDeviceAttribEXT failed");
    return nullptr;
  }
  Microsoft::WRL::ComPtr<ID3D11Device> d3d11_device;
  d3d11_device = reinterpret_cast<ID3D11Device*>(device);
  return d3d11_device;
}

}  // namespace egl
}  // namespace clay
