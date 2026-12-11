// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/ios/path_darwin.h"

#include <cmath>
#include <memory>
#include <utility>

#include "core/renderer/ui_wrapper/painting/ios/rounded_rect_darwin.h"
#include "gfx/public/path_parser.h"

namespace lynx::tasm {
namespace {

void AddRoundedRect(CGMutablePathRef path, const gfx::PathHeader& header) {
  const auto& r = header.radii;
  const CGSize radii[] = {{r[0], r[1]}, {r[2], r[3]}, {r[4], r[5]}, {r[6], r[7]}};
  LynxCGPathAddRoundedRect(path, CGRectMake(header.x, header.y, header.width, header.height),
                           radii);
}

CGPathRef CreateGeometry(const gfx::PathView& view) {
  CGMutablePathRef path = CGPathCreateMutable();
  if (path == nullptr) return nullptr;
  switch (view.header.kind) {
    case gfx::PathKind::kRect:
      if (view.header.width > 0 && view.header.height > 0) {
        CGPathAddRect(
            path, nullptr,
            CGRectMake(view.header.x, view.header.y, view.header.width, view.header.height));
      }
      break;
    case gfx::PathKind::kRoundedRect:
      if (view.header.width > 0 && view.header.height > 0) {
        AddRoundedRect(path, view.header);
      }
      break;
    case gfx::PathKind::kCommands: {
      const gfx::PathPoint* point = view.points;
      for (uint32_t i = 0; i < view.header.command_count; ++i) {
        switch (view.commands[i]) {
          case gfx::PathVerb::kBegin:
            CGPathMoveToPoint(path, nullptr, point[0].x, point[0].y);
            ++point;
            break;
          case gfx::PathVerb::kLine:
            CGPathAddLineToPoint(path, nullptr, point[0].x, point[0].y);
            ++point;
            break;
          case gfx::PathVerb::kQuadratic:
            CGPathAddQuadCurveToPoint(path, nullptr, point[0].x, point[0].y, point[1].x,
                                      point[1].y);
            point += 2;
            break;
          case gfx::PathVerb::kCubic:
            CGPathAddCurveToPoint(path, nullptr, point[0].x, point[0].y, point[1].x, point[1].y,
                                  point[2].x, point[2].y);
            point += 3;
            break;
          case gfx::PathVerb::kClose:
            CGPathCloseSubpath(path);
            break;
          case gfx::PathVerb::kEnd:
            break;
        }
      }
      break;
    }
  }
  CGPathRef result = CGPathCreateCopy(path);
  CGPathRelease(path);
  return result;
}

void CheckFinitePoints(void* context, const CGPathElement* element) {
  size_t count = 0;
  switch (element->type) {
    case kCGPathElementMoveToPoint:
    case kCGPathElementAddLineToPoint:
      count = 1;
      break;
    case kCGPathElementAddQuadCurveToPoint:
      count = 2;
      break;
    case kCGPathElementAddCurveToPoint:
      count = 3;
      break;
    case kCGPathElementCloseSubpath:
      break;
  }
  auto& finite = *static_cast<bool*>(context);
  for (size_t i = 0; i < count; ++i) {
    finite &= std::isfinite(element->points[i].x) && std::isfinite(element->points[i].y);
  }
}

struct SvgConsumer {
  CGMutablePathRef path;
  bool valid{true};
};

void AddSvgArc(void* context, float start_x, float start_y, float radius_x, float radius_y,
               float angle, bool large, bool sweep, float end_x, float end_y) {
  auto& consumer = *static_cast<SvgConsumer*>(context);
  const LBSSvgArcSink sink{
      consumer.path,
      [](void* ctx, double x, double y) {
        CGPathAddLineToPoint(static_cast<CGMutablePathRef>(ctx), nullptr, x, y);
      },
      [](void* ctx, double c1x, double c1y, double c2x, double c2y, double x, double y) {
        CGPathAddCurveToPoint(static_cast<CGMutablePathRef>(ctx), nullptr, c1x, c1y, c2x, c2y, x,
                              y);
      }};
  consumer.valid = consumer.valid && LBSAppendSvgArc(&sink, start_x, start_y, radius_x, radius_y,
                                                     angle, large, sweep, end_x, end_y);
}

CGPathRef CreateSvg(const gfx::SvgPathView& view) {
  SvgConsumer context{CGPathCreateMutable()};
  if (context.path == nullptr) return nullptr;
  LBSPathConsumer consumer{};
  consumer.type = kLBSPathConsumerTypeCoreGraphics;
  consumer.ctx = &context;
  consumer.MoveToPoint = [](void* ctx, float x, float y) {
    CGPathMoveToPoint(static_cast<SvgConsumer*>(ctx)->path, nullptr, x, y);
  };
  consumer.LineToPoint = [](void* ctx, float x, float y) {
    CGPathAddLineToPoint(static_cast<SvgConsumer*>(ctx)->path, nullptr, x, y);
  };
  consumer.QuadToPoint = [](void* ctx, float cx, float cy, float x, float y) {
    CGPathAddQuadCurveToPoint(static_cast<SvgConsumer*>(ctx)->path, nullptr, cx, cy, x, y);
  };
  consumer.CubicToPoint = [](void* ctx, float cx1, float cy1, float cx2, float cy2, float x,
                             float y) {
    CGPathAddCurveToPoint(static_cast<SvgConsumer*>(ctx)->path, nullptr, cx1, cy1, cx2, cy2, x, y);
  };
  consumer.EllipticToPoint = AddSvgArc;
  consumer.ClosePath = [](void* ctx) { CGPathCloseSubpath(static_cast<SvgConsumer*>(ctx)->path); };
  LBSParsePathWithConsumer(view.data.c_str(), &consumer);
  if (consumer.error != 0 || !context.valid) {
    CGPathRelease(context.path);
    return nullptr;
  }
  CGAffineTransform scale =
      CGAffineTransformMakeScale(view.source_to_layout_scale, view.source_to_layout_scale);
  CGPathRef result = CGPathCreateCopyByTransformingPath(context.path, &scale);
  CGPathRelease(context.path);
  if (result != nullptr) {
    bool finite = true;
    CGPathApply(result, &finite, CheckFinitePoints);
    if (!finite) {
      CGPathRelease(result);
      result = nullptr;
    }
  }
  return result;
}

}  // namespace

PathDarwin::PathDarwin(gfx::PathSource source) : gfx::PathImpl(std::move(source)) {}
PathDarwin::~PathDarwin() {
  if (path_ != nullptr) CGPathRelease(path_);
}

CGPathRef PathDarwin::GetCGPath() const {
  if (!realized_) {
    const auto source = GetSourceView();
    if (const auto* geometry = std::get_if<gfx::PathView>(&source)) {
      path_ = CreateGeometry(*geometry);
    } else if (const auto* svg = std::get_if<gfx::SvgPathView>(&source)) {
      path_ = CreateSvg(*svg);
    }
    realized_ = true;
  }
  return path_;
}

std::unique_ptr<gfx::PathImpl> PathDarwinFactory::Create(gfx::PathSource source) const {
  return std::make_unique<PathDarwin>(std::move(source));
}

}  // namespace lynx::tasm
