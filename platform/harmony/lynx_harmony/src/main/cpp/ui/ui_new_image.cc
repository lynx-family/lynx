// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_new_image.h"

#include <deviceinfo.h>
#include <native_drawing/drawing_color_filter.h>

#include <cmath>
#include <string_view>
#include <utility>

#include "base/include/float_comparison.h"
#include "base/include/string/string_number_convert.h"
#include "base/trace/native/trace_event.h"
#include "core/base/harmony/harmony_trace_event_def.h"
#include "core/renderer/css/css_color.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/dom/lynx_get_ui_result.h"
#include "core/renderer/utils/lynx_env.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_context.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/image_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/lynx_image_config.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/lynx_image_constants.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/lynx_image_helper.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_unit_utils.h"

namespace lynx {
namespace tasm {
namespace harmony {

namespace {
constexpr int32_t kImageMatrixMinApiVersion = 21;

bool SupportsImageMatrix() {
  static const bool kSupportsImageMatrix =
      OH_GetSdkApiVersion() >= kImageMatrixMinApiVersion;
  return kSupportsImageMatrix;
}

struct ImageAlignment {
  std::string_view mode;
  float x;
  float y;
};

const ImageAlignment* GetImageAlignment(std::string_view mode) {
  static constexpr ImageAlignment kAlignments[] = {
      {image::kModeCenter, 0.5f, 0.5f},    {image::kModeTop, 0.5f, 0.f},
      {image::kModeBottom, 0.5f, 1.f},     {image::kModeLeft, 0.f, 0.5f},
      {image::kModeRight, 1.f, 0.5f},      {image::kModeTopLeft, 0.f, 0.f},
      {image::kModeTopRight, 1.f, 0.f},    {image::kModeBottomLeft, 0.f, 1.f},
      {image::kModeBottomRight, 1.f, 1.f},
  };
  for (const auto& alignment : kAlignments) {
    if (alignment.mode == mode) {
      return &alignment;
    }
  }
  return nullptr;
}

class SvgResourceFetcherImpl final : public SvgResourceFetcher {
 public:
  explicit SvgResourceFetcherImpl(
      std::shared_ptr<pub::LynxResourceLoader> resource_loader)
      : resource_loader_(std::move(resource_loader)) {}

  void Fetch(const std::string& source,
             SvgResourceCompletionCallback completion) override {
    if (!resource_loader_) {
      LOGE("SVG resource loader is unavailable.");
      return;
    }
    auto request =
        pub::LynxResourceRequest{source, pub::LynxResourceType::kSvg};
    resource_loader_->LoadResource(
        request, [completion = std::move(completion)](
                     pub::LynxResourceResponse& response) mutable {
          completion(response.err_code, response.err_msg,
                     std::move(response.data));
        });
  }

 private:
  std::shared_ptr<pub::LynxResourceLoader> resource_loader_;
};

bool IsSvgSource(const std::string& source) {
  if (base::BeginsWith(source, "data:image/svg+xml;base64,")) {
    return true;
  }
  std::string_view path(source);
  path = path.substr(0, path.find_first_of("?#"));
  return base::EndsWithIgnoreSourceCase(path, ".svg");
}
}  // namespace

int64_t UINewImage::GetMemoryUsageBytes() const {
  return AddMemoryUsageBytes(
      UIBase::GetMemoryUsageBytes(),
      EstimateRasterMemoryUsageBytes(image_width_, image_height_));
}

using ImagePropSetter = void (UINewImage::*)(const lepus::Value& value);
std::unordered_map<std::string, ImagePropSetter> UINewImage::prop_setters_ = {
    {"src", &UINewImage::UpdateImageSource},
    {"mode", &UINewImage::UpdateImageMode},
    {"auto-size", &UINewImage::UpdateAutoSize},
    {"blur-radius", &UINewImage::UpdateBlurRadius},
    {"downsampling", &UINewImage::UpdateDownsampling},
    {"not-cache-to-memory", &UINewImage::UpdateNotCacheToMemory},
    {"defer-src-invalidation", &UINewImage::UpdateDeferSrcInvalidation},
    {"additional-custom-info", &UINewImage::UpdateAdditionalCustomInfo},
    {"placeholder", &UINewImage::UpdatePlaceholder},
    {"tint-color", &UINewImage::UpdateTintColor},
    {"drop-shadow", &UINewImage::UpdateDropShadow},
    {"cap-insets", &UINewImage::UpdateCapInsets},
    {"cap-insets-scale", &UINewImage::UpdateCapInsetScale},
    {"autoplay", &UINewImage::UpdateAutoPlay},
    {"loop-count", &UINewImage::UpdateLoopCount},
    {"enable-report-info", &UINewImage::UpdateEnableReportInfo}};

std::unordered_map<std::string, UINewImage::UIMethod>
    UINewImage::image_ui_method_map_ = {
        {"startAnimate", &UINewImage::StartAnimation},
        {"pauseAnimation", &UINewImage::PauseAnimation},
        {"stopAnimation", &UINewImage::StopAnimation},
        {"resumeAnimation", &UINewImage::ResumeAnimation}};

void UINewImage::OnPropUpdate(const std::string& name,
                              const lepus::Value& value) {
  UIBase::OnPropUpdate(name, value);
  if (auto it = prop_setters_.find(name); it != prop_setters_.end()) {
    ImagePropSetter setter = it->second;
    (this->*setter)(value);
  }
}

void UINewImage::OnDrawBehind(OH_Drawing_Canvas* canvas,
                              ArkUI_NodeHandle node) {
  if (DrawNode() != Node()) {
    // draw background in draw-node
    return;
  }
  auto padding = NodeManager::Instance().GetAttribute(Node(), NODE_PADDING);
  float left = padding->value[3].f32;
  float top = padding->value[0].f32;
  if (base::IsZero(left) && base::IsZero(top)) {
    return UIBase::OnDrawBehind(canvas, node);
  }
  OH_Drawing_CanvasSave(canvas);
  OH_Drawing_CanvasTranslate(canvas, -left * context_->ScaledDensity(),
                             -top * context_->ScaledDensity());
  UIBase::OnDrawBehind(canvas, node);
  OH_Drawing_CanvasRestore(canvas);
}

void UINewImage::OnOverlayDraw(OH_Drawing_Canvas* canvas,
                               ArkUI_NodeHandle node) {
  if (node == Node() && svg_image_loader_) {
    svg_image_loader_->Render(canvas);
  }
  UIBase::OnOverlayDraw(canvas, node);
}

void UINewImage::OnImageLoadSuccess(float image_width, float image_height) {
  image_width_ = image_width;
  image_height_ = image_height;
  UpdateImageMatrix();
  if (context_) {
    context_->PostTaskOnUIThread([weak_self = weak_from_this()] {
      auto self = weak_self.lock();
      if (!self) {
        return;
      }
      auto image = std::static_pointer_cast<UINewImage>(self);
      image->AutoSizeIfNeeded();
      image->NotifyInvalidationObserver();
    });

    if ((event_flags_ & image::kFlagImageLoadEvent) != 0 &&
        !enable_report_info_) {
      auto dict = lepus::Dictionary::Create();
      dict->SetValue(image::kLoadEventImageHeight, image_height_);
      dict->SetValue(image::kLoadEventImageWidth, image_width_);
      CustomEvent event{Sign(), image::kLoadEventName, "detail",
                        lepus_value(dict)};
      SendImageResult(event);
    }
  }
}

void UINewImage::OnImageMonitorInfo(const ImageMonitorInfo& data) {
  std::string final_src = redirected_src_.empty() ? src_ : redirected_src_;
  if (enable_image_load_callback_ &&
      base::BeginsWith(final_src, image::kHttpPrefix)) {
    // Report image monitoring information to the native side
    auto image_info = lepus::Dictionary::Create();
    image_info->SetValue("type",
                         static_cast<int32_t>(pub::LynxResourceType::kImage));
    image_info->SetValue("src", final_src);
    image_info->SetValue("loadStart", data.load_start);
    image_info->SetValue("loadFinish", data.load_finish);
    image_info->SetValue("cost", data.load_finish - data.load_start);
    image_info->SetValue(image::kLoadEventImageHeight, image_height_);
    image_info->SetValue(image::kLoadEventImageWidth, image_width_);
    image_info->SetValue("viewWidth", width_);
    image_info->SetValue("viewHeight", height_);
    image_info->SetValue("origin", static_cast<int32_t>(data.origin));
    UIBase::OnResourceLoadCallback(lepus_value(image_info));
  }
  if (context_) {
    // Report image monitoring information to the frontend
    if ((event_flags_ & image::kFlagImageLoadEvent) != 0 &&
        enable_report_info_) {
      auto dict = lepus::Dictionary::Create();
      dict->SetValue("src", final_src);
      dict->SetValue(image::kLoadEventImageHeight, image_height_);
      dict->SetValue(image::kLoadEventImageWidth, image_width_);
      dict->SetValue("view_height", height_);
      dict->SetValue("view_width", width_);
      dict->SetValue("memory_cost", image_height_ * image_width_ * 4);
      dict->SetValue("load_start", data.load_start);
      dict->SetValue("load_finish", data.load_finish);
      dict->SetValue("cost", data.load_finish - data.load_start);
      dict->SetValue("origin", static_cast<int32_t>(data.origin));
      CustomEvent event{Sign(), image::kLoadEventName, "detail",
                        lepus_value(dict)};
      SendImageResult(event);
    }
  }
}

void UINewImage::OnImageLoadFailure(int error_code,
                                    const std::string& error_msg) {
  LOGE("Load image failed error_code: " << error_code
                                        << ", error_msg: " << error_msg);
  std::string final_src = redirected_src_.empty() ? src_ : redirected_src_;
  if (enable_image_load_callback_ &&
      base::BeginsWith(final_src, image::kHttpPrefix)) {
    auto image_info = lepus::Dictionary::Create();
    image_info->SetValue("type",
                         static_cast<int32_t>(pub::LynxResourceType::kImage));
    image_info->SetValue("src", final_src);
    image_info->SetValue("errCode", error_code);
    image_info->SetValue("errMsg", error_msg);
    UIBase::OnResourceLoadCallback(lepus_value(image_info));
  }

  if ((event_flags_ & image::kFlagImageErrorEvent) != 0 && context_ &&
      has_src_) {
    auto dict = lepus::Dictionary::Create();
    dict->SetValue(image::kErrorEventCode, error_code);
    dict->SetValue(image::kErrorEventMsg, error_msg);
    CustomEvent event{Sign(), image::kErrorEventName, "detail",
                      lepus_value(dict)};
    SendImageResult(event);
  }
}

void UINewImage::OnAnimationStart() {
  if ((event_flags_ & image::kFlagImageStartPlayEvent) != 0) {
    CustomEvent event{Sign(), image::kStartPlayEventName, "detail",
                      lepus_value()};
    context_->SendEvent(event);
  }
}

void UINewImage::OnAnimationRepeat() {
  if ((event_flags_ & image::kFlagImageCurrentLoopEvent) != 0) {
    CustomEvent event{Sign(), image::kCurrentLoopEventName, "detail",
                      lepus_value()};
    context_->SendEvent(event);
  }
}

void UINewImage::OnAnimationFinish() {
  if ((event_flags_ & image::kFlagImageFinalLoopEvent) != 0) {
    CustomEvent event{Sign(), image::kFinalLoopEventName, "detail",
                      lepus_value()};
    context_->SendEvent(event);
  }
}

UIBase* UINewImage::Make(LynxContext* context, int sign,
                         const std::string& tag) {
  if (!UIOwner::image_service) {
    LOGE("Register LynxImageService before creating an image element.");
    return nullptr;
  }
  return new UINewImage(context, sign, tag);
}

UINewImage::UINewImage(LynxContext* context, int sign, const std::string& tag)
    : UIBase(context, ARKUI_NODE_UNDEFINED, sign, tag),
      mode_(image::kModeScaleToFill) {
  image_node_ = UIOwner::image_service->CreateImageNode();
  InitNode(image_node_->GetNodeHandle());
  InitAccessibilityAttrs(LynxAccessibilityMode::kEnable, "image");

  if (context_->GetUIOwner()) {
    LynxImageConfig* config = context_->GetUIOwner()->GetLynxImageConfig();
    if (config) {
      enable_image_load_callback_ = config->GetEnableImageLoadCallback();
      enable_redirect_url_ = config->GetEnableRedirectUrl();
      default_downsampling_ = config->GetEnableDownsampling();
      downsampling_ = default_downsampling_;
    }
  }
}

ArkUI_ObjectFit UINewImage::ConvertMode(const std::string& mode) {
  if (mode == image::kModeAspectFit || mode == image::kModeWidthFix ||
      mode == image::kModeHeightFix) {
    return ARKUI_OBJECT_FIT_CONTAIN;
  }
  if (mode == image::kModeAspectFill) {
    return ARKUI_OBJECT_FIT_COVER;
  }
  if (GetImageAlignment(mode)) {
    return SupportsImageMatrix() ? ARKUI_OBJECT_FIT_NONE_MATRIX
                                 : ARKUI_OBJECT_FIT_NONE;
  }
  return ARKUI_OBJECT_FIT_FILL;
}

void UINewImage::UpdateImageSource(const lepus::Value& value) {
  const auto& value_str = value.StdString();
  if (src_ != value_str) {
    last_image_result_.reset();
    src_ = value_str;
    redirected_src_.clear();
    dirty_flags_ |= image::kFlagSrcChanged;
  }
}

void UINewImage::UpdateImageMode(const lepus::Value& value) {
  const auto& value_str = value.StdString();
  if (mode_ != value_str) {
    mode_ = value_str;
    dirty_flags_ |= image::kFlagSrcChanged;
  }
}

void UINewImage::UpdateLayout(float left, float top, float width, float height,
                              const float* paddings, const float* margins,
                              const float* sticky, float max_height,
                              uint32_t node_index) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_IMAGE_UPDATE_LAYOUT);
  UIBase::UpdateLayout(left, top, width, height, paddings, margins, sticky,
                       max_height, node_index);
  if (background_drawable_) {
    padding_top_ = background_drawable_->GetBorderTopWidth() + padding_top_;
    padding_left_ = background_drawable_->GetBorderLeftWidth() + padding_left_;
    padding_bottom_ =
        background_drawable_->GetBorderBottomWidth() + padding_bottom_;
    padding_right_ =
        background_drawable_->GetBorderRightWidth() + padding_right_;
  }
  if (image_padding_top_ != padding_top_) {
    image_padding_top_ = padding_top_;
    dirty_flags_ |= image::kFlagPaddingChanged;
  }
  if (image_padding_left_ != padding_left_) {
    image_padding_left_ = padding_left_;
    dirty_flags_ |= image::kFlagPaddingChanged;
  }
  if (image_padding_right_ != padding_right_) {
    image_padding_right_ = padding_right_;
    dirty_flags_ |= image::kFlagPaddingChanged;
  }
  if (image_padding_bottom_ != padding_bottom_) {
    image_padding_bottom_ = padding_bottom_;
    dirty_flags_ |= image::kFlagPaddingChanged;
  }

  if (image_view_width_ != width) {
    image_view_width_ = width;
    dirty_flags_ |= image::kFlagFrameSizeChanged;
  }
  if (image_view_height_ != height) {
    image_view_height_ = height;
    dirty_flags_ |= image::kFlagFrameSizeChanged;
  }
  UpdateImageMatrix();
}

UINewImage::~UINewImage() {
  Destroy();
  image_node_.reset();
  // Released by image_node_, shouldn't invoke DisposeNode again
  node_ = nullptr;
  if (color_filter_) {
    OH_Drawing_ColorFilterDestroy(color_filter_);
  }
}

bool UINewImage::UsesAutoSize() const {
  // Fixed modes reuse auto-size; callers should specify only the fixed
  // dimension.
  return auto_size_ || mode_ == image::kModeWidthFix ||
         mode_ == image::kModeHeightFix;
}

void UINewImage::AutoSizeIfNeeded() {
  if (image_width_ == 0.f || image_height_ == 0 || !UsesAutoSize()) {
    return;
  }
  context_->FindShadowNodeAndRunTask(
      Sign(), [auto_size = UsesAutoSize(), image_width = image_width_,
               image_height = image_height_, width = width_,
               height = height_](ShadowNode* shadow_node) {
        if (!shadow_node) {
          return;
        }
        const std::string tag = shadow_node->Tag();
        if (tag != "image" && tag != "filter-image") {
          return;
        }
        auto* image_shadow_node = static_cast<ImageShadowNode*>(shadow_node);
        image_shadow_node->JustSize(auto_size, image_width, image_height, width,
                                    height);
      });
}

void UINewImage::UpdateAutoSize(const lepus::Value& value) {
  auto_size_ = value.Bool();
}

void UINewImage::UpdateBlurRadius(const lepus::Value& value) {
  CSSStringParser parser = CSSStringParser::FromLepusString(value, {});
  CSSValue radius;
  parser.ParseLengthTo(radius);
  if (!radius.IsEmpty()) {
    NodeManager::Instance().SetAttributeWithNumberValue(
        Node(), NODE_BLUR, radius.AsNumber() * context_->ScaledDensity());
  }
}

void UINewImage::InitAnimationListener() {
  std::weak_ptr weak_self = std::static_pointer_cast<AnimationListener>(
      std::static_pointer_cast<UINewImage>(shared_from_this()));
  image_node_->InitAnimationListener(weak_self);
}

void UINewImage::StartAnimation(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  image_node_->StartAnimation();
  callback(LynxGetUIResult::SUCCESS, lepus_value(""));
}

void UINewImage::StopAnimation(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  image_node_->StopAnimation();
  callback(LynxGetUIResult::SUCCESS, lepus_value(""));
}

void UINewImage::PauseAnimation(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  image_node_->PauseAnimation();
  callback(LynxGetUIResult::SUCCESS, lepus_value(""));
}

void UINewImage::ResumeAnimation(
    const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  image_node_->ResumeAnimation();
  callback(LynxGetUIResult::SUCCESS, lepus_value(""));
}

// This interface is primarily used to satisfy scenarios where the native side
// needs to intercept, process, or transform the image URL before the actual
// loading begins.
void UINewImage::LoadImageWithTransform(const std::string& url,
                                        const std::string& placeholder) {
  if (enable_redirect_url_ && base::BeginsWith(url, image::kHttpPrefix)) {
    auto resource_loader = context_->GetResourceLoader();
    if (!resource_loader) {
      return;
    }
    auto request = pub::LynxResourceRequest{url, pub::LynxResourceType::kImage};
    resource_loader->ShouldRedirectUrlAsync(
        request, [weak_self = weak_from_this(), url,
                  placeholder](pub::LynxPathResponse& response) {
          auto self = weak_self.lock();
          if (!self) {
            return;
          }
          auto ui_image = std::static_pointer_cast<UINewImage>(self);
          if (ui_image->src_ == url) {
            std::string image_url = url;
            if (!response.path.empty()) {
              ui_image->redirected_src_ = response.path;
              image_url = response.path;
            }
            ui_image->LoadImageFromService(image_url, placeholder,
                                           std::move(response.image_options));
          }
        });
  } else {
    LoadImageFromService(url, placeholder);
  }
}

bool UINewImage::LoadImage() {
  // When using a processor, the view size is used as the cache key.
  // Requests can be deferred until the size is available to avoid the processor
  // returning an empty pixelmap.
  if (effect_flags_ != 0 && (width_ <= 0 || height_ <= 0) && !UsesAutoSize()) {
    LOGE("LoadImage empty size, src: " << src_);
    return true;
  }
  if (SkipRedirection()) {
    LoadImageWithTransform(src_, placeholder_);
    return true;
  }

  // Guard against synchronous destruction. During the synchronous call to the
  // ArkTS function ShouldRedirectUrl, an UpdateMetaData operation might be
  // inserted, causing the current UIImage instance to be destroyed.
  auto weak_self = weak_from_this();
  std::string final_src =
      LynxImageHelper::GetRedirectUrl(src_, context_->GetResourceLoader());
  if (weak_self.expired()) {
    LOGE(
        "UIImage was destroyed during the first synchronous ArkTS call to "
        "ShouldRedirectUrl");
    return false;
  }

  std::string final_placeholder = LynxImageHelper::GetRedirectUrl(
      placeholder_, context_->GetResourceLoader());
  if (weak_self.expired()) {
    LOGE(
        "UIImage was destroyed during the synchronous ArkTS call to "
        "ShouldRedirectUrl");
    return false;
  }
  LoadImageWithTransform(final_src, final_placeholder);
  return true;
}

bool UINewImage::UpdateSvgImageLoader() {
  static const bool enable_image_load_svg =
      LynxEnv::GetInstance().EnableImageLoadSVG();
  if (!enable_image_load_svg || !IsSvgSource(src_)) {
    svg_image_loader_.reset();
    return false;
  }
  if (!svg_image_loader_) {
    auto resource_fetcher =
        std::make_unique<SvgResourceFetcherImpl>(context_->GetResourceLoader());
    svg_image_loader_ = UIOwner::image_service->CreateSvgImageLoader(
        std::move(resource_fetcher),
        [weak_self = weak_from_this()] {
          if (auto self = weak_self.lock()) {
            NodeManager::Instance().Invalidate(self->Node());
            static_cast<UINewImage*>(self.get())->NotifyInvalidationObserver();
          }
        },
        context_->ScaledDensity());
  }
  constexpr uint32_t kSvgLayoutFlags = image::kFlagSrcChanged |
                                       image::kFlagFrameSizeChanged |
                                       image::kFlagPaddingChanged;
  if (svg_image_loader_ && (dirty_flags_ & kSvgLayoutFlags) != 0) {
    svg_image_loader_->UpdateLayout(width_, height_, image_padding_left_,
                                    image_padding_top_, image_padding_right_,
                                    image_padding_bottom_);
  }
  return svg_image_loader_ != nullptr;
}

bool UINewImage::LoadSvgImage() {
  if (width_ <= 0 || height_ <= 0 || src_.empty()) {
    LOGE("LoadImage empty size, src: " << src_);
    return true;
  }
  if (!svg_overlay_event_registered_) {
    NodeManager::Instance().RegisterNodeCustomEvent(
        Node(), ARKUI_NODE_CUSTOM_EVENT_ON_OVERLAY_DRAW, this);
    svg_overlay_event_registered_ = true;
  }

  std::string final_src = src_;
  if (!SkipRedirection()) {
    auto weak_self = weak_from_this();
    final_src =
        LynxImageHelper::GetRedirectUrl(src_, context_->GetResourceLoader());
    if (weak_self.expired()) {
      LOGE(
          "UIImage was destroyed during the first synchronous ArkTS call to "
          "ShouldRedirectUrl");
      return false;
    }
  }
  if (final_src.empty()) {
    LOGE("LoadImage empty source return");
    return true;
  }

  has_src_ = true;
  ImageRequestInfo info{.url = final_src};
  svg_image_loader_->FetchSvgImage(
      info,
      [weak_self = weak_from_this()](float width, float height) {
        if (auto self = weak_self.lock()) {
          auto image = std::static_pointer_cast<UINewImage>(self);
          image->OnImageLoadSuccess(width, height);
        }
      },
      [weak_self = weak_from_this()](int code, const std::string& message) {
        if (auto self = weak_self.lock()) {
          auto image = std::static_pointer_cast<UINewImage>(self);
          image->OnImageLoadFailure(code, message);
        }
      });
  return true;
}

void UINewImage::OnNodeReload() {
  UIBase::OnNodeReload();
  pending_reload_ = true;
}

void UINewImage::FinishLayoutOperation() {
  UIBase::FinishLayoutOperation();
  if (!std::exchange(pending_reload_, false) || !last_image_result_ ||
      !context_) {
    return;
  }
  for (const auto& name : events_) {
    if (name == last_image_result_->Name()) {
      CustomEvent event{Sign(), name, "detail",
                        last_image_result_->ParamValue()};
      context_->SendEvent(event);
      break;
    }
  }
}

void UINewImage::SendImageResult(const CustomEvent& result) {
  last_image_result_ = result;
  // A real callback fulfills the pending notification for this request.
  pending_reload_ = false;
  context_->SendEvent(result);
}

void UINewImage::OnNodeReady() {
  UIBase::OnNodeReady();
  // Fragment rendering owns image loading and presentation for renderer hosts.
  if (renderer_) {
    return;
  }
  if (!init_listener_) {
    std::weak_ptr weak_self = std::static_pointer_cast<ImageLoadListener>(
        std::static_pointer_cast<UINewImage>(shared_from_this()));
    image_node_->InitImageLoadListener(weak_self);
    init_listener_ = true;
  }
  const bool use_svg_loader = UpdateSvgImageLoader();
  if ((dirty_flags_ & (image::kFlagSrcChanged | image::kFlagPlaceholderChanged |
                       image::kFlagEffectChanged)) != 0 ||
      (effect_flags_ != 0 &&
       (dirty_flags_ & image::kFlagFrameSizeChanged) != 0)) {
    if (!defer_src_invalidation_ || use_svg_loader) {
      image_node_->Clear();
    }
    last_image_result_.reset();
    const bool is_alive = use_svg_loader ? LoadSvgImage() : LoadImage();
    if (!is_alive) {
      return;
    }
  }
  if ((dirty_flags_ & image::kFlagImageRenderingChanged) != 0) {
    if (rendering_type_ == starlight::ImageRenderingType::kPixelated) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          Node(), NODE_IMAGE_INTERPOLATION,
          static_cast<int32_t>(ARKUI_IMAGE_INTERPOLATION_NONE));
    } else {
      NodeManager::Instance().SetAttributeWithNumberValue(
          Node(), NODE_IMAGE_INTERPOLATION,
          static_cast<int32_t>(ARKUI_IMAGE_INTERPOLATION_LOW));
    }
  }
  if ((dirty_flags_ & image::kFlagTintColorChanged) != 0) {
    if (color_filter_) {
      OH_Drawing_ColorFilterDestroy(color_filter_);
    }
    color_filter_ =
        OH_Drawing_ColorFilterCreateBlendMode(tint_color_, BLEND_MODE_SRC_IN);
    ArkUI_AttributeItem item{.object = color_filter_};
    NodeManager::Instance().SetAttribute(Node(), NODE_IMAGE_COLOR_FILTER,
                                         &item);
  }
  if ((dirty_flags_ & image::kFlagPaddingChanged) != 0) {
    if (effect_flags_ == 0) {
      NodeManager::Instance().SetAttributeWithNumberValue(
          Node(), NODE_PADDING, padding_top_, padding_right_, padding_bottom_,
          padding_left_);
    } else {
      NodeManager::Instance().ResetAttribute(Node(), NODE_PADDING);
    }
  }
  dirty_flags_ = 0;
}
void UINewImage::InvokeMethod(
    const std::string& method, const lepus::Value& args,
    base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback) {
  if (auto it = image_ui_method_map_.find(method);
      it != image_ui_method_map_.end()) {
    (this->*it->second)(args, std::move(callback));
  } else {
    UIBase::InvokeMethod(method, args, std::move(callback));
  }
}

void UINewImage::UpdateAutoPlay(const lepus::Value& value) {
  autoplay_ = value.Bool();
  image_node_->UpdateAutoPlay(autoplay_);
}

void UINewImage::UpdateLoopCount(const lepus::Value& value) {
  loop_count_ = static_cast<int32_t>(value.Number());
  image_node_->UpdateLoopCount(loop_count_);
}

void UINewImage::UpdateAdditionalCustomInfo(const lepus::Value& value) {
  additional_custom_info_ = LynxImageHelper::ParseAdditionalCustomInfo(value);
}

void UINewImage::UpdatePlaceholder(const lepus::Value& value) {
  const auto& value_str = value.StdString();
  if (placeholder_ != value_str) {
    placeholder_ = value_str;
    dirty_flags_ |= image::kFlagPlaceholderChanged;
  }
}

void UINewImage::SetEvents(const std::vector<lepus::Value>& events) {
  UIBase::SetEvents(events);
  if (events_.empty()) {
    return;
  }
  for (auto& event_ : events_) {
    if (event_ == image::kLoadStartEventName) {
      event_flags_ |= image::kFlagImageLoadStartEvent;
    } else if (event_ == image::kLoadEventName) {
      event_flags_ |= image::kFlagImageLoadEvent;
    } else if (event_ == image::kErrorEventName) {
      event_flags_ |= image::kFlagImageErrorEvent;
    } else if (event_ == image::kCurrentLoopEventName) {
      event_flags_ |= image::kFlagImageCurrentLoopEvent;
    } else if (event_ == image::kFinalLoopEventName) {
      event_flags_ |= image::kFlagImageFinalLoopEvent;
    } else if (event_ == image::kStartPlayEventName) {
      event_flags_ |= image::kFlagImageStartPlayEvent;
    }
  }

  if (event_flags_ & image::kFlagImageAnimationEvent) {
    InitAnimationListener();
  }
}

void UINewImage::LoadImageFromService(const std::string& url,
                                      const std::string& placeholder,
                                      pub::LynxImageResponseOptions options) {
#if ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE
  OH_ArkUI_NodeUtils_AddCustomProperty(node_, "rawSrc", src_.c_str());
  OH_ArkUI_NodeUtils_AddCustomProperty(node_, "src", url.c_str());
  OH_ArkUI_NodeUtils_AddCustomProperty(node_, "placeholder",
                                       placeholder.c_str());
  OH_ArkUI_NodeUtils_AddCustomProperty(node_, "mode", mode_.c_str());
  OH_ArkUI_NodeUtils_AddCustomProperty(node_, "skip-redirection",
                                       SkipRedirection() ? "true" : "false");
  OH_ArkUI_NodeUtils_AddCustomProperty(node_, "auto-size",
                                       auto_size_ ? "true" : "false");
#endif
  has_src_ = !url.empty();
  if (url.empty() && placeholder.empty()) {
    LOGE("LoadImageFromService empty source return");
    return;
  }
  ImageRequestInfo info{
      .url = url,
      .placeholder = placeholder,
      .fallback_urls = std::move(options.fallback_paths),
      .file_cache_name = std::move(options.file_cache_name),
      .use_highest_priority = options.use_highest_priority,
      .not_cache_to_memory = not_cache_to_memory_,
      .mapped_memory_cache_key = std::move(options.mapped_memory_cache_key),
      .mapped_file_cache_key = std::move(options.mapped_file_cache_key),
  };
  if (!additional_custom_info_.empty()) {
    info.custom_param = additional_custom_info_;
  }
  using ImageEffect = LynxImageEffectProcessor::ImageEffect;
  std::vector<std::unique_ptr<ImageProcessor>> processors;
  const bool center = mode_ == image::kModeCenter;
  if ((effect_flags_ & image::kFlagEffectCapInsets) && width_ > 0 &&
      height_ > 0) {
    LynxImageEffectProcessor::CapInsetParams cap_insets_params{
        cap_insets_[3], cap_insets_[0],   cap_insets_[1],
        cap_insets_[2], cap_inset_scale_, GenerateCommonViewParams(),
    };
    processors.emplace_back(std::make_unique<LynxImageEffectProcessor>(
        ImageEffect::kCapInsets, cap_insets_params));
  }
  if ((effect_flags_ & image::kFlagEffectDropShadow) && width_ > 0 &&
      height_ > 0) {
    LynxImageEffectProcessor::DropShadowParams shadow_params{
        shadow_radius_, shadow_color_, shadow_offset_x_, shadow_offset_y_,
        GenerateCommonViewParams()};
    shadow_params.center =
        center && (effect_flags_ & image::kFlagEffectCapInsets) == 0;
    processors.emplace_back(std::make_unique<LynxImageEffectProcessor>(
        ImageEffect::kDropShadow, shadow_params));
  }
  const bool processed_center = center && !processors.empty();
  info.downsampling = downsampling_ && !UsesAutoSize();
  if (UsesImageMatrix() || processed_center) {
    info.downsampling = false;
  }
  info.mode = processed_center ? ARKUI_OBJECT_FIT_FILL : ConvertMode(mode_);
  info.processors = std::move(processors);
  if (autoplay_) {
    image_node_->StartAnimation();
  }
  if (!url.empty() && context_ &&
      (event_flags_ & image::kFlagImageLoadStartEvent) != 0) {
    auto detail = lepus::Dictionary::Create();
    detail->SetValue("url", lepus_value(src_));
    context_->SendEvent(CustomEvent{Sign(), image::kLoadStartEventName,
                                    "detail", lepus_value(detail)});
  }
  image_node_->FetchImage(std::move(info));
}

void UINewImage::UpdateCapInsets(const lepus::Value& value) {
  const auto& value_str = value.StdString();
  std::vector<std::string> cap_insets_str;
  base::SplitString(value_str, ' ', cap_insets_str);
  cap_insets_.clear();
  dirty_flags_ |= image::kFlagEffectChanged;
  for (const std::string& cap_inset : cap_insets_str) {
    if (cap_inset.length() >= 3 && base::EndsWith(cap_inset, "px")) {
      float cap_inset_value;
      std::string px_str(cap_inset.substr(0, cap_inset.length() - 2));
      if (base::StringToFloat(px_str, cap_inset_value)) {
        cap_insets_.emplace_back(cap_inset_value);
      }
    }
  }
  if (cap_insets_.size() == 4) {
    effect_flags_ |= image::kFlagEffectCapInsets;
  } else {
    effect_flags_ &= ~image::kFlagEffectCapInsets;
  }
}

void UINewImage::UpdateCapInsetScale(const lepus::Value& value) {
  if (value.IsNumber()) {
    cap_inset_scale_ = static_cast<float>(value.Number());
  } else if (value.IsString()) {
    const auto& value_str = value.StdString();
    base::StringToFloat(value_str, cap_inset_scale_);
  }
}

void UINewImage::UpdateDownsampling(const lepus::Value& value) {
  const bool downsampling =
      value.IsEmpty() ? default_downsampling_ : value.Bool();
  if (downsampling_ != downsampling) {
    downsampling_ = downsampling;
    dirty_flags_ |= image::kFlagSrcChanged;
  }
}

void UINewImage::UpdateNotCacheToMemory(const lepus::Value& value) {
  not_cache_to_memory_ = value.Bool();
}

void UINewImage::UpdateDeferSrcInvalidation(const lepus::Value& value) {
  defer_src_invalidation_ = value.Bool();
}

void UINewImage::SetImageRendering(const lepus::Value& value) {
  UIBase::SetImageRendering(value);
  dirty_flags_ |= image::kFlagImageRenderingChanged;
}

void UINewImage::UpdateTintColor(const lepus::Value& value) {
  CSSStringParser parser =
      CSSStringParser::FromLepusString(value, CSSParserConfigs());
  CSSValue color = parser.ParseCSSColor();
  if (color.GetValue().IsEmpty()) {
    LOGD("tint-color is either invalid or undefined, reset it");
    NodeManager::Instance().ResetAttribute(Node(), NODE_IMAGE_COLOR_FILTER);
  } else {
    tint_color_ = color.GetValue().UInt32();
    dirty_flags_ |= image::kFlagTintColorChanged;
  }
}

void UINewImage::UpdateEnableReportInfo(const lepus::Value& value) {
  enable_report_info_ = value.Bool();
}

bool UINewImage::UsesImageMatrix() const {
  return SupportsImageMatrix() && GetImageAlignment(mode_) != nullptr;
}

void UINewImage::UpdateImageMatrix() {
  if (!SupportsImageMatrix() || !context_ || image_width_ <= 0.f ||
      image_height_ <= 0.f ||
      (mode_ == image::kModeCenter && effect_flags_ != 0)) {
    return;
  }
  const auto* alignment = GetImageAlignment(mode_);
  if (!alignment) {
    return;
  }

  float density = context_->ScaledDensity();
  if (!std::isfinite(density) || density <= 0.f) {
    density = 1.f;
  }
  const float content_width =
      width_ - image_padding_left_ - image_padding_right_;
  const float content_height =
      height_ - image_padding_top_ - image_padding_bottom_;
  if (content_width <= 0.f || content_height <= 0.f) {
    return;
  }
  // Preserve pixel scale; negative offsets crop images larger than the content.
  const float translate_x = std::round(
      (content_width * density - image_width_ * density) * alignment->x);
  const float translate_y = std::round(
      (content_height * density - image_height_ * density) * alignment->y);
  ArkUI_NumberValue values[16] = {};
  values[0].f32 = density;
  values[5].f32 = density;
  values[10].f32 = 1.f;
  values[12].f32 = translate_x;
  values[13].f32 = translate_y;
  values[15].f32 = 1.f;
  ArkUI_AttributeItem item{.value = values, .size = 16};
  NodeManager::Instance().SetAttribute(Node(), NODE_IMAGE_IMAGE_MATRIX, &item);
}

void UINewImage::UpdateDropShadow(const lepus::Value& value) {
  dirty_flags_ |= image::kFlagEffectChanged;
  if (value.IsString()) {
    const auto& value_str = value.StdString();
    std::vector<std::string> drop_shadow_str;
    base::SplitString(value_str, ' ', drop_shadow_str);
    if (drop_shadow_str.size() == 4) {
      float screen_size[2] = {0};
      context_->ScreenSize(screen_size);
      const int32_t width_index = 0;
      float pixel_radio = context_->DevicePixelRatio();
      shadow_offset_x_ = LynxUnitUtils::ToVPFromUnitValue(
          drop_shadow_str[0], screen_size[width_index], pixel_radio);
      shadow_offset_y_ = LynxUnitUtils::ToVPFromUnitValue(
          drop_shadow_str[1], screen_size[width_index], pixel_radio);
      shadow_radius_ = LynxUnitUtils::ToVPFromUnitValue(
          drop_shadow_str[2], screen_size[width_index], pixel_radio);
      CSSColor hex_color;
      CSSColor::Parse(drop_shadow_str[3], hex_color);
      shadow_color_ = hex_color.Cast();
      effect_flags_ |= image::kFlagEffectDropShadow;
      return;
    }
  }
  effect_flags_ &= ~image::kFlagEffectDropShadow;
}

LynxImageEffectProcessor::CommonViewParams
UINewImage::GenerateCommonViewParams() {
  return {width_,
          height_,
          padding_left_,
          padding_top_,
          padding_right_,
          padding_bottom_,
          context_->ScaledDensity()};
}

bool UINewImage::NeedMonitorInfo() {
  return enable_report_info_ || enable_image_load_callback_;
}
}  // namespace harmony
}  // namespace tasm
}  // namespace lynx
