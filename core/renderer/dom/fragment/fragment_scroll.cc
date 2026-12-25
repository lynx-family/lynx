// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>
#include <limits>
#include <memory>

#include "core/renderer/css/computed_css_style.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/platform_types.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/starlight/layout/position_layout_utils.h"
#include "core/renderer/starlight/types/nlength.h"
#include "gfx/geometry/matrix44.h"

namespace lynx::tasm {

namespace {
// Resolve sticky insets once, against the scrollport, not the immediate
// parent's dimensions. The containing block limits movement of the margin
// box. A direct child can move throughout the scroller's content.
template <typename Append>
void AppendStickyRanges(const starlight::LayoutObject& box,
                        const Element& scroller,
                        const std::array<float, 2>& scroll_size,
                        const Append& append) {
  const auto* block = box.LayoutOffsetParent();
  const auto* port = scroller.slnode();
  if (!block || !port) return;
  using starlight::Direction;
  using Mode = ScrollParent::Mode;
  const auto& frame = box.GetLayoutResult();
  const auto& viewport = port->GetLayoutResult();
  const auto& bounds = block->GetLayoutResult();
  const auto origin = box.RoundedOffsetFrom(*port);
  const auto* style = box.GetCSSStyle();
  auto resolve = [&](bool horizontal) {
    const auto& start = horizontal ? style->GetLeft() : style->GetTop();
    const auto& end = horizontal ? style->GetRight() : style->GetBottom();
    if (start.IsAuto() && end.IsAuto()) return;
    const auto first = horizontal ? Direction::kLeft : Direction::kTop;
    const auto last = horizontal ? Direction::kRight : Direction::kBottom;
    const float size = horizontal ? frame.size_.width_ : frame.size_.height_;
    const float start_edge = viewport.border_[first] + viewport.padding_[first];
    const float extent = std::max(
        0.f, (horizontal ? viewport.size_.width_ : viewport.size_.height_) -
                 start_edge - viewport.border_[last] - viewport.padding_[last]);
    const starlight::LayoutUnit base(extent);
    const auto a = starlight::NLengthToLayoutUnit(start, base);
    const auto b = starlight::NLengthToLayoutUnit(end, base);
    const float position = (horizontal ? origin.X() : origin.Y()) - start_edge;
    const float local = horizontal ? frame.offset_.X() : frame.offset_.Y();
    const float lower = bounds.border_[first] + bounds.padding_[first] +
                        frame.margin_[first] - local;
    float block_end =
        (horizontal ? bounds.size_.width_ : bounds.size_.height_) -
        bounds.padding_[last];
    if (block == port) {
      // Native content sizes include the borders and omit trailing padding.
      block_end = std::max(block_end, scroll_size[horizontal ? 0 : 1]);
    }
    const float upper =
        block_end - bounds.border_[last] - frame.margin_[last] - local - size;
    constexpr float limit = std::numeric_limits<float>::max();
    float start_limit = a.IsDefinite() ? position - a.ToFloat() : limit;
    float end_limit =
        b.IsDefinite() ? position + size - extent + b.ToFloat() : -limit;
    // Auto edges impose no constraint. Reduce the logical end inset only
    // when two specified insets leave too little room for the sticky box.
    if (end_limit > start_limit) {
      if (horizontal && block->GetCSSStyle()->IsAnyRtl()) {
        start_limit = end_limit;
      } else {
        end_limit = start_limit;
      }
    }
    append(ScrollParent{
        scroller.is_scroll_view() ? scroller.impl_id() : ~scroller.impl_id(),
        horizontal ? Mode::kStickyX : Mode::kStickyY,
        {start_limit, end_limit, std::min(0.f, lower), std::max(0.f, upper)}});
  };
  resolve(true);
  resolve(false);
}

}  // namespace

void Fragment::InitializeScrollInfo() {
  scroll_info_ = std::make_unique<ScrollInfo>();
  scroll_info_->scroll_offset =
      std::make_shared<ScrollOffsetSnapshot>(std::array<float, 2>{});
}

void Fragment::UpdateScrollClip(bool contents) {
  if (!element()->slnode() || element()->IsComposeLayout()) return;
  auto* style = element()->computed_css_style();
  auto* box = element()->slnode();
  if (!element()->is_scroll_view()) {
    // A clipping ancestor on the containing-block chain still clips a
    // projected layer, even if the ancestor itself has no native view.
    const bool clip = !contents && style->IsOverflowHidden() &&
                      !element()->IsOverlay() &&
                      element() != element_manager()->root();
    box->SetScrollClipId(clip ? id() : -1);
  }
  if (box->IsScrollClip()) {
    // A radius-only update does not require layout. Projected descendants
    // can be siblings of the clipping box in the enclosing paint context.
    for (auto prop :
         {kPropertyIDBorderTopLeftRadius, kPropertyIDBorderTopRightRadius,
          kPropertyIDBorderBottomRightRadius,
          kPropertyIDBorderBottomLeftRadius}) {
      if (style->HasChangedProperty(prop) || style->HasResetProperty(prop)) {
        if (!IsAttachedToPage()) break;
        UpdateBorderRadiusAccordingToLayoutInfo();
        if (auto* context =
                ResolveTargetParent(StackingPlacement::kStacked, true)) {
          context->MarkDirtyState(kNeedRefreshDrawingOffsets);
        }
        break;
      }
    }
  }
  if (style->TransformChanged() && box->ScrollClipParentId() >= 0) {
    // Coalesce property-only updates before the next draw. A hidden
    // ancestor contains its descendants' overflow and stops propagation.
    auto* owner =
        element_manager()->node_manager()->Get(box->ScrollClipParentId());
    auto* scroll = owner ? owner->fragment_impl() : nullptr;
    if (scroll && scroll->scroll_info_ && scroll->scroll_info_->scroll_offset &&
        !scroll->scroll_info_->range_dirty) {
      scroll->scroll_info_->range_dirty = true;
      // Direct sticky boxes use the scrollable content as their block.
      // Their paint parent may be outside the scroller.
      if (scroll->scroll_info_->has_direct_sticky) {
        auto* context = scroll->was_stacking_context()
                            ? scroll
                            : scroll->ResolveTargetParent(
                                  StackingPlacement::kStacked, true);
        if (context) context->MarkDirtyState(kNeedRefreshDrawingOffsets);
      }
    }
  }
}

// Only a stacking context can keep a positioned descendant inside a scroll
// clip that its containing block escapes. In-flow subtrees without a context
// have already projected all such descendants to their paint parent.
bool Fragment::HasEscapingScrollDescendant(int32_t viewport) const {
  if (!was_stacking_context()) return false;
  const auto* container = element()->slnode();
  if (container && container->EstablishesFixedContainingBlock()) return false;
  for (const auto* child : children_) {
    if (child->is_absolute_ || child->was_position_fixed()) {
      auto* box = child->element()->slnode();
      if (!box || box->GetShouldDisplayNone()) continue;
      int32_t id = box->ScrollClipParentId();
      while (id != viewport) {
        if (id < 0) return true;
        auto* source = element_manager()->node_manager()->Get(id);
        if (!source || !source->slnode()) break;
        id = source->slnode()->ScrollClipParentId();
      }
    }
    if (child->was_stacking_context() &&
        child->HasEscapingScrollDescendant(viewport))
      return true;
  }
  return false;
}

std::array<float, 2> Fragment::ScrollOffset() const {
  if (scroll_info_ && scroll_info_->scroll_offset) {
    return scroll_info_->scroll_offset->load(std::memory_order_relaxed);
  }
  return {element()->scroll_offset_x(), element()->scroll_offset_y()};
}

std::array<float, 2> Fragment::StickyTranslation(
    std::array<float, 2> scroll) const {
  std::array<float, 2> result{};
  if (!scroll_info_) return result;
  using Mode = ScrollParent::Mode;
  for (const auto& entry : scroll_info_->parents) {
    if (!entry.IsSticky()) break;
    const int axis = entry.StickyAxis();
    const float shift = entry.sticky.Shift(scroll[axis]);
    if (entry.mode == Mode::kStickyX || entry.mode == Mode::kStickyY) {
      result[axis] = shift;
    } else {
      scroll[axis] -= shift;
    }
  }
  return result;
}

// Keep native scrolling for the shared suffix of the two chains. Paint and
// layout can diverge in either direction without changing any layout frame.
void Fragment::UpdateScrollParents(int32_t logical, int32_t inherited,
                                   UpdatedScrollRanges* updated) {
  using Chain = base::InlineVector<Element*, 2>;
  auto collect = [this](int32_t sign, Chain& chain) {
    while (sign >= 0) {
      auto* node = element_manager()->node_manager()->Get(sign);
      if (!node || !node->slnode()) break;
      chain.push_back(node);
      sign = node->slnode()->ScrollClipParentId();
    }
  };
  auto* target = fragment_parent();
  Chain follow, cancel;
  if (logical != inherited || (target && target->SplitsScrollClip())) {
    collect(logical, follow);
    collect(inherited, cancel);
  }
  size_t shared = 0;
  while (shared < follow.size() && shared < cancel.size() &&
         follow[follow.size() - shared - 1] ==
             cancel[cancel.size() - shared - 1]) {
    ++shared;
  }
  const auto moving = follow.size() - shared;
  const auto fixed = cancel.size() - shared;
  size_t clip_count = moving;
  if (shared && target && target->SplitsScrollClip()) {
    // The native parent cannot clip its whole subtree. Inherit just the
    // viewports shared by this box, with no extra translation.
    size_t clips = target->element()->slnode()->IsScrollClip() ? 1 : 0;
    if (target->scroll_info_->split == ScrollClipSplit::kAll) {
      for (const auto& entry : target->scroll_info_->parents) {
        if (entry.HasClip()) ++clips;
      }
    }
    if (clips > fixed) clip_count += std::min(shared, clips - fixed);
  }
  const bool clips_here =
      element()->slnode() && element()->slnode()->IsScrollClip();
  // Android records the padding clip after the border, in the scrolling
  // host's display list. Its native children inherit that clip without
  // needing a separate projection on every scroll tick.
  const auto* style = element()->computed_css_style();
  const bool local_rect_clip =
      GetOSType() == OSType::kAndroid && style->IsOverflowHidden();
  const bool separate_content = clips_here && element()->is_scroll_view() &&
                                ((!local_rect_clip && style->HasBorder()) ||
                                 layout_info_.border_radius_info.has_value());
  ScrollClipSplit split = ScrollClipSplit::kNone;
  if (clips_here && (separate_content || HasEscapingScrollDescendant(id()))) {
    split = ScrollClipSplit::kLocal;
  }
  // A transformed scrollport still clips its whole subtree to the outer
  // viewport. Propagating that clip into its children would rotate it twice.
  if (clip_count && (!clips_here || split != ScrollClipSplit::kNone) &&
      HasEscapingScrollDescendant(logical)) {
    split = ScrollClipSplit::kAll;
  }
  Element* sticky_port = nullptr;
  if (element()->is_sticky() && element() != element_manager()->root()) {
    sticky_port = logical >= 0 ? element_manager()->node_manager()->Get(logical)
                               : element_manager()->root();
  }
  // Sticky boxes are stacking contexts. Record their ranges from the paint
  // path so the UI thread can resolve nested shifts in a single scroll tick,
  // independently of the order in which layers receive the notification.
  const bool cancel_sticky = was_position_fixed();
  base::InlineVector<Fragment*, 2> sticky_ancestors;
  if (sticky_port || cancel_sticky || clip_count > moving) {
    for (auto* parent = target; parent; parent = parent->fragment_parent()) {
      auto* box = parent->element()->slnode();
      if (cancel_sticky && (parent->was_position_fixed() ||
                            (box && box->EstablishesFixedContainingBlock()))) {
        break;
      }
      if (parent->element()->is_sticky() && parent->scroll_info_) {
        sticky_ancestors.push_back(parent);
      }
    }
  }
  if (!scroll_info_) {
    if (split == ScrollClipSplit::kNone && !clip_count && !fixed &&
        !sticky_port && sticky_ancestors.empty())
      return;
    scroll_info_ = std::make_unique<ScrollInfo>();
  }
  auto& parents = scroll_info_->parents;
  size_t i = 0;
  bool changed = split != scroll_info_->split;
  scroll_info_->split = split;
  auto append = [&](const ScrollParent& value) {
    if (i == parents.size()) {
      parents.push_back(value);
      changed = true;
    } else if (!(parents[i] == value)) {
      parents[i] = value;
      changed = true;
    }
    ++i;
  };
  using starlight::Direction;
  using Mode = ScrollParent::Mode;
  auto append_ancestors = [&](int32_t port) {
    for (size_t n = sticky_ancestors.size(); n > 0; --n) {
      const auto* parent = sticky_ancestors[n - 1];
      if (!cancel_sticky &&
          parent->element()->slnode()->ScrollClipParentId() != port)
        continue;
      for (const auto& entry : parent->scroll_info_->parents) {
        if (entry.mode != Mode::kStickyX && entry.mode != Mode::kStickyY)
          continue;
        const bool x = entry.mode == Mode::kStickyX;
        const auto mode =
            cancel_sticky
                ? (x ? Mode::kCancelStickyX : Mode::kCancelStickyY)
                : (x ? Mode::kAncestorStickyX : Mode::kAncestorStickyY);
        append({entry.id, mode, entry.sticky});
      }
    }
  };
  if (sticky_port || cancel_sticky) append_ancestors(logical);
  if (sticky_port) {
    std::array<float, 2> scroll_size{};
    auto* port = sticky_port->fragment_impl();
    const auto& box = *element()->slnode();
    if (port && port->scroll_info_ && port->scroll_info_->scroll_offset &&
        box.LayoutOffsetParent() == sticky_port->slnode()) {
      port->EnsureScrollContentSize(updated);
      port->scroll_info_->has_direct_sticky = true;
      scroll_size = {port->scroll_info_->width, port->scroll_info_->height};
    }
    AppendStickyRanges(box, *sticky_port, scroll_size, append);
  }
  for (size_t index = 0; index < clip_count; ++index) {
    if (!cancel_sticky && index >= moving && (!sticky_port || index != 0)) {
      append_ancestors(follow[index]->impl_id());
    }
    const auto* scroll = follow[index]->slnode();
    const auto& frame = scroll->GetLayoutResult();
    const auto origin = element()->slnode()->RoundedOffsetFrom(*scroll);
    const auto& border = frame.border_;
    const auto mode = !follow[index]->is_scroll_view() ? Mode::kOverflowClip
                      : index < moving                 ? Mode::kFollow
                                                       : Mode::kClipOnly;
    append({follow[index]->impl_id(), mode,
            border[Direction::kLeft] - origin.X(),
            border[Direction::kTop] - origin.Y(),
            frame.size_.width_ - border[Direction::kLeft] -
                border[Direction::kRight],
            frame.size_.height_ - border[Direction::kTop] -
                border[Direction::kBottom]});
    const auto* owner = follow[index]->fragment_impl();
    if (owner && owner->layout_info_.border_radius_info.has_value()) {
      const auto rect = owner->layout_info_.GeneratePaddingRectangle();
      if (rect.HasRadius()) {
        const auto id = follow[index]->impl_id();
        append(ScrollParent::Radii(
            id, Mode::kRadiiX,
            {rect.GetRadiusXTopLeft(), rect.GetRadiusXTopRight(),
             rect.GetRadiusXBottomRight(), rect.GetRadiusXBottomLeft()}));
        append(ScrollParent::Radii(
            id, Mode::kRadiiY,
            {rect.GetRadiusYTopLeft(), rect.GetRadiusYTopRight(),
             rect.GetRadiusYBottomRight(), rect.GetRadiusYBottomLeft()}));
      }
    }
  }
  for (size_t index = 0; index < fixed; ++index) {
    if (cancel[index]->is_scroll_view()) {
      append({cancel[index]->impl_id(), Mode::kCompensate, 0, 0, 0, 0});
    }
  }
  while (parents.size() > i) {
    parents.pop_back();
    changed = true;
  }
  if (changed) InvalidateForRedraw();
}

// A scroll view cannot use its native children as the content range. A
// positioned descendant can paint elsewhere, or paint here while belonging
// to the viewport. Accumulate only the layout boxes exposed to this viewport.
// A negative stacking level can put a sticky box ahead of its scrollport in
// paint order. Resolve the range at its first use, once per layout traversal.
void Fragment::EnsureScrollContentSize(UpdatedScrollRanges* updated) {
  if (updated) {
    if (scroll_info_->range_updated) return;
    scroll_info_->range_updated = true;
    scroll_info_->has_direct_sticky = false;
    updated->push_back(scroll_info_.get());
  } else if (!scroll_info_->range_dirty) {
    return;
  }
  UpdateScrollContentSize();
  if (!updated) FlushPendingNodeReadyIfNeeded();
}

void Fragment::UpdateScrollContentSize() {
  scroll_info_->range_dirty = false;
  const auto* box = element()->slnode();
  if (!box) return;
  float width = 0, height = 0;
  using starlight::Direction;
  const auto& port = box->GetLayoutResult();
  const float padding_right = port.padding_[Direction::kRight];
  const float padding_bottom = port.padding_[Direction::kBottom];
  const int32_t viewport = id();
  const bool captures_fixed = box->EstablishesFixedContainingBlock();
  auto collect = [&](auto&& visit, Element* parent, bool visible_x,
                     bool visible_y, const gfx::Matrix44* transform) -> void {
    for (auto* child = parent->first_render_child(); child;
         child = child->next_render_sibling()) {
      const auto* node = child->slnode();
      if (!node || node->GetShouldDisplayNone()) continue;
      if (child->fragment_impl() && child->fragment_impl()->display_contents_) {
        visit(visit, child, visible_x, visible_y, transform);
        continue;
      }
      if (node->IsViewportFixed()) continue;
      // Out-of-flow boxes bypass clips between them and their containing
      // block. This also handles a shorter, static wrapper around the box.
      const bool local = node->ScrollClipParentId() == viewport;
      const bool positioned = node->IsFixedOrAbsolute();
      const bool include_x = local && (visible_x || positioned);
      const bool include_y = local && (visible_y || positioned);
      auto* style = child->computed_css_style();
      const auto* child_transform = transform;
      std::optional<gfx::Matrix44> combined;
      if (include_x || include_y) {
        const auto& frame = node->GetLayoutResult();
        const auto origin = node->RoundedOffsetFrom(*box);
        const float x = origin.X(), y = origin.Y();
        const float right = x + frame.size_.width_;
        const float bottom = y + frame.size_.height_;
        if (include_x) width = std::max(width, right);
        if (include_y) height = std::max(height, bottom);

        // Reserve the original flow space, including the end margin and
        // padding. Relative offsets, out-of-flow boxes and visible overflow
        // from deeper descendants extend it only by their border edges.
        if (!positioned && node->LayoutOffsetParent() == box) {
          float flow_right = right + frame.margin_[Direction::kRight];
          float flow_bottom = bottom + frame.margin_[Direction::kBottom];
          if (style->GetPosition() == starlight::PositionType::kRelative) {
            using starlight::OneSideConstraint;
            starlight::Constraints content;
            content[starlight::kHorizontal] =
                OneSideConstraint::Definite(box->GetContentBoundWidth());
            content[starlight::kVertical] =
                OneSideConstraint::Definite(box->GetContentBoundHeight());
            flow_right -=
                starlight::position_utils::ResolveRelativeHorizontalOffset(
                    *node, content);
            flow_bottom -=
                starlight::position_utils::ResolveRelativeVerticalOffset(
                    *node, content);
          }
          if (include_x) width = std::max(width, flow_right + padding_right);
          if (include_y)
            height = std::max(height, flow_bottom + padding_bottom);
        }

        // CSS transforms can extend scrollable overflow but cannot shrink it.
        // Keep the common untransformed path free of matrix operations.
        if (style->HasTransform()) {
          combined.emplace();
          if (transform) *combined = *transform;
          combined->preTranslate(x, y, 0);
          combined->preConcat(
              ResolveTransform(style, frame.size_.width_, frame.size_.height_));
          combined->preTranslate(-x, -y, 0);
          child_transform = &*combined;
        }
        auto extend = [&](const gfx::Matrix44& matrix) {
          for (float px : {x, right}) {
            for (float py : {y, bottom}) {
              float point[] = {px, py};
              matrix.mapPoint(point, point);
              if (include_x && std::isfinite(point[0]))
                width = std::max(width, point[0]);
              if (include_y && std::isfinite(point[1]))
                height = std::max(height, point[1]);
            }
          }
        };
        if (transform) extend(*transform);
        if (combined) extend(*combined);
      }
      if (!child->first_render_child()) continue;
      const bool scroll = child->is_scroll_view();
      const bool pass_x = include_x && !scroll && style->IsOverflowX();
      const bool pass_y = include_y && !scroll && style->IsOverflowY();
      if (pass_x || pass_y || !node->EstablishesAbsoluteContainingBlock() ||
          (captures_fixed && !node->EstablishesFixedContainingBlock())) {
        visit(visit, child, pass_x, pass_y, child_transform);
      }
    }
  };
  collect(collect, element(), true, true, nullptr);
  // The native hosts add trailing padding and scroll a full border box.
  // Convert the overflow edges to that convention exactly once.
  if (width > 0)
    width =
        std::max(0.f, width + port.border_[Direction::kRight] - padding_right);
  if (height > 0)
    height = std::max(
        0.f, height + port.border_[Direction::kBottom] - padding_bottom);
  if (width != scroll_info_->width || height != scroll_info_->height) {
    scroll_info_->width = width;
    scroll_info_->height = height;
    MarkNodeReadyIfNeeded();
    InvalidateForRedraw();
  }
}

void Fragment::UpdateScrollGeometry(Fragment* target,
                                    UpdatedScrollRanges* updated) {
  if (display_contents_ || element()->IsComposeLayout()) return;
  if (scroll_info_ && scroll_info_->scroll_offset) {
    EnsureScrollContentSize(updated);
  }
  const auto* box = element()->slnode();
  const auto* parent = target ? target->element()->slnode() : nullptr;
  const int32_t logical = box ? box->ScrollClipParentId() : -1;
  const int32_t inherited = parent ? parent->ChildScrollClipParentId() : -1;
  if (logical != inherited || scroll_info_ || element()->is_sticky() ||
      was_position_fixed() || (box && box->IsScrollClip()) ||
      (target && target->SplitsScrollClip())) {
    UpdateScrollParents(logical, inherited, updated);
  }
  // A projected child of a native scroller belongs in its moving content
  // node even when it shares the native scroll chain. Flattening into the
  // host's background would leave the child behind as the viewport moves.
  if (!has_platform_renderer_ && target &&
      ((target->scroll_info_ && target->scroll_info_->scroll_offset) ||
       (scroll_info_ && !scroll_info_->parents.empty())) &&
      CreateLayerIfNeeded(nullptr, /*needs_scroll_layer=*/true)) {
    MarkNodeReadyIfNeeded();
    InvalidateForRedraw();
    target->InvalidateForRedraw();
  }
}

}  // namespace lynx::tasm
