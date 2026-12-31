// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/lynx_adaptor/ui_delegate_clay.h"

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "build/build_config.h"
#include "clay/fml/logging.h"
#include "clay/gfx/shared_image/shared_image_sink.h"
#include "clay/lynx_adaptor/fragment_view_host.h"
#include "clay/lynx_adaptor/layout_context_clay.h"
#include "clay/lynx_adaptor/painting_context_clay.h"
#include "clay/lynx_adaptor/perf_controller_clay.h"
#include "clay/lynx_adaptor/prop_bundle_impl.h"
#include "clay/shell/common/platform_view.h"
#include "clay/ui/common/attribute_utils.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/component/view_context.h"
#include "clay/ui/resource/font_collection.h"
#include "core/services/timing_handler/timing.h"
#include "core/template_bundle/template_codec/binary_decoder/page_config.h"

namespace lynx {
namespace tasm {

UIDelegateClay::UIDelegateClay(
    clay::ViewContext* view_context,
    std::unique_ptr<lynx::runtime::NativeModuleFactory> module_factory,
    std::shared_ptr<base::VSyncMonitorPlatformImpl> vsync_monitor_platform_impl,
    ClayFragmentPaintingContextFactory fragment_painting_context_factory)
    : view_context_(view_context),
      module_factory_(std::move(module_factory)),
      vsync_monitor_platform_impl_(std::move(vsync_monitor_platform_impl)),
      fragment_painting_context_factory_(fragment_painting_context_factory) {
  event_dispatcher_ = std::make_unique<clay::LynxEventDispatcher>();
  view_context->SetEventDelegate(event_dispatcher_.get());
}

UIDelegateClay::~UIDelegateClay() {
  if (view_context_->GetPageView() &&
      view_context_->GetPageView()->GetEventDelegate() ==
          this->event_dispatcher_.get()) {
    view_context_->SetEventDelegate(nullptr);
  }
}

void* UIDelegateClay::GetPlatformViewSharedImageSink() {
  auto* view = platform_view_.get();
  return view ? view->GetAttachedSharedImageSink().get() : nullptr;
}

void UIDelegateClay::SetAudioDownstreamCallback(AudioFrameCallback callback,
                                                bool replace_playback) {
  if (view_context_) {
    view_context_->SetAudioDownstreamCallback(std::move(callback),
                                              replace_playback);
  }
}

void* UIDelegateClay::GetCanvasNativeApp() {
  return view_context_ ? view_context_->GetCanvasNativeApp() : nullptr;
}

void UIDelegateClay::PreloadFont(const std::string& font_family,
                                 const std::string& src, bool sync) {
  auto* page = view_context_ ? view_context_->GetPageView() : nullptr;
  if (!page) {
    return;
  }
  clay::FontCollection::Instance()->PreLoadFontOnMem(
      page->GetTaskRunner(), page->GetTaskRunners().GetIOTaskRunner(),
      page->GetResourceLoaderIntercept(), page->GetServiceManager(),
      font_family, {src}, sync);
}

void UIDelegateClay::SetFragmentPaintingContextFactory(
    ClayFragmentPaintingContextFactory factory) {
  fragment_painting_context_factory_ = factory;
}

std::unique_ptr<PaintingCtxPlatformImpl>
UIDelegateClay::CreatePaintingContext() {
#ifdef ENABLE_SKITY
  fragment_host_.reset();
  if (fragment_painting_context_factory_) {
    painting_context_ = nullptr;
    auto host = CreateFragmentViewHost(view_context_);
    fragment_host_ = host;
    return fragment_painting_context_factory_(
        std::move(host), CreateRecordedPageClay(*view_context_->GetPageView()));
  }
#endif
  auto painting_context = std::make_unique<PaintingContextClay>(view_context_);
#if ENABLE_CLAY_INSPECTOR
  auto ref = std::static_pointer_cast<PaintingContextClayRef>(
      painting_context->GetPlatformRef());
  ref->BindCompositingSource(view_context_->weak_from_this(),
                             compositing_host_query_);
#endif
  painting_context_ = painting_context.get();
  return painting_context;
}

std::unique_ptr<LayoutCtxPlatformImpl> UIDelegateClay::CreateLayoutContext() {
  auto layout_context = std::make_unique<LayoutContextClay>(view_context_);
  layout_context_ = layout_context.get();
  return layout_context;
}

std::unique_ptr<PropBundleCreator> UIDelegateClay::CreatePropBundleCreator() {
  return std::make_unique<PropBundleCreatorClay>();
}

std::unique_ptr<runtime::NativeModuleFactory>
UIDelegateClay::GetCustomModuleFactory() {
  return std::move(module_factory_);
}

bool UIDelegateClay::UsesLogicalPixels() const {
  return view_context_ && view_context_->UsesLogicalPixels();
}

double UIDelegateClay::GetScreenScaleFactor() const {
  auto page_view = view_context_->GetPageView();
  return page_view ? page_view->DevicePixelRatio() : 1.0;
}

void UIDelegateClay::OnLynxCreate(
    const std::shared_ptr<shell::ListEngineProxy>& list_engine_proxy,
    const std::shared_ptr<shell::LynxEngineProxy>& engine_proxy,
    const std::shared_ptr<shell::LynxRuntimeProxy>& runtime_proxy,
    const std::shared_ptr<shell::LynxLayoutProxy>& layout_proxy,
    const std::shared_ptr<shell::PerfControllerProxy>& perf_controller_proxy,
    const std::shared_ptr<shell::EventTrackerProxy>& event_tracker_proxy,
    const std::shared_ptr<pub::LynxResourceLoader>& resource_loader,
    const fml::RefPtr<fml::TaskRunner>& ui_task_runner,
    const fml::RefPtr<fml::TaskRunner>& layout_task_runner, int32_t instance_id,
    bool is_embedded_mode) {
  PerfControllerClay::UIMemoryReader read_ui_memory;

  // Register the UI memory reader on desktop first. Extend collection to
  // mobile once the desktop path is stable.
#if defined(ENABLE_SKITY) && (defined(OS_MAC) || defined(OS_WIN))
  const auto weak_delegate = GetWeakFlag();
  read_ui_memory = [weak_delegate](const PerfControllerClay& controller)
      -> std::optional<UIMemoryUsageByTag> {
    const auto flag = weak_delegate.lock();
    if (!flag) {
      return std::nullopt;
    }
    auto* delegate = static_cast<UIDelegateClay*>(flag->ui_delegate);
    // The delegate can be reused with a new shell.
    if (delegate->perf_controller_.get() != &controller) {
      return std::nullopt;
    }
    return delegate->view_context_->GetViewMemoryUsageByTag();
  };
#endif
  perf_controller_ = std::make_shared<PerfControllerClay>(
      perf_controller_proxy, instance_id, std::move(read_ui_memory));
  if (platform_enable_fluency_monitor_.has_value()) {
    perf_controller_->SetEnableFluencyMonitor(
        platform_enable_fluency_monitor_.value());
  }
  if (painting_context_) {
    painting_context_->SetListEngineProxy(list_engine_proxy);
    painting_context_->SetEngineProxy(engine_proxy);
    painting_context_->SetRuntimeProxy(runtime_proxy);
    auto ref = painting_context_->GetPlatformRef();
    if (ref) {
      auto* painting_context_ref =
          static_cast<PaintingContextClayRef*>(ref.get());
      painting_context_ref->SetPerfController(perf_controller_);
    }
  }
  if (auto host = fragment_host_.lock()) {
    host->BindProxies(list_engine_proxy, engine_proxy, runtime_proxy,
                      perf_controller_);
  }
  if (layout_context_) {
    layout_context_->SetEngineProxy(engine_proxy);
    layout_context_->SetLayoutProxy(layout_proxy);
  }
  if (event_dispatcher_) {
    event_dispatcher_->SetEngineProxy(engine_proxy);
    event_dispatcher_->SetRuntimeProxy(runtime_proxy);
    event_dispatcher_->SetPerfController(perf_controller_);
  }
  if (event_tracker_proxy) {
    event_tracker_proxy->UpdateGenericInfo(instance_id, "renderer_type",
                                           "clay");
  }
}

void UIDelegateClay::SetEnableFluencyMonitor(bool enable) {
  platform_enable_fluency_monitor_ = enable;
  if (perf_controller_) {
    perf_controller_->SetEnableFluencyMonitor(enable);
  }
}

void UIDelegateClay::TakeSnapshot(
    size_t max_width, size_t max_height, int quality, const std::string& format,
    float screen_scale_factor,
    const lynx::fml::RefPtr<lynx::fml::TaskRunner>& screenshot_runner,
    TakeSnapshotCompletedCallback callback) {
  auto page_view = view_context_->GetPageView();
  if (!page_view) {
    return;
  }
  const bool uses_logical_pixels = view_context_->UsesLogicalPixels();
  clay::ScreenshotRequest request;
  request.max_width_ = max_width;
  request.max_height_ = max_height;
  request.quality_ = quality;
  request.type_ =
      format == "png" ? clay::ScreenshotType::PNG : clay::ScreenshotType::JPEG;
  request.format_ = format;
  request.task_runner_ = screenshot_runner;
  request.screen_scale_factor_ = screen_scale_factor;
  request.is_sync_ = false;
  request.callback_ =
      [callback = std::move(callback), screenshot_runner, uses_logical_pixels](
          clay::GrDataPtr data, const clay::ScreenMetadata& metadata) {
        screenshot_runner->PostTask([data = std::move(data), metadata,
                                     uses_logical_pixels,
                                     callback = std::move(callback)] {
          float timestamp =
              std::chrono::steady_clock::now().time_since_epoch().count();
          std::string base64_str =
              std::string(static_cast<const char*>(DATA_GET_DATA(data)),
                          DATA_GET_SIZE(data));
          float device_width = metadata.device_width_;
          float device_height = metadata.device_height_;
          float page_scale_factor = metadata.page_scale_factor_;
          if (uses_logical_pixels) {
            const float dpr =
                (std::isfinite(page_scale_factor) && page_scale_factor > 0.f)
                    ? page_scale_factor
                    : 1.f;
            device_width /= dpr;
            device_height /= dpr;
            page_scale_factor = 1.f;
          }
          callback(std::move(base64_str), timestamp, device_width,
                   device_height, page_scale_factor);
        });
      };
  page_view->TakeScreenshotHardware(request);
}

int UIDelegateClay::GetNodeForLocation(int x, int y) {
  return view_context_->GetViewIdForLocation(x, y);
}

std::vector<float> UIDelegateClay::GetTransformValue(
    int id, const std::vector<float>& pad_border_margin_layout) {
  std::vector<float> res(32, 0);
  // res is std::vector<float>(32 ,0) passed by lynx
  clay::BaseView* current_view = view_context_->GetViewById(id);
  if (current_view == nullptr) {
    return std::vector<float>();
  }

  clay::TransOffset arr;

  // Returns the coordinates of the four types of boxes
  // - border-box:
  // That is, the width and height of the view set by the front-end, including
  // content, padding, border, corresponding to the real rendering view
  // - content-box: border-box with border and padding width and height removed
  // - padding-box: border-box without the padding width and height of the box
  // - margin-box: border-box plus margin box
  for (int i = 0; i < 4; i++) {
    if (i == 0) {
      current_view->GetTransformValue(
          pad_border_margin_layout[BoxModelOffset::PAD_LEFT] +
              pad_border_margin_layout[BoxModelOffset::BORDER_LEFT] +
              pad_border_margin_layout[BoxModelOffset::LAYOUT_LEFT],
          -pad_border_margin_layout[BoxModelOffset::PAD_RIGHT] -
              pad_border_margin_layout[BoxModelOffset::BORDER_RIGHT] -
              pad_border_margin_layout[BoxModelOffset::LAYOUT_RIGHT],
          pad_border_margin_layout[BoxModelOffset::PAD_TOP] +
              pad_border_margin_layout[BoxModelOffset::BORDER_TOP] +
              pad_border_margin_layout[BoxModelOffset::LAYOUT_TOP],
          -pad_border_margin_layout[BoxModelOffset::PAD_BOTTOM] -
              pad_border_margin_layout[BoxModelOffset::BORDER_BOTTOM] -
              pad_border_margin_layout[BoxModelOffset::LAYOUT_BOTTOM],
          arr);
    } else if (i == 1) {
      current_view->GetTransformValue(
          pad_border_margin_layout[BoxModelOffset::BORDER_LEFT] +
              pad_border_margin_layout[BoxModelOffset::LAYOUT_LEFT],
          -pad_border_margin_layout[BoxModelOffset::BORDER_RIGHT] -
              pad_border_margin_layout[BoxModelOffset::LAYOUT_RIGHT],
          pad_border_margin_layout[BoxModelOffset::BORDER_TOP] +
              pad_border_margin_layout[BoxModelOffset::LAYOUT_TOP],
          -pad_border_margin_layout[BoxModelOffset::BORDER_BOTTOM] -
              pad_border_margin_layout[BoxModelOffset::LAYOUT_BOTTOM],
          arr);
    } else if (i == 2) {
      current_view->GetTransformValue(
          pad_border_margin_layout[BoxModelOffset::LAYOUT_LEFT],
          -pad_border_margin_layout[BoxModelOffset::LAYOUT_RIGHT],
          pad_border_margin_layout[BoxModelOffset::LAYOUT_TOP],
          -pad_border_margin_layout[BoxModelOffset::LAYOUT_BOTTOM], arr);
    } else {
      current_view->GetTransformValue(
          -pad_border_margin_layout[BoxModelOffset::MARGIN_LEFT] +
              pad_border_margin_layout[BoxModelOffset::LAYOUT_LEFT],
          pad_border_margin_layout[BoxModelOffset::MARGIN_RIGHT] -
              pad_border_margin_layout[BoxModelOffset::LAYOUT_RIGHT],
          -pad_border_margin_layout[BoxModelOffset::MARGIN_TOP] +
              pad_border_margin_layout[BoxModelOffset::LAYOUT_TOP],
          pad_border_margin_layout[BoxModelOffset::MARGIN_BOTTOM] -
              pad_border_margin_layout[BoxModelOffset::LAYOUT_BOTTOM],
          arr);
    }
    res[i * 8] = arr.left_top[0];
    res[i * 8 + 1] = arr.left_top[1];
    res[i * 8 + 2] = arr.right_top[0];
    res[i * 8 + 3] = arr.right_top[1];
    res[i * 8 + 4] = arr.right_bottom[0];
    res[i * 8 + 5] = arr.right_bottom[1];
    res[i * 8 + 6] = arr.left_bottom[0];
    res[i * 8 + 7] = arr.left_bottom[1];
  }

  return res;
}

void UIDelegateClay::OnPageChanged(bool) {
  if (perf_controller_) {
    perf_controller_->ScheduleUIMemoryCollection();
  }
}

void UIDelegateClay::OnPageConfigDecoded(
    const std::shared_ptr<PageConfig>& config) {
  if (auto* page_view = view_context_->GetPageView()) {
    page_view->SetEnableMultiTouch(config->GetEnableMultiTouch());
    event_dispatcher_->SetEnableMultiTouch(config->GetEnableMultiTouch());
    view_context_->SetEnableSyncXElementRegistry(
        config->GetSyncXElementRegistry());
    page_view->SetAlignMouseEventWithW3C(config->GetAlignMouseEventWithW3C());
    page_view->SetEnablePointerEvents(config->GetEnableEventHandleRefactor());
    page_view->SetEnableMouseDragScroll(config->GetEnableMouseDragScroll());
    // Set exposure props.
    int observer_frame_rate = config->GetObserverFrameRate();
    bool enable_exposure_ui_margin = config->GetEnableExposureUIMargin();
    FML_DLOG(INFO)
        << "UIDelegateClay::OnPageConfigDecoded observer_frame_rate: "
        << observer_frame_rate;
    FML_DLOG(INFO)
        << "UIDelegateClay::OnPageConfigDecoded enable_exposure_ui_margin: "
        << enable_exposure_ui_margin;
    page_view->SetExposureProps(observer_frame_rate, enable_exposure_ui_margin);

    // Set tap slop.
    float tap_slop = clay::attribute_utils::ToPxWithDisplayMetrics(
        config->GetTapSlop(), page_view);
    if (tap_slop > 0) {
      FML_DLOG(INFO) << "UIDelegateClay::OnPageConfigDecoded tap_slop: "
                     << tap_slop;
      page_view->SetTapSlop(tap_slop);
    }
    // Set long press duration.
    int32_t long_press_duration = config->GetLongPressDuration();
    if (long_press_duration > 0) {
      FML_DLOG(INFO)
          << "UIDelegateClay::OnPageConfigDecoded long_press_duration: "
          << long_press_duration;
      page_view->SetLongPressDuration(long_press_duration);
    }

    // Set event through.
    if (config->GetEnableEventThrough()) {
      FML_DLOG(INFO)
          << "UIDelegateClay::OnPageConfigDecoded enable_event_through: "
          << config->GetEnableEventThrough();
      page_view->SetEventThrough(config->GetEnableEventThrough());
    }

    // Set scroll fluency monitor.
    double page_config_probability = config->GetEnableScrollFluencyMonitor();
    FML_DLOG(INFO)
        << "UIDelegateClay::OnPageConfigDecoded enable_scroll_fluency_monitor: "
        << page_config_probability;
    perf_controller_->SetPageConfigProbability(page_config_probability);
#ifdef ENABLE_ACCESSIBILITY
    // Set accessibility enabled.
    FML_DLOG(INFO)
        << "UIDelegateClay::OnPageConfigDecoded enable_accessibility_element: "
        << config->GetEnableAccessibilityElement();
    page_view->SetPageEnableAccessibilityElement(
        config->GetEnableAccessibilityElement());
#endif

    // TODO: Consider whether clay should set DefaultOverflowVisible from page
    // config. In clay, this value has been true since the beginning. But before
    // lynx sdk version 2.0, it was false in page config. If clay sets this
    // value from page config, old templates will break their overflow
    // behaviors.
  }
}

}  // namespace tasm
}  // namespace lynx
