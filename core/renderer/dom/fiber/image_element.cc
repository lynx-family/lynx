// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fiber/image_element.h"

#include <cmath>
#include <memory>

#include "base/include/string/string_number_convert.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/text_props.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/dom/fragment/image_fragment_behavior.h"

namespace lynx {
namespace tasm {

namespace {
// Only track props consumed by the platform renderer to avoid unnecessary
// reloads.
constexpr bool kAndroidImageProps = GetOSType() == OSType::kAndroid;
constexpr bool kIOSImageProps = GetOSType() == OSType::kIOS;

constexpr char kImageTransitionStyle[] = "image-transition-style";
constexpr char kImageMode[] = "mode";
constexpr char kImageBlurRadius[] = "blur-radius";
constexpr char kImagePlaceholder[] = "placeholder";
constexpr char kImageTintColor[] = "tint-color";
constexpr char kImageCapInsets[] = "cap-insets";
constexpr char kImageCapInsetsScale[] = "cap-insets-scale";
constexpr char kImageSkipRedirection[] = "skip-redirection";
constexpr char kImageAutoplay[] = "autoplay";
constexpr char kImageLoopCount[] = "loop-count";
constexpr char kImageRegionToDecode[] = "region-to-decode";
constexpr char kImageEnableSuperResolution[] = "enable-super-resolution";
constexpr char kImageSuperResolutionScale[] = "super-resolution-scale";
constexpr char kImageAdditionalCustomInfo[] = "additional-custom-info";
constexpr char kImageDownsampling[] = "downsampling";
constexpr char kImageDisableDefaultResize[] = "disable-default-resize";
constexpr char kImageEnableLowMemoryDecode[] =
    "android-enable-low-memory-decode";
constexpr char kImageRequestPriority[] = "request-priority";
constexpr char kImagePrefetchWidth[] = "prefetch-width";
constexpr char kImagePrefetchHeight[] = "prefetch-height";

BASE_STATIC_STRING_DECL(kModeAspectFit, "aspectFit");
BASE_STATIC_STRING_DECL(kModeAspectFill, "aspectFill");
BASE_STATIC_STRING_DECL(kModeCenter, "center");

ImageFitMode ResolveImageFitMode(const base::String& mode) {
  if (mode.IsEqual(kModeAspectFit)) {
    return ImageFitMode::kAspectFit;
  }
  if (mode.IsEqual(kModeAspectFill)) {
    return ImageFitMode::kAspectFill;
  }
  if (mode.IsEqual(kModeCenter)) {
    return ImageFitMode::kCenter;
  }
  return ImageFitMode::kScaleToFill;
}

float ResolveImageScale(const lepus::Value& value, float fallback) {
  if (value.IsNumber()) {
    return static_cast<float>(value.Number());
  }
  float scale = fallback;
  if (value.IsString() && base::StringToFloat(value.StdString(), scale)) {
    return scale;
  }
  return fallback;
}

float ResolveSuperResolutionScale(const lepus::Value& value,
                                  float fallback = 0.f) {
  const float scale = ResolveImageScale(value, 0.f);
  return std::isfinite(scale) && scale > 0.f ? scale : fallback;
}

base::geometry::FloatRect ResolveDecodeRegion(const lepus::Value& value) {
  if (!value.IsObject()) return {};
  auto coordinate = [&value](const char* key) {
    const auto field = value.GetProperty(key);
    const double number = field.IsNumber() ? field.Number() : -1;
    if (!std::isfinite(number) || number < 0 || number > INT32_MAX) return -1.f;
    return static_cast<float>(kAndroidImageProps ? std::trunc(number) : number);
  };
  const float x = coordinate("x");
  const float y = coordinate("y");
  const float width = coordinate("width");
  const float height = coordinate("height");
  if (x < 0 || y < 0 || width <= 0 || height <= 0 ||
      static_cast<double>(x) + width > INT32_MAX ||
      static_cast<double>(y) + height > INT32_MAX) {
    return {};
  }
  return {{x, y}, {width, height}};
}

}  // namespace

ImageElement::ImageElement(ElementManager* manager, const base::String& tag)
    : Element(manager, tag) {
  if (element_manager_ == nullptr) {
    return;
  }

  if (element_manager_->IsFragmentLayerRenderModeOn()) {
    SetDefaultOverflow(element_manager_->GetDefaultTextOverflow());
  }

  element_manager_->IncreaseImageElementCount();
}

void ImageElement::AttachToElementManager(
    ElementManager* manager,
    const std::shared_ptr<CSSStyleSheetManager>& style_manager,
    bool keep_element_id) {
  Element::AttachToElementManager(manager, style_manager, keep_element_id);

  if (element_manager_->IsFragmentLayerRenderModeOn()) {
    SetDefaultOverflow(manager->GetDefaultTextOverflow());
  }
}

void ImageElement::OnNodeAdded(Element* child) {
  LOGE("image element can not insert any child!!!");
}

bool ImageElement::DisableFlattenWithOpacity() { return false; }

void ImageElement::ConvertToInlineElement() {
  if (tag_.IsEqual(kElementXImageTag)) {
    tag_ = BASE_STATIC_STRING(kElementXInlineImageTag);
  } else {
    tag_ = BASE_STATIC_STRING(kElementInlineImageTag);
  }
  data_model()->set_tag(tag_);
  UpdateTagToLayoutBundle();
  Element::ConvertToInlineElement();
}

bool ImageElement::SetAttributeInternal(const base::String& key,
                                        const lepus::Value& value) {
  // TODO(songshourui.null): we can process image's attribute in C++ to optimize
  // the performance.
  if (EnableLayoutInElementMode()) {
    ProcessAttributeForLayoutInElement(key, value);
    attr_map_[key] = value;
  }
  return Element::SetAttributeInternal(key, value);
}

void ImageElement::ProcessAttributeForLayoutInElement(
    const base::String& key, const lepus::Value& value) {
  if (key.IsEqual(kImageAutoSize)) {
    const bool has_auto_size = value.IsBool() && value.Bool();
    if (has_auto_size_ != has_auto_size) {
      has_auto_size_ = has_auto_size;
      UpdateNodeInfo(GetBuiltInNodeInfo());
    }
    paint_info_.auto_size = has_auto_size;
  } else if (key.IsEqual(kSrc)) {
    url_ = value.String();
  } else if (key.IsEqual(kImageAdditionalCustomInfo)) {
    paint_info_.additional_custom_info =
        value.IsObject() ? value.ToLepusValue(true) : lepus::Value();
  } else if ((kAndroidImageProps || kIOSImageProps) &&
             key.IsEqual(kImageRegionToDecode)) {
    paint_info_.region_to_decode = ResolveDecodeRegion(value);
  } else if ((kAndroidImageProps || kIOSImageProps) &&
             key.IsEqual(kImageEnableSuperResolution)) {
    const bool enabled = value.IsBool() && value.Bool();
    paint_info_.super_resolution_scale = enabled ? 1.f : 0.f;
    // LynxUIImage keeps the explicit scale when toggling the switch.
    if (kIOSImageProps && enabled) {
      auto it = attr_map_.find(kImageSuperResolutionScale);
      if (it != attr_map_.end()) {
        paint_info_.super_resolution_scale =
            ResolveSuperResolutionScale(it->second, 1.f);
      }
    }
  } else if ((kAndroidImageProps || kIOSImageProps) &&
             key.IsEqual(kImageSuperResolutionScale)) {
    paint_info_.super_resolution_scale = ResolveSuperResolutionScale(value);
  } else if ((kAndroidImageProps || kIOSImageProps) &&
             key.IsEqual(kImageTransitionStyle)) {
    paint_info_.enable_fade_in =
        value.IsString() && value.String().IsEqual("fadeIn");
  } else if (kIOSImageProps && key.IsEqual(kImageDownsampling)) {
    paint_info_.downsampling = value.IsBool() && value.Bool();
  } else if (kAndroidImageProps && key.IsEqual(kImageDisableDefaultResize)) {
    paint_info_.disable_default_resize = value.IsBool() && value.Bool();
  } else if (kAndroidImageProps && key.IsEqual(kImageEnableLowMemoryDecode)) {
    paint_info_.enable_low_memory_decode = value.IsBool() && value.Bool();
  } else if (kIOSImageProps && key.IsEqual(kImageRequestPriority)) {
    paint_info_.request_priority =
        value.IsString() ? value.String() : base::String();
  } else if (kIOSImageProps && key.IsEqual(kImagePrefetchWidth)) {
    paint_info_.prefetch_width =
        value.IsString() ? value.String() : base::String();
  } else if (kIOSImageProps && key.IsEqual(kImagePrefetchHeight)) {
    paint_info_.prefetch_height =
        value.IsString() ? value.String() : base::String();
  } else if (key.IsEqual(kImageMode)) {
    paint_info_.mode = value.IsString() ? ResolveImageFitMode(value.String())
                                        : ImageFitMode::kScaleToFill;
  } else if (key.IsEqual(kImageBlurRadius)) {
    paint_info_.blur_radius =
        value.IsString() ? value.String() : base::String();
  } else if (key.IsEqual(kImagePlaceholder)) {
    paint_info_.placeholder =
        value.IsString() ? value.String() : base::String();
  } else if (key.IsEqual(kImageTintColor)) {
    paint_info_.tint_color = value.IsString() ? value.String() : base::String();
  } else if (key.IsEqual(kImageCapInsets)) {
    paint_info_.cap_insets = value.IsString() ? value.String() : base::String();
  } else if (key.IsEqual(kImageCapInsetsScale)) {
    paint_info_.cap_insets_scale = ResolveImageScale(value, 1.f);
  } else if (key.IsEqual(kImageSkipRedirection)) {
    paint_info_.skip_redirection =
        value.IsBool() ? value.Bool()
                       : element_manager_->GetPageOptions()
                             .ShouldSkipImageRedirectionByDefault();
  } else if (key.IsEqual(kImageAutoplay)) {
    paint_info_.autoplay = !value.IsBool() || value.Bool();
  } else if (key.IsEqual(kImageLoopCount)) {
    paint_info_.loop_count =
        value.IsNumber() ? static_cast<int32_t>(value.Number()) : 0;
  }
}

void ImageElement::ResetAttribute(const base::String& key) {
  if (EnableLayoutInElementMode()) {
    attr_map_[key] = lepus::Value();
    if (key.IsEqual(kSrc)) {
      url_ = base::String();
    } else if (key.IsEqual(kImageAutoSize)) {
      if (has_auto_size_) {
        has_auto_size_ = false;
        UpdateNodeInfo(GetBuiltInNodeInfo());
      }
      paint_info_.auto_size = false;
    } else if (key.IsEqual(kImageAdditionalCustomInfo)) {
      paint_info_.additional_custom_info = lepus::Value();
    } else if ((kAndroidImageProps || kIOSImageProps) &&
               key.IsEqual(kImageRegionToDecode)) {
      paint_info_.region_to_decode = {};
    } else if ((kAndroidImageProps || kIOSImageProps) &&
               (key.IsEqual(kImageEnableSuperResolution) ||
                key.IsEqual(kImageSuperResolutionScale))) {
      paint_info_.super_resolution_scale = 0.f;
    } else if ((kAndroidImageProps || kIOSImageProps) &&
               key.IsEqual(kImageTransitionStyle)) {
      paint_info_.enable_fade_in = false;
    } else if (kIOSImageProps && key.IsEqual(kImageDownsampling)) {
      paint_info_.downsampling = false;
    } else if (kAndroidImageProps && key.IsEqual(kImageDisableDefaultResize)) {
      paint_info_.disable_default_resize = false;
    } else if (kAndroidImageProps && key.IsEqual(kImageEnableLowMemoryDecode)) {
      paint_info_.enable_low_memory_decode = false;
    } else if (kIOSImageProps && key.IsEqual(kImageRequestPriority)) {
      paint_info_.request_priority = base::String();
    } else if (kIOSImageProps && key.IsEqual(kImagePrefetchWidth)) {
      paint_info_.prefetch_width = base::String();
    } else if (kIOSImageProps && key.IsEqual(kImagePrefetchHeight)) {
      paint_info_.prefetch_height = base::String();
    } else if (key.IsEqual(kImageMode)) {
      paint_info_.mode = ImageFitMode::kScaleToFill;
    } else if (key.IsEqual(kImageBlurRadius)) {
      paint_info_.blur_radius = base::String();
    } else if (key.IsEqual(kImagePlaceholder)) {
      paint_info_.placeholder = base::String();
    } else if (key.IsEqual(kImageTintColor)) {
      paint_info_.tint_color = base::String();
    } else if (key.IsEqual(kImageCapInsets)) {
      paint_info_.cap_insets = base::String();
    } else if (key.IsEqual(kImageCapInsetsScale)) {
      paint_info_.cap_insets_scale = 1.f;
    } else if (key.IsEqual(kImageSkipRedirection)) {
      paint_info_.skip_redirection = element_manager_->GetPageOptions()
                                         .ShouldSkipImageRedirectionByDefault();
    } else if (key.IsEqual(kImageAutoplay)) {
      paint_info_.autoplay = true;
    } else if (key.IsEqual(kImageLoopCount)) {
      paint_info_.loop_count = 0;
    }
  }
  Element::ResetAttribute(key);
}

int32_t ImageElement::GetBuiltInNodeInfo() const {
  return GetImageNodeInfo<GetOSType()>();
}

void ImageElement::SetupFragmentBehavior(Fragment* fragment) {
  // Images may be constructed before the page options are available.
  if (!attr_map_.count(kImageSkipRedirection)) {
    paint_info_.skip_redirection = element_manager_->GetPageOptions()
                                       .ShouldSkipImageRedirectionByDefault();
  }
  fragment->SetBehavior(std::make_unique<ImageFragmentBehavior>(fragment));
}

}  // namespace tasm
}  // namespace lynx
