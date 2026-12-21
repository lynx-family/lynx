// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/platform/headless/gl/clay_headless_renderer_angle.h"

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <Windows.h>
#include <dxgi.h>
#include <dxgi1_2.h>

#include <array>
#include <future>
#include <new>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "clay/fml/logging.h"
#include "clay/gfx/shared_image/utils/d3d11_device_creator.h"
#include "clay/shell/platform/headless/clay_headless_engine.h"
#ifdef ENABLE_SKITY
#include "base/include/no_destructor.h"
#include "clay/shell/common/raster_graphics_environment.h"
#include "clay/shell/common/shared_gl_context.h"
#include "clay/shell/platform/windows/egl/shared_skity_queue.h"
#endif

namespace clay {

#if OS_WIN
namespace {

struct PendingD3D11DeviceRelease {
  // Keep the library loaded until after the device has been released.
  fml::RefPtr<fml::NativeLibrary> library;
  Microsoft::WRL::ComPtr<ID3D11Device> device;
  HMODULE callback_module = nullptr;
};

void CALLBACK ReleaseD3D11DeviceCallback(PTP_CALLBACK_INSTANCE instance,
                                         void* context) {
  auto* pending = static_cast<PendingD3D11DeviceRelease*>(context);
  // The callback can outlive the renderer and its containing library.
  FreeLibraryWhenCallbackReturns(instance, pending->callback_module);
  CallbackMayRunLong(instance);
  std::unique_ptr<PendingD3D11DeviceRelease> release(pending);
}

void ReleaseD3D11DeviceAsync(fml::RefPtr<fml::NativeLibrary> library,
                             Microsoft::WRL::ComPtr<ID3D11Device> device) {
  if (!device) {
    return;
  }

  auto* pending = new (std::nothrow)
      PendingD3D11DeviceRelease{std::move(library), std::move(device)};
  if (!pending) {
    FML_LOG(ERROR) << "Could not allocate deferred D3D11 device release; "
                      "releasing synchronously outside the EGL lock.";
    device.Reset();
    return;
  }

  if (!GetModuleHandleExW(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
          reinterpret_cast<LPCWSTR>(&ReleaseD3D11DeviceCallback),
          &pending->callback_module)) {
    FML_LOG(ERROR) << "Could not retain D3D11 release callback module: "
                   << GetLastError()
                   << "; releasing synchronously outside the EGL lock.";
    delete pending;
    return;
  }

  if (!TrySubmitThreadpoolCallback(ReleaseD3D11DeviceCallback, pending,
                                   nullptr)) {
    FML_LOG(ERROR) << "Could not schedule deferred D3D11 device release: "
                   << GetLastError()
                   << "; releasing synchronously outside the EGL lock.";
    HMODULE callback_module = pending->callback_module;
    delete pending;
    FreeLibrary(callback_module);
  }
}

}  // namespace
#endif  // OS_WIN

constexpr std::array<DWORD, 1> kDefaultD3D11DeviceRetryDelaysMs = {1000};
constexpr std::array<DWORD, 3> kDefaultAngleInitRetryDelaysMs = {1000, 2000,
                                                                 4000};

template <typename T>
static std::string ToHexString(T value) {
  std::ostringstream stream;
  stream << "0x" << std::hex << static_cast<uint32_t>(value);
  return stream.str();
}

// Logs an EGL error to stderr. This automatically calls eglGetError()
// and logs the error code.
static void LogEglError(std::string message) {
  EGLint error = eglGetError();
  FML_LOG(ERROR) << "EGL:" << message
                 << ", EGL: eglGetError returned: " << error;
}

static bool IsDeviceLostError(HRESULT hr) {
  switch (hr) {
    case DXGI_ERROR_DEVICE_HUNG:
    case DXGI_ERROR_DEVICE_REMOVED:
    case DXGI_ERROR_DEVICE_RESET:
    case DXGI_ERROR_DRIVER_INTERNAL_ERROR:
    case DXGI_ERROR_NOT_CURRENTLY_AVAILABLE:
      return true;
    default:
      return false;
  }
}

static bool IsRetriableD3D11CreateError(HRESULT hr) {
  return IsDeviceLostError(hr) || hr == E_OUTOFMEMORY;
}

std::unique_ptr<HeadlessAngleSurfaceManager>
HeadlessAngleSurfaceManager::Create(bool require_owned_hardware) {
  return std::unique_ptr<HeadlessAngleSurfaceManager>(
      new HeadlessAngleSurfaceManager(require_owned_hardware));
}

HeadlessAngleSurfaceManager::HeadlessAngleSurfaceManager(
    bool require_owned_hardware)
    : require_owned_hardware_(require_owned_hardware),
      egl_device_(nullptr),
      egl_display_(EGL_NO_DISPLAY),
      egl_context_(EGL_NO_CONTEXT),
      egl_config_(nullptr) {}

HeadlessAngleSurfaceManager::~HeadlessAngleSurfaceManager() { CleanUp(); }

bool HeadlessAngleSurfaceManager::MakeCurrent() {
  if (!EnsureInitialized()) {
    return false;
  }
  return (eglMakeCurrent(egl_display_, egl_surface_, egl_surface_,
                         egl_context_) == EGL_TRUE);
}

bool HeadlessAngleSurfaceManager::ClearContext() {
  if (!initialize_succeeded_) {
    return true;
  }
  return (eglMakeCurrent(egl_display_, EGL_NO_SURFACE, EGL_NO_SURFACE,
                         EGL_NO_CONTEXT) == EGL_TRUE);
}

Microsoft::WRL::ComPtr<ID3D11Device> HeadlessAngleSurfaceManager::GetDevice() {
  if (!EnsureInitialized()) {
    return nullptr;
  }
  if (resolved_device_) {
    return resolved_device_;
  }
  resolved_device_ = QueryDisplayDevice();
  return resolved_device_;
}

Microsoft::WRL::ComPtr<ID3D11Device>
HeadlessAngleSurfaceManager::QueryDisplayDevice() const {
  Microsoft::WRL::ComPtr<ID3D11Device> result;
  PFNEGLQUERYDISPLAYATTRIBEXTPROC egl_query_display_attrib_EXT =
      reinterpret_cast<PFNEGLQUERYDISPLAYATTRIBEXTPROC>(
          eglGetProcAddress("eglQueryDisplayAttribEXT"));

  PFNEGLQUERYDEVICEATTRIBEXTPROC egl_query_device_attrib_EXT =
      reinterpret_cast<PFNEGLQUERYDEVICEATTRIBEXTPROC>(
          eglGetProcAddress("eglQueryDeviceAttribEXT"));

  if (!egl_query_display_attrib_EXT || !egl_query_device_attrib_EXT) {
    return result;
  }

  EGLAttrib egl_device = 0;
  EGLAttrib angle_device = 0;
  if (egl_query_display_attrib_EXT(egl_display_, EGL_DEVICE_EXT, &egl_device) ==
      EGL_TRUE) {
    if (egl_query_device_attrib_EXT(reinterpret_cast<EGLDeviceEXT>(egl_device),
                                    EGL_D3D11_DEVICE_ANGLE,
                                    &angle_device) == EGL_TRUE) {
      result = reinterpret_cast<ID3D11Device*>(angle_device);
    }
  }

  return result;
}

bool HeadlessAngleSurfaceManager::VerifyOwnedHardware() const {
  using Microsoft::WRL::ComPtr;
  auto actual = QueryDisplayDevice();
  ComPtr<IUnknown> requested_id, actual_id;
  ComPtr<IDXGIDevice> dxgi;
  ComPtr<IDXGIAdapter> adapter;
  ComPtr<IDXGIAdapter1> adapter1;
  DXGI_ADAPTER_DESC1 desc{};
  return actual && resolved_device_ &&
         SUCCEEDED(resolved_device_.As(&requested_id)) &&
         SUCCEEDED(actual.As(&actual_id)) &&
         requested_id.Get() == actual_id.Get() &&
         SUCCEEDED(actual->GetDeviceRemovedReason()) &&
         SUCCEEDED(actual.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
         SUCCEEDED(adapter.As(&adapter1)) &&
         SUCCEEDED(adapter1->GetDesc1(&desc)) &&
         !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
}

bool HeadlessAngleSurfaceManager::TryInitializeD3D11Device() {
  d3d11_ = fml::NativeLibrary::Create("d3d11.dll");

  if (!d3d11_) {
    FML_LOG(ERROR) << "HeadlessAngleSurfaceManager::TryInitializeD3D11Device, "
                      "Could not load D3D11 library.";
    return false;
  }

  std::optional<PFN_D3D11_CREATE_DEVICE> D3D11CreateDevice =
      d3d11_->ResolveFunction<PFN_D3D11_CREATE_DEVICE>("D3D11CreateDevice");
  auto create_device = [&]() {
    resolved_device_.Reset();
    return CreateSafeD3D11Device(D3D11CreateDevice, &resolved_device_, nullptr);
  };

  HRESULT hr = create_device();
  for (size_t retry = 0; FAILED(hr) && IsRetriableD3D11CreateError(hr) &&
                         retry < kDefaultD3D11DeviceRetryDelaysMs.size();
       ++retry) {
    FML_LOG(WARNING)
        << "HeadlessAngleSurfaceManager::TryInitializeD3D11Device, transient "
           "error while creating D3D11 Device, retry "
        << (retry + 1) << "/" << kDefaultD3D11DeviceRetryDelaysMs.size()
        << " after " << kDefaultD3D11DeviceRetryDelaysMs[retry]
        << "ms, hr:" << hr;
    ::Sleep(kDefaultD3D11DeviceRetryDelaysMs[retry]);
    hr = create_device();
  }

  if (FAILED(hr)) {
    FML_LOG(WARNING)
        << "HeadlessAngleSurfaceManager::TryInitializeD3D11Device, Could not "
           "create D3D11 Device, hr:"
        << hr << ", device_lost:" << IsDeviceLostError(hr);
    return false;
  }

  egl_device_ = eglCreateDeviceANGLE(EGL_D3D11_DEVICE_ANGLE,
                                     resolved_device_.Get(), nullptr);
  if (!egl_device_) {
    LogEglError(
        "HeadlessAngleSurfaceManager::TryInitializeD3D11Device, Could not "
        "create EGL device.");
    return false;
  }

  FML_LOG(ERROR) << "HeadlessAngleSurfaceManager::TryInitializeD3D11Device "
                    "success.";
  return true;
}

bool HeadlessAngleSurfaceManager::EnsureInitialized() {
  if (initialize_attempted_) {
    return initialize_succeeded_;
  }

  initialize_attempted_ = true;
  initialize_succeeded_ = Initialize();
  if (!initialize_succeeded_) {
    CleanUp();
  }
  return initialize_succeeded_;
}

bool HeadlessAngleSurfaceManager::Initialize() {
#ifndef CLAY_FORCE_D3D9
  FML_LOG(INFO)
      << "HeadlessAngleSurfaceManager::Initialize, TryInitializeD3D11Device.";
  TryInitializeD3D11Device();
#endif
  if (require_owned_hardware_ && !egl_device_) {
    return false;
  }

  // TODO(dnfield): Enable MSAA here, see similar code in android_context_gl.cc
  // Will need to plumb in argument from project bundle for sampling rate.
  // https://github.com/flutter/flutter/issues/100392
  const EGLint config_attributes[] = {EGL_RED_SIZE,   8, EGL_GREEN_SIZE,   8,
                                      EGL_BLUE_SIZE,  8, EGL_ALPHA_SIZE,   8,
                                      EGL_DEPTH_SIZE, 0, EGL_STENCIL_SIZE, 0,
                                      EGL_NONE};

  const EGLint display_context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 2,
                                               EGL_NONE};

  // These are preferred display attributes and request ANGLE's D3D11
  // renderer. eglInitialize will only succeed with these attributes if the
  // hardware supports D3D11 Feature Level 10_0+.
  const EGLint d3d11_display_attributes[] = {
      EGL_PLATFORM_ANGLE_TYPE_ANGLE,
      EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,

      // EGL_PLATFORM_ANGLE_ENABLE_AUTOMATIC_TRIM_ANGLE is an option that will
      // enable ANGLE to automatically call the IDXGIDevice3::Trim method on
      // behalf of the application when it gets suspended.
      EGL_PLATFORM_ANGLE_ENABLE_AUTOMATIC_TRIM_ANGLE,
      EGL_TRUE,

      // This extension allows angle to render directly on a D3D swapchain
      // in the correct orientation on D3D11.
      EGL_EXPERIMENTAL_PRESENT_PATH_ANGLE,
      EGL_EXPERIMENTAL_PRESENT_PATH_FAST_ANGLE,

      // Request high-performance GPU (discrete GPU) instead of integrated GPU.
      EGL_POWER_PREFERENCE_ANGLE,
      EGL_HIGH_POWER_ANGLE,

      EGL_NONE,
  };

  // These are used to request ANGLE's D3D11 renderer, with D3D11 Feature
  // Level 9_3.
  const EGLint d3d11_fl_9_3_display_attributes[] = {
      EGL_PLATFORM_ANGLE_TYPE_ANGLE,
      EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,
      EGL_PLATFORM_ANGLE_MAX_VERSION_MAJOR_ANGLE,
      9,
      EGL_PLATFORM_ANGLE_MAX_VERSION_MINOR_ANGLE,
      3,
      EGL_PLATFORM_ANGLE_ENABLE_AUTOMATIC_TRIM_ANGLE,
      EGL_TRUE,
      EGL_NONE,
  };

  // These attributes request D3D11 WARP (software rendering fallback) in case
  // hardware-backed D3D11 is unavailable.
  const EGLint d3d11_warp_display_attributes[] = {
      EGL_PLATFORM_ANGLE_TYPE_ANGLE,
      EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,
      EGL_PLATFORM_ANGLE_ENABLE_AUTOMATIC_TRIM_ANGLE,
      EGL_TRUE,
      EGL_NONE,
  };

  // These are used to request ANGLE's D3D9 renderer as a fallback if D3D11
  // is not available.
  const EGLint d3d9_display_attributes[] = {
      EGL_PLATFORM_ANGLE_TYPE_ANGLE,
      EGL_PLATFORM_ANGLE_TYPE_D3D9_ANGLE,
      EGL_NONE,
  };

  std::vector<const EGLint*> display_attributes_configs = {
#ifndef CLAY_FORCE_D3D9
      d3d11_display_attributes,
      d3d11_fl_9_3_display_attributes,
      d3d11_warp_display_attributes,
#endif
      d3d9_display_attributes,
  };
  const EGLint owned_device_attributes[] = {EGL_NONE};
  if (require_owned_hardware_) {
    // The device has already been selected. Asking the display to choose a
    // GPU again (notably EGL_POWER_PREFERENCE_ANGLE) can yield BAD_ATTRIBUTE.
    display_attributes_configs = {owned_device_attributes};
  }

  PFNEGLGETPLATFORMDISPLAYEXTPROC egl_get_platform_display_EXT =
      reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
          eglGetProcAddress("eglGetPlatformDisplayEXT"));
  if (!egl_get_platform_display_EXT) {
    LogEglError("eglGetPlatformDisplayEXT not available");
    return false;
  }

  // Attempt to initialize ANGLE's renderer in order of: D3D11, D3D11 Feature
  // Level 9_3 and finally D3D11 WARP.
  bool initialized = false;
  for (size_t attempt = 0;
       !initialized && attempt <= kDefaultAngleInitRetryDelaysMs.size();
       ++attempt) {
    if (attempt > 0) {
      const DWORD retry_delay = kDefaultAngleInitRetryDelaysMs[attempt - 1];
      FML_LOG(INFO)
          << "HeadlessAngleSurfaceManager::Initialize, retrying ANGLE display "
             "configs, retry "
          << attempt << "/" << kDefaultAngleInitRetryDelaysMs.size()
          << " after " << retry_delay << "ms.";
      ::Sleep(retry_delay);
    }

    for (auto config : display_attributes_configs) {
      bool should_log = (attempt == kDefaultAngleInitRetryDelaysMs.size() &&
                         config == display_attributes_configs.back());
      if (InitializeEGL(egl_get_platform_display_EXT, config, should_log)) {
        initialized = true;
        break;
      }
    }
  }

  if (!initialized || (require_owned_hardware_ && !VerifyOwnedHardware())) {
    FML_LOG(ERROR) << "Headless ANGLE display initialization or device "
                      "verification failed.";
    return false;
  }
  EGLint numConfigs = 0;
  if ((eglChooseConfig(egl_display_, config_attributes, &egl_config_, 1,
                       &numConfigs) == EGL_FALSE) ||
      (numConfigs == 0)) {
    LogEglError("Failed to choose first context");
    return false;
  }

  egl_context_ = eglCreateContext(egl_display_, egl_config_, EGL_NO_CONTEXT,
                                  display_context_attributes);
  if (egl_context_ == EGL_NO_CONTEXT) {
    LogEglError("Failed to create EGL context");
    return false;
  } else {
    FML_LOG(INFO) << "HeadlessAngleSurfaceManager::Initialize, "
                     "eglCreateContext success.";
  }

  // The pbuffer is only used as the draw/read surface when making the context
  // current. Actual rendering targets a SharedImage-backed FBO with its own
  // depth/stencil attachment.
  const EGLint attribs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};

  egl_surface_ = eglCreatePbufferSurface(egl_display_, egl_config_, attribs);

  if (egl_surface_ == EGL_NO_SURFACE) {
    LogEglError("Failed to create EGL surface");
    return false;
  }

  return true;
}

void HeadlessAngleSurfaceManager::CleanUp() {
  EGLBoolean result = EGL_FALSE;

  if (resolved_device_) {
    FML_LOG(INFO)
        << "HeadlessAngleSurfaceManager::CleanUp before releasing D3D11 device"
        << ", surface_manager=" << this << ", egl_display=" << egl_display_
        << ", egl_context=" << egl_context_ << ", egl_surface=" << egl_surface_
        << ", d3d11_device=" << resolved_device_.Get()
        << ", device_removed_reason="
        << ToHexString(resolved_device_->GetDeviceRemovedReason());
  } else if (egl_display_ != EGL_NO_DISPLAY || egl_context_ != EGL_NO_CONTEXT ||
             egl_surface_ != EGL_NO_SURFACE) {
    FML_LOG(INFO)
        << "HeadlessAngleSurfaceManager::CleanUp before releasing D3D11 device"
        << ", surface_manager=" << this << ", egl_display=" << egl_display_
        << ", egl_context=" << egl_context_ << ", egl_surface=" << egl_surface_
        << ", d3d11_device=null";
  }

#if OS_WIN
  // Keep the device alive while EGL drops its references. Its final release
  // must not run inside ANGLE's global lock or block the calling UI thread.
  auto device_to_release = std::move(resolved_device_);
#else
  // Needs to be reset before destroying the EGLContext.
  resolved_device_.Reset();
#endif  // OS_WIN

  if (egl_display_ != EGL_NO_DISPLAY && egl_surface_ != EGL_NO_SURFACE) {
    result = eglDestroySurface(egl_display_, egl_surface_);
    egl_surface_ = EGL_NO_SURFACE;
    if (result == EGL_FALSE) {
      LogEglError("Failed to destroy surface");
    }
  }

  if (egl_display_ != EGL_NO_DISPLAY && egl_context_ != EGL_NO_CONTEXT) {
    result = eglDestroyContext(egl_display_, egl_context_);
    egl_context_ = EGL_NO_CONTEXT;

    if (result == EGL_FALSE) {
      LogEglError("Failed to destroy context");
    }
  }

  if (egl_display_ != EGL_NO_DISPLAY) {
    if (egl_device_ != nullptr) {
      // If the display is created from an owned device,
      // it needs to be released.
      result = eglTerminate(egl_display_);
      if (result == EGL_FALSE) {
        LogEglError("Failed to destroy display");
      }
    }
    egl_display_ = EGL_NO_DISPLAY;
  }

  if (egl_device_ != nullptr) {
    result = eglReleaseDeviceANGLE(egl_device_);
    egl_device_ = nullptr;
    if (result == EGL_FALSE) {
      LogEglError("Failed to destroy device");
    }
  }

#if OS_WIN
  ReleaseD3D11DeviceAsync(d3d11_, std::move(device_to_release));
#endif  // OS_WIN
}

bool HeadlessAngleSurfaceManager::InitializeEGL(
    PFNEGLGETPLATFORMDISPLAYEXTPROC egl_get_platform_display_EXT,
    const EGLint* config, bool should_log) {
  if (egl_device_ != nullptr) {
    egl_display_ = egl_get_platform_display_EXT(EGL_PLATFORM_DEVICE_EXT,
                                                egl_device_, config);
  } else {
    egl_display_ = egl_get_platform_display_EXT(EGL_PLATFORM_ANGLE_ANGLE,
                                                EGL_DEFAULT_DISPLAY, config);
  }

  if (egl_display_ == EGL_NO_DISPLAY) {
    if (should_log) {
      LogEglError("Failed to get a compatible EGLdisplay");
    }
    return false;
  }

  if (eglInitialize(egl_display_, nullptr, nullptr) == EGL_FALSE) {
    if (should_log) {
      LogEglError("Failed to initialize EGL via ANGLE");
    }
    return false;
  }

  return true;
}

ClayHeadlessRendererAngle::ClayHeadlessRendererAngle(
    ClayHeadlessEngine* engine, const ClayHardwareRendererConfig& config)
    : ClayHeadlessRendererSharedImageGL(engine, config) {
  surface_manager_ = HeadlessAngleSurfaceManager::Create();
}

ClayHeadlessRendererAngle::~ClayHeadlessRendererAngle() = default;

#ifdef ENABLE_SKITY
namespace {
thread_local bool on_headless_group_raster = false;
// The registry entry, external GPU references and delayed drains can all
// disappear on different threads. Neither the queue nor its native context
// references a View. The Raster thread owner outlives the last native release.
class HeadlessGraphicsGroup final : public SharedGraphicsEnvironment,
                                    public SharedGLContext {
 public:
  explicit HeadlessGraphicsGroup(fml::RefPtr<fml::TaskRunner> control)
      : raster_(
            std::make_shared<RasterGraphicsEnvironment>(std::move(control))) {}

  bool Initialize() {
    auto* runner = GetRasterTaskRunner();
    FML_DCHECK(runner->RunsTasksOnCurrentThread());
    on_headless_group_raster = true;
    native_ = std::shared_ptr<HeadlessAngleSurfaceManager>(
        HeadlessAngleSurfaceManager::Create(true).release(),
        [raster = raster_](HeadlessAngleSurfaceManager* native) {
          fml::TaskRunner::RunNowOrPostTask(
              fml::RefPtr<fml::TaskRunner>(raster->GetRasterTaskRunner()),
              [raster, native] {
                native->ClearContext();
                delete native;
              });
        });
    queue_ = egl::MakeSharedSkityQueue(
        fml::RefPtr<fml::TaskRunner>(runner),
        [native = native_] { return native->MakeCurrent(); });
    return queue_ != nullptr;
  }

  fml::TaskRunner* GetRasterTaskRunner() const override {
    return raster_->GetRasterTaskRunner();
  }
  SharedGLContext* GetSharedGLContext() override { return this; }
  GPUUnrefQueue* GetQueue() const override { return queue_.get(); }
  bool MakeCurrent() override {
    return GetRasterTaskRunner()->RunsTasksOnCurrentThread() &&
           native_->MakeCurrent();
  }
  bool ClearCurrent() override {
    return GetRasterTaskRunner()->RunsTasksOnCurrentThread() &&
           native_->ClearContext();
  }

 private:
  std::shared_ptr<RasterGraphicsEnvironment> raster_;
  std::shared_ptr<HeadlessAngleSurfaceManager> native_;
  fml::RefPtr<GPUUnrefQueue> queue_;
};
void CreateEnvironmentAsync(const GraphicsKey& key,
                            fml::RefPtr<fml::TaskRunner> control,
                            SharedGraphicsRegistry::Initialized done) {
  if (!control || key.backend != GraphicsKey::Backend::kD3D11Hardware ||
      key.output != GraphicsKey::Output::kHeadless ||
      key.renderer != GraphicsKey::Renderer::kSkity ||
      key.adapter != GraphicsKey::Adapter::kDefault || key.adapter_id != 0 ||
      key.context_config != 0) {
    done(nullptr);
    return;
  }
  control->PostTask([control, done = std::move(done)]() mutable {
    auto group = std::make_unique<HeadlessGraphicsGroup>(std::move(control));
    auto* runner = group->GetRasterTaskRunner();
    runner->PostTask(
        [group = std::move(group), done = std::move(done)]() mutable {
          const bool ready = group->Initialize();
          done(ready ? std::move(group) : nullptr);
        });
  });
}
}  // namespace

std::pair<HeadlessGraphicsStatus, SharedGraphicsRegistry::Lease>
ClayHeadlessRendererAngle::AcquireGraphicsAndWait(
    std::chrono::milliseconds timeout) {
  if (on_headless_group_raster) {
    return {HeadlessGraphicsStatus::kIncompatibleExecutionDomain, nullptr};
  }
  // Like the desktop shared IO thread, this process service outlives Views.
  // It never waits on the GPU driver. Each device lives on its own Raster.
  static lynx::base::NoDestructor<fml::Thread> control("clay.graphics.control");
  if (control->GetTaskRunner()->RunsTasksOnCurrentThread()) {
    return {HeadlessGraphicsStatus::kIncompatibleExecutionDomain, nullptr};
  }
  static const auto registry = std::make_shared<SharedGraphicsRegistry>(
      [](const GraphicsKey& key, SharedGraphicsRegistry::Initialized done) {
        CreateEnvironmentAsync(key, control->GetTaskRunner(), std::move(done));
      });
  using Lease = SharedGraphicsRegistry::Lease;
  auto result = std::make_shared<std::promise<Lease>>();
  auto ready = result->get_future();
  registry->AcquireAsync(
      {GraphicsKey::Backend::kD3D11Hardware, GraphicsKey::Output::kHeadless,
       GraphicsKey::Renderer::kSkity},
      [result](Lease lease) { result->set_value(std::move(lease)); });
  if (ready.wait_for(timeout) != std::future_status::ready) {
    return {HeadlessGraphicsStatus::kWaitTimedOut, nullptr};
  }
  auto lease = ready.get();
  if (!lease) {
    return {HeadlessGraphicsStatus::kInitializationFailed, nullptr};
  }
  return {HeadlessGraphicsStatus::kSuccess, std::move(lease)};
}

ClayHeadlessRendererAngle::ClayHeadlessRendererAngle(
    ClayHeadlessEngine* engine, const ClayHardwareRendererConfig& config,
    SharedGraphicsRegistry::Lease lease)
    : ClayHeadlessRendererSharedImageGL(engine, config),
      lease_(std::move(lease)) {}

std::unique_ptr<ClayHeadlessRendererAngle>
ClayHeadlessRendererAngle::CreateShared(
    ClayHeadlessEngine* engine, const ClayHardwareRendererConfig& config,
    SharedGraphicsRegistry::Lease lease) {
  if (!config.sink_ref || !lease || lease->IsLost() ||
      !lease->environment().GetSharedGLContext()) {
    return nullptr;
  }
  auto renderer = std::unique_ptr<ClayHeadlessRendererAngle>(
      new ClayHeadlessRendererAngle(engine, config, std::move(lease)));
  return renderer->surface_accessor_ ? std::move(renderer) : nullptr;
}

SharedGLContext* ClayHeadlessRendererAngle::GetSharedGLContext() const {
  return lease_ ? lease_->environment().GetSharedGLContext() : nullptr;
}
#endif  // ENABLE_SKITY

GPUSurfaceGLDelegate::GLProcResolver
ClayHeadlessRendererAngle::GetGLProcResolver() const {
  return [](const char* name) -> void* {
    return reinterpret_cast<void*>(eglGetProcAddress(name));
  };
}

GLFBOInfo ClayHeadlessRendererAngle::GLContextFBO(
    GLFrameInfo frame_info) const {
  GLFBOInfo info = ClayHeadlessRendererSharedImageGL::GLContextFBO(frame_info);
  info.has_depth_stencil_attachment =
      info.fbo_id >= 0 && has_depth_stencil_attachment_;
  return info;
}

bool ClayHeadlessRendererAngle::MakeCurrent() {
#ifdef ENABLE_SKITY
  if (auto* shared = GetSharedGLContext()) {
    bool bound = shared->MakeCurrent();
    if (!bound && lease_->environment()
                      .GetRasterTaskRunner()
                      ->RunsTasksOnCurrentThread()) {
      lease_->MarkLost();
      eglReleaseThread();
    }
    return bound;
  }
#endif
  return surface_manager_->MakeCurrent();
}

bool ClayHeadlessRendererAngle::ClearCurrent() {
#ifdef ENABLE_SKITY
  if (auto* shared = GetSharedGLContext()) {
    return shared->ClearCurrent();
  }
#endif
  return surface_manager_->ClearContext();
}

int64_t ClayHeadlessRendererAngle::FBO(const ClayFrameInfo& frame_info) {
#ifdef ENABLE_SKITY
  if (lease_ && lease_->IsLost()) {
    return -1;
  }
#endif
  has_depth_stencil_attachment_ = false;
  const int64_t fbo_id = ClayHeadlessRendererSharedImageGL::FBO(frame_info);
  if (fbo_id < 0) {
    return fbo_id;
  }

  if (attachment_width_ != frame_info.width ||
      attachment_height_ != frame_info.height) {
    ClearDepthStencilAttachments();
    attachment_width_ = frame_info.width;
    attachment_height_ = frame_info.height;
  }

  // Drain only a bounded number of stale errors. A lost context must not
  // prevent the raster thread from making progress.
  for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {
  }

  GLint previous_fbo = 0;
  GLint previous_renderbuffer = 0;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous_fbo);
  glGetIntegerv(GL_RENDERBUFFER_BINDING, &previous_renderbuffer);

  glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(fbo_id));
  const bool allocate =
      depth_stencil_attachment_ == 0 && !depth_stencil_allocation_failed_;
  if (allocate) {
    glGenRenderbuffers(1, &depth_stencil_attachment_);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_stencil_attachment_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES,
                          frame_info.width, frame_info.height);
  }

  // FBOs are owned by shared image representations and can be recreated even
  // without a size change. Never infer attachment availability from an FBO id.
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                            GL_RENDERBUFFER, depth_stencil_attachment_);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                            GL_RENDERBUFFER, depth_stencil_attachment_);

  const GLenum framebuffer_status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  const GLenum gl_error = glGetError();

  has_depth_stencil_attachment_ = depth_stencil_attachment_ != 0 &&
                                  gl_error == GL_NO_ERROR &&
                                  framebuffer_status == GL_FRAMEBUFFER_COMPLETE;
  if (!has_depth_stencil_attachment_) {
    if (!depth_stencil_allocation_failed_) {
      FML_LOG(WARNING)
          << "Headless depth/stencil attachment unavailable; using offscreen "
             "rendering, GL error: "
          << gl_error << ", framebuffer status: " << framebuffer_status;
    }
    // Preserve the valid color target for Skity's offscreen fallback. An
    // incomplete attachment must not turn a recoverable allocation failure
    // into a failed frame acquisition.
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                              GL_RENDERBUFFER, 0);
    ClearDepthStencilAttachments();
    depth_stencil_allocation_failed_ = true;
  }

  const GLenum final_status = has_depth_stencil_attachment_
                                  ? framebuffer_status
                                  : glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindRenderbuffer(GL_RENDERBUFFER, previous_renderbuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, previous_fbo);

  return final_status == GL_FRAMEBUFFER_COMPLETE ? fbo_id : -1;
}

void ClayHeadlessRendererAngle::CleanupGPUResources() {
#ifdef ENABLE_SKITY
  if (lease_) {
    MakeCurrent();
  }
#endif
  ClayHeadlessRendererSharedImageGL::CleanupGPUResources();
  ClearDepthStencilAttachments();
}

void ClayHeadlessRendererAngle::ClearDepthStencilAttachments() {
  if (depth_stencil_attachment_ != 0) {
    glDeleteRenderbuffers(1, &depth_stencil_attachment_);
    depth_stencil_attachment_ = 0;
  }
  has_depth_stencil_attachment_ = false;
  depth_stencil_allocation_failed_ = false;
}

std::unique_ptr<ClayHeadlessRenderer> ClayHeadlessRenderer::CreateGL(
    ClayHeadlessEngine* engine, const ClayHardwareRendererConfig& config) {
  return std::make_unique<ClayHeadlessRendererAngle>(engine, config);
}

}  // namespace clay
