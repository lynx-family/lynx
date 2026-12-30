// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_THIRD_PARTY_TXT_SRC_TXT_TEXTRA_SKITY_CANVAS_H_
#define CLAY_THIRD_PARTY_TXT_SRC_TXT_TEXTRA_SKITY_CANVAS_H_

#include <textra/textra_platform.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/shader.hpp>
#include <skity/graphic/path_builder.hpp>
#include <skity/render/canvas.hpp>
#include <skity/text/font.hpp>
#include <skity/text/text_blob.hpp>
#include <utility>
#include <vector>

namespace textra::skity_cpp {

class SkityCanvas {
 public:
  explicit SkityCanvas(skity::Canvas* canvas,
                       bool normal_hinting = false,
                       bool mask = false)
      : canvas_(canvas), normal_hinting_(normal_hinting), mask_(mask) {}

  textra_canvas_options_t Options(
      const textra_backend_canvas_api_t* callbacks = &Callbacks()) {
    textra_canvas_options_t options{};
    options.struct_size = sizeof(options);
    options.backend = TEXTRA_RENDERING_BACKEND_SKITY;
    options.native_canvas = canvas_ ? this : nullptr;
    options.callbacks = callbacks;
    return options;
  }

  static const textra_backend_canvas_api_t& Callbacks() {
    static const auto callbacks = [] {
      textra_backend_canvas_api_t api{};
      api.struct_size = sizeof(api);
      api.version = TEXTRA_ABI_VERSION;
      api.save = [](void* ctx) { return Apply(ctx, &skity::Canvas::Save); };
      api.restore = [](void* ctx) {
        return Apply(ctx, &skity::Canvas::Restore);
      };
      api.translate = [](void* ctx, float x, float y) {
        Canvas(ctx).Translate(x, y);
        return TEXTRA_STATUS_OK;
      };
      api.scale = [](void* ctx, float x, float y) {
        Canvas(ctx).Scale(x, y);
        return TEXTRA_STATUS_OK;
      };
      api.rotate = [](void* ctx, float angle) {
        Canvas(ctx).Rotate(angle, 0, 0);
        return TEXTRA_STATUS_OK;
      };
      api.skew = [](void* ctx, float x, float y) {
        Canvas(ctx).Skew(x, y);
        return TEXTRA_STATUS_OK;
      };
      api.clip_rect = [](void* ctx, float l, float t, float r, float b,
                         textra_bool_t) {
        Canvas(ctx).ClipRect(skity::Rect::MakeLTRB(l, t, r, b));
        return TEXTRA_STATUS_OK;
      };
      api.clear = [](void* ctx) {
        Canvas(ctx).DrawColor(0, skity::BlendMode::kClear);
        return TEXTRA_STATUS_OK;
      };
      api.clear_rect = [](void* ctx, float l, float t, float r, float b) {
        auto& canvas = Canvas(ctx);
        canvas.Save();
        canvas.ClipRect(skity::Rect::MakeLTRB(l, t, r, b));
        canvas.DrawColor(0, skity::BlendMode::kClear);
        canvas.Restore();
        return TEXTRA_STATUS_OK;
      };
      api.fill_rect = [](void* ctx, float l, float t, float r, float b,
                         uint32_t color) {
        skity::Paint paint;
        paint.SetColor(color);
        Canvas(ctx).DrawRect(skity::Rect::MakeLTRB(l, t, r, b), paint);
        return TEXTRA_STATUS_OK;
      };
      api.draw_color = [](void* ctx, uint32_t color) {
        Canvas(ctx).DrawColor(color, skity::BlendMode::kSrcOver);
        return TEXTRA_STATUS_OK;
      };
      api.draw_line = [](void* ctx, float x1, float y1, float x2, float y2,
                         const textra_paint_t* source) {
        skity::Paint paint;
        bool host_paint = false;
        auto status = ResolvePaint(source, paint, host_paint);
        if (status != TEXTRA_STATUS_OK)
          return status;
        if (!host_paint && textra_paint_get_gradient(source)) {
          uint32_t stroke = 0;
          textra_paint_get_stroke_color(source, &stroke);
          paint.SetShader(nullptr);
          paint.SetColor(stroke);
        }
        Canvas(ctx).DrawLine(x1, y1, x2, y2, paint);
        return TEXTRA_STATUS_OK;
      };
      api.draw_rect = [](void* ctx, float l, float t, float r, float b,
                         const textra_paint_t* source) {
        return DrawShape(source, [&](const skity::Paint& paint) {
          Canvas(ctx).DrawRect(skity::Rect::MakeLTRB(l, t, r, b), paint);
        });
      };
      api.draw_oval = [](void* ctx, float l, float t, float r, float b,
                         const textra_paint_t* source) {
        return DrawShape(source, [&](const skity::Paint& paint) {
          Canvas(ctx).DrawOval(skity::Rect::MakeLTRB(l, t, r, b), paint);
        });
      };
      api.draw_circle = [](void* ctx, float x, float y, float radius,
                           const textra_paint_t* source) {
        return DrawShape(source, [&](const skity::Paint& paint) {
          Canvas(ctx).DrawCircle(x, y, radius, paint);
        });
      };
      api.draw_arc = [](void* ctx, float l, float t, float r, float b,
                        float start, float sweep, textra_bool_t center,
                        const textra_paint_t* source) {
        return DrawShape(source, [&](const skity::Paint& paint) {
          Canvas(ctx).DrawArc(skity::Rect::MakeLTRB(l, t, r, b), start, sweep,
                              center != TEXTRA_FALSE, paint);
        });
      };
      api.draw_path = [](void* ctx, const textra_path_t* source_path,
                         const textra_paint_t* source) {
        skity::PathBuilder builder;
        auto status = AppendPath(builder, source_path);
        if (status != TEXTRA_STATUS_OK)
          return status;
        const auto path = builder.Detach();
        return DrawShape(source, [&](const skity::Paint& paint) {
          Canvas(ctx).DrawPath(path, paint);
        });
      };
      api.draw_arc_to = [](void* ctx, float x, float y, float mx, float my,
                           float ex, float ey, float radius,
                           const textra_paint_t* source) {
        skity::PathBuilder builder;
        builder.MoveTo(x, y).ArcTo(mx, my, ex, ey, radius);
        const auto path = builder.Detach();
        return DrawShape(source, [&](const skity::Paint& paint) {
          Canvas(ctx).DrawPath(path, paint);
        });
      };
      api.draw_round_rect = [](void* ctx, float l, float t, float r, float b,
                               float radius, const textra_paint_t* source) {
        return DrawShape(source, [&](const skity::Paint& paint) {
          Canvas(ctx).DrawRoundRect(skity::Rect::MakeLTRB(l, t, r, b), radius,
                                    radius, paint);
        });
      };
      api.draw_glyphs = DrawGlyphs;
      return api;
    }();
    return callbacks;
  }

 private:
  static skity::Canvas& Canvas(void* ctx) {
    return *static_cast<SkityCanvas*>(ctx)->canvas_;
  }

  template <typename Method>
  static textra_status_t Apply(void* ctx, Method method) {
    (Canvas(ctx).*method)();
    return TEXTRA_STATUS_OK;
  }

  static textra_status_t AppendPath(skity::PathBuilder& path,
                                    const textra_path_t* source) {
    if (!source)
      return TEXTRA_STATUS_INVALID_ARGUMENT;
    const auto* points = source->points;
    switch (source->kind) {
      case TEXTRA_PATH_KIND_LINES:
        for (uint32_t i = 0; i < source->point_count; ++i)
          path.LineTo(points[i].x, points[i].y);
        break;
      case TEXTRA_PATH_KIND_MOVE_TO:
        if (source->point_count != 1)
          return TEXTRA_STATUS_INVALID_ARGUMENT;
        path.MoveTo(points[0].x, points[0].y);
        break;
      case TEXTRA_PATH_KIND_ARC:
        if (source->point_count != 3)
          return TEXTRA_STATUS_INVALID_ARGUMENT;
        path.LineTo(points[0].x, points[0].y);
        path.ArcTo(points[1].x, points[1].y, points[2].x, points[2].y,
                   source->radius);
        break;
      case TEXTRA_PATH_KIND_BEZIER:
        if (source->point_count < 3 || source->point_count > 4)
          return TEXTRA_STATUS_UNSUPPORTED;
        path.LineTo(points[0].x, points[0].y);
        if (source->point_count == 3)
          path.QuadTo(points[1].x, points[1].y, points[2].x, points[2].y);
        else
          path.CubicTo(points[1].x, points[1].y, points[2].x, points[2].y,
                       points[3].x, points[3].y);
        break;
      case TEXTRA_PATH_KIND_MULTI_PATH:
        for (uint32_t i = 0; i < source->child_count; ++i) {
          auto status = AppendPath(path, source->children + i);
          if (status != TEXTRA_STATUS_OK)
            return status;
        }
        break;
      default:
        return TEXTRA_STATUS_UNSUPPORTED;
    }
    return TEXTRA_STATUS_OK;
  }

  static std::shared_ptr<skity::Shader> MakeGradient(
      const textra_resolved_gradient_t& fill) {
    if (!fill.stop_count || fill.stop_count > std::numeric_limits<int>::max() ||
        !fill.colors || !fill.positions)
      return nullptr;
    std::vector<skity::Vec4> colors;
    colors.reserve(fill.stop_count);
    for (uint32_t i = 0; i < fill.stop_count; ++i) {
      const auto c = fill.colors[i];
      colors.emplace_back(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f,
                          (c & 255) / 255.f, (c >> 24) / 255.f);
    }
    const auto count = static_cast<int>(colors.size());
    switch (fill.type) {
      case TEXTRA_GRADIENT_TYPE_LINEAR: {
        const skity::Point pts[] = {{fill.start.x, fill.start.y, 0, 1},
                                    {fill.end.x, fill.end.y, 0, 1}};
        return skity::Shader::MakeLinear(pts, colors.data(), fill.positions,
                                         count);
      }
      case TEXTRA_GRADIENT_TYPE_RADIAL: {
        auto shader = skity::Shader::MakeRadial(
            {fill.center.x, fill.center.y, 0, 1}, std::max(fill.radius_x, 1.f),
            colors.data(), fill.positions, count);
        if (shader) {
          const float y_scale = fill.radius_x && fill.radius_y
                                    ? fill.radius_y / fill.radius_x
                                    : 1.f;
          skity::Matrix matrix(1.f);
          matrix[1][1] = y_scale;
          matrix[3][1] = fill.center.y * (1 - y_scale);
          shader->SetLocalMatrix(matrix);
        }
        return shader;
      }
      case TEXTRA_GRADIENT_TYPE_CONIC: {
        auto shader =
            skity::Shader::MakeSweep(fill.center.x, fill.center.y, 0, 360,
                                     colors.data(), fill.positions, count);
        if (shader) {
          const float angle =
              (fill.start_angle - 90) * 3.14159265358979323846f / 180;
          const float c = std::cos(angle), s = std::sin(angle);
          skity::Matrix matrix(1.f);
          matrix[0][0] = matrix[1][1] = c;
          matrix[0][1] = s;
          matrix[1][0] = -s;
          matrix[3][0] = fill.center.x * (1 - c) + fill.center.y * s;
          matrix[3][1] = fill.center.y * (1 - c) - fill.center.x * s;
          shader->SetLocalMatrix(matrix);
        }
        return shader;
      }
    }
    return nullptr;
  }

  static textra_status_t ResolvePaint(const textra_paint_t* source,
                                      skity::Paint& paint,
                                      bool& host_paint) {
    if (!source)
      return TEXTRA_STATUS_INVALID_ARGUMENT;
    void* host = nullptr;
    auto status = textra_paint_get_host_object(source, &host);
    if (status != TEXTRA_STATUS_OK)
      return status;
    host_paint = host != nullptr;
    if (host_paint)
      paint = *static_cast<const skity::Paint*>(host);
    float size = 0;
    textra_paint_get_text_size(source, &size);
    paint.SetTextSize(size);
    textra_paint_cap_t cap = TEXTRA_PAINT_CAP_BUTT;
    textra_paint_get_cap(source, &cap);
    if (!host_paint || cap)
      paint.SetStrokeCap(static_cast<skity::Paint::Cap>(cap));
    if (host_paint)
      return TEXTRA_STATUS_OK;

    textra_paint_join_t join{};
    textra_paint_get_join(source, &join);
    paint.SetStrokeJoin(static_cast<skity::Paint::Join>(join));
    float width = 0, miter = 0;
    textra_paint_get_stroke_width(source, &width);
    textra_paint_get_stroke_miter(source, &miter);
    paint.SetStrokeWidth(width);
    if (miter > 0)
      paint.SetStrokeMiter(miter);
    if (textra_paint_has_fill_color(source)) {
      uint32_t color = 0;
      textra_paint_get_fill_color(source, &color);
      paint.SetFillColor(color);
      paint.SetStyle(skity::Paint::kFill_Style);
    }
    if (textra_paint_has_stroke_color(source)) {
      uint32_t color = 0;
      textra_paint_get_stroke_color(source, &color);
      paint.SetStrokeColor(color);
      paint.SetStyle(textra_paint_has_fill_color(source)
                         ? skity::Paint::kStrokeAndFill_Style
                         : skity::Paint::kStroke_Style);
    }
    if (const auto* fill = textra_paint_get_gradient(source)) {
      auto shader = MakeGradient(*fill);
      if (!shader)
        return TEXTRA_STATUS_OUT_OF_MEMORY;
      paint.SetStyle(skity::Paint::kFill_Style);
      paint.SetColor(0xffffffff);
      paint.SetShader(std::move(shader));
    }
    return TEXTRA_STATUS_OK;
  }

  static bool HasGradient(const textra_paint_t* source, bool host_paint) {
    return !host_paint && textra_paint_get_gradient(source);
  }

  template <typename Draw>
  static void DrawPaintPasses(const textra_paint_t* source,
                              bool host_paint,
                              skity::Paint& paint,
                              const Draw& draw) {
    draw(paint);
    if (HasGradient(source, host_paint) &&
        textra_paint_has_stroke_color(source)) {
      uint32_t stroke = 0;
      textra_paint_get_stroke_color(source, &stroke);
      paint.SetShader(nullptr);
      paint.SetColor(stroke);
      paint.SetStyle(skity::Paint::kStroke_Style);
      draw(paint);
    }
  }

  template <typename Draw>
  static textra_status_t DrawShape(const textra_paint_t* source,
                                   const Draw& draw) {
    skity::Paint paint;
    bool host_paint = false;
    auto status = ResolvePaint(source, paint, host_paint);
    if (status == TEXTRA_STATUS_OK)
      DrawPaintPasses(source, host_paint, paint, draw);
    return status;
  }

  static textra_status_t DrawGlyphs(void* value,
                                    const textra_font_t* font,
                                    uint32_t count,
                                    const uint16_t* glyphs,
                                    textra_write_direction_t,
                                    float x,
                                    float y,
                                    const float* px,
                                    const float* py,
                                    const textra_paint_t* source) {
    if (!count)
      return TEXTRA_STATUS_OK;
    const auto* native =
        static_cast<const skity::Font*>(textra_font_get_native_font(font));
    if (!native || !glyphs || !px || !py || !source)
      return TEXTRA_STATUS_INVALID_ARGUMENT;
    const auto& ctx = *static_cast<SkityCanvas*>(value);
    auto drawing_font = *native;
    textra_bool_t bold = TEXTRA_FALSE, italic = TEXTRA_FALSE;
    float skew = 0;
    textra_paint_get_fake_bold(source, &bold);
    textra_paint_get_fake_italic(source, &italic);
    textra_paint_get_text_skew(source, &skew);
    drawing_font.SetSubpixel(true);
    drawing_font.SetBaselineSnap(true);
    drawing_font.SetEmbolden(bold != TEXTRA_FALSE);
    drawing_font.SetSkewX((italic ? -0.25f : 0.f) + skew);
    if (ctx.normal_hinting_)
      drawing_font.SetHinting(skity::Font::FontHinting::kNormal);

    std::vector<float> y_down(count);
    std::transform(py, py + count, y_down.begin(),
                   [](float position) { return -position; });
    std::vector<skity::TextRun> runs;
    runs.emplace_back(drawing_font,
                      std::vector<skity::GlyphID>(glyphs, glyphs + count),
                      std::vector<float>(px, px + count), std::move(y_down));
    auto blob = std::make_shared<skity::TextBlob>(std::move(runs));
    skity::Paint paint;
    auto& canvas = *ctx.canvas_;
    if (ctx.mask_) {
      paint.SetColor(0xffffffff);
      canvas.DrawTextBlob(blob, x, y, paint);
      return TEXTRA_STATUS_OK;
    }
    bool host_paint = false;
    auto status = ResolvePaint(source, paint, host_paint);
    if (status != TEXTRA_STATUS_OK)
      return status;
    uint32_t shadow_count = 0;
    const auto* shadows = textra_paint_get_shadows(source, &shadow_count);
    for (uint32_t i = 0; i < shadow_count; ++i) {
      const auto& value = shadows[i];
      auto shadow = paint;
      if (HasGradient(source, host_paint))
        shadow.SetShader(nullptr);
      shadow.SetColor(value.argb);
      if (value.blur_radius) {
        auto filter = skity::MaskFilter::MakeBlur(skity::BlurStyle::kNormal,
                                                  value.blur_radius);
        if (!filter)
          return TEXTRA_STATUS_OUT_OF_MEMORY;
        shadow.SetMaskFilter(std::move(filter));
      } else {
        shadow.SetMaskFilter(nullptr);
      }
      canvas.DrawTextBlob(blob, x + value.offset_x, y + value.offset_y, shadow);
    }
    DrawPaintPasses(source, host_paint, paint, [&](const skity::Paint& pass) {
      canvas.DrawTextBlob(blob, x, y, pass);
    });
    return TEXTRA_STATUS_OK;
  }

  skity::Canvas* canvas_;
  bool normal_hinting_;
  bool mask_;
};

}  // namespace textra::skity_cpp

#endif  // CLAY_THIRD_PARTY_TXT_SRC_TXT_TEXTRA_SKITY_CANVAS_H_
