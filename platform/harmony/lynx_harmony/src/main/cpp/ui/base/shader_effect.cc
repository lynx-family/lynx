// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/shader_effect.h"

#include <deviceinfo.h>
#include <dlfcn.h>
#include <native_drawing/drawing_matrix.h>
#include <native_drawing/drawing_point.h>

#include "base/include/vector.h"
#include "core/base/harmony/harmony_function_loader.h"
#include "core/renderer/css/css_utils.h"

namespace lynx {
namespace tasm {
namespace harmony {

static constexpr int kSweepLocalMatrixSupportVersion = 20;

static void* GetSweepGradientWithLocalMatrixFunc() {
  if (OH_GetSdkApiVersion() < kSweepLocalMatrixSupportVersion) {
    return nullptr;
  }
  void* handle = base::harmony::GetSharedObjectHandler(
      base::harmony::kNativeDrawingSoName);
  if (handle == nullptr) {
    return nullptr;
  }
  return dlsym(handle,
               "OH_Drawing_ShaderEffectCreateSweepGradientWithLocalMatrix");
}

void* ShaderEffect::SweepGradientWithLocalMatrixHandle() {
  static void* handle = GetSweepGradientWithLocalMatrixFunc();
  return handle;
}

namespace {

void ResolveNormalizedGradientStops(const uint32_t*& colors, const float*& pos,
                                    uint32_t& size,
                                    base::Vector<uint32_t>& normalized_colors,
                                    base::Vector<float>& normalized_pos) {
  if (NormalizeGradientTransparentStops(colors, pos, size, normalized_colors,
                                        normalized_pos)) {
    colors = normalized_colors.data();
    if (!normalized_pos.empty()) {
      pos = normalized_pos.data();
    }
    size = static_cast<uint32_t>(normalized_colors.size());
  }
}

}  // namespace

fml::RefPtr<ShaderEffect> ShaderEffect::CreateLinearGradientEffect(
    float start_x, float start_y, float end_x, float end_y,
    const uint32_t* colors, const float* pos, uint32_t size,
    OH_Drawing_TileMode mode) {
  base::InlineVector<uint32_t, 16> normalized_colors;
  base::InlineVector<float, 16> normalized_pos;
  ResolveNormalizedGradientStops(colors, pos, size, normalized_colors,
                                 normalized_pos);
  auto effect = fml::MakeRefCounted<ShaderEffect>();
  effect->start_point_ = OH_Drawing_PointCreate(start_x, start_y);
  effect->end_point_ = OH_Drawing_PointCreate(end_x, end_y);
  effect->shader_effect_ = OH_Drawing_ShaderEffectCreateLinearGradient(
      effect->start_point_, effect->end_point_, colors, pos, size, mode);
  return effect;
}

fml::RefPtr<ShaderEffect> ShaderEffect::CreateRadialGradientEffect(
    float center_x, float center_y, float radius, const uint32_t* colors,
    const float* pos, uint32_t size, OH_Drawing_TileMode mode,
    OH_Drawing_Matrix* gradient_transform) {
  base::InlineVector<uint32_t, 16> normalized_colors;
  base::InlineVector<float, 16> normalized_pos;
  ResolveNormalizedGradientStops(colors, pos, size, normalized_colors,
                                 normalized_pos);
  auto effect = fml::MakeRefCounted<ShaderEffect>();
  effect->gradient_transform_ = gradient_transform;
  OH_Drawing_Point2D center{center_x, center_y};
  effect->shader_effect_ =
      OH_Drawing_ShaderEffectCreateRadialGradientWithLocalMatrix(
          &center, radius, colors, pos, size, mode, gradient_transform);
  return effect;
}

fml::RefPtr<ShaderEffect> ShaderEffect::CreateConicGradientEffect(
    float center_x, float center_y, const uint32_t* colors, const float* pos,
    uint32_t size, OH_Drawing_TileMode mode, OH_Drawing_Matrix* matrix) {
  base::InlineVector<uint32_t, 16> normalized_colors;
  base::InlineVector<float, 16> normalized_pos;
  ResolveNormalizedGradientStops(colors, pos, size, normalized_colors,
                                 normalized_pos);
  auto effect = fml::MakeRefCounted<ShaderEffect>();
  effect->start_point_ = OH_Drawing_PointCreate(center_x, center_y);
  effect->gradient_transform_ = matrix;
  void* handle = SweepGradientWithLocalMatrixHandle();
  if (matrix && handle) {
    using OH_Drawing_ShaderEffectCreateSweepGradientWithLocalMatrix =
        OH_Drawing_ShaderEffect* (*)(const OH_Drawing_Point*, const uint32_t*,
                                     const float*, uint32_t,
                                     OH_Drawing_TileMode,
                                     const OH_Drawing_Matrix*);
    effect->shader_effect_ = reinterpret_cast<
        OH_Drawing_ShaderEffectCreateSweepGradientWithLocalMatrix>(handle)(
        effect->start_point_, colors, pos, size, mode, matrix);
  } else {
    effect->shader_effect_ = OH_Drawing_ShaderEffectCreateSweepGradient(
        effect->start_point_, colors, pos, size, mode);
  }
  return effect;
}

ShaderEffect::~ShaderEffect() {
  if (shader_effect_) {
    OH_Drawing_ShaderEffectDestroy(shader_effect_);
    shader_effect_ = nullptr;
  }
  if (start_point_) {
    OH_Drawing_PointDestroy(start_point_);
    start_point_ = nullptr;
  }
  if (end_point_) {
    OH_Drawing_PointDestroy(end_point_);
    end_point_ = nullptr;
  }
  if (gradient_transform_) {
    OH_Drawing_MatrixDestroy(gradient_transform_);
    gradient_transform_ = nullptr;
  }
}

void ShaderEffect::ReleaseSelf() const { delete this; }
}  // namespace harmony
}  // namespace tasm
}  // namespace lynx
