// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CORE_RENDERER_DOM_FRAGMENT_FRAGMENT_H_
#define CORE_RENDERER_DOM_FRAGMENT_FRAGMENT_H_

#include <cstddef>
#include <cstdint>
#include <memory>

#include "base/include/value/base_string.h"
#include "core/renderer/dom/base_element_container.h"
#include "core/renderer/dom/fragment/box_model_recorder.h"
#include "core/renderer/dom/fragment/clip_path_resolver.h"
#include "core/renderer/dom/fragment/custom_draw_handler.h"
#include "core/renderer/dom/fragment/display_list_builder.h"
#include "core/renderer/dom/fragment/event/platform_event_bundle.h"
#include "core/renderer/dom/fragment/fragment_behavior.h"
#include "core/renderer/dom/fragment/layout_info.h"

namespace lynx {
namespace starlight {
class ComputedCSSStyle;
struct BackgroundData;
}  // namespace starlight
namespace tasm {

class NativePaintingContext;

using starlight::LayoutResultForRendering;

// Combines layout results and rendering styles to generate display content
// via DisplayList. Owned by an element; lifetime must not exceed that element.
class Fragment : public BaseElementContainer {
 private:
  struct LayoutChangeScope {
    Fragment* unchecked_ancestor;
    bool deferred{false};
  };

 public:
  explicit Fragment(Element* element);

  ~Fragment() override;

  // Returns the parent of this fragment in the fragment tree.
  Fragment* fragment_parent() const;

  // Returns the fragment that is the parent of this fragment in the element
  // tree.
  Fragment* fragment_from_element_parent() const {
    return fragment_from_element_parent_;
  }

  void set_fragment_from_element_parent(
      Fragment* fragment_from_element_parent) {
    fragment_from_element_parent_ = fragment_from_element_parent;
  }

  bool HasUIPrimitive() const override;

  void InsertElementContainerAccordingToElement(Element* child,
                                                Element* ref) override;

  void RemoveElementContainerAccordingToElement(Element* child,
                                                bool destroy) override;
  void Destroy() override {
    ClearNeedRestacking();
    // Unregister event targets, including flattened ones without a renderer.
    ClearEventNames();
    ClearEventProps();
    SyncEventBundle();
    if (behavior_) {
      behavior_->Destroy();
    }
    if (has_platform_renderer_) {
      painting_context()->DestroyPaintingNode(
          0 /* will be ignored, directly destroy it */, id(),
          -1 /* will be ignored when remove*/);
    }
  };

  void UpdateLayout(float left, float top,
                    bool transition_view = false) override;
  void UpdateLayoutWithoutChange() override;

  void InvalidateForRedraw() override;

  void TransitionToNativeView(fml::RefPtr<PropBundle> prop_bundle) override {}
  void StyleChanged() override;
  void CaptureClipPathStyleChange();
  void UpdateZIndexList() override;
  bool NeedRestacking() const { return need_restacking_; }
  void FlushPendingRestacking();

  void CreatePaintingNode(
      bool is_flatten, const fml::RefPtr<PropBundle>& painting_data) override;
  void UpdatePaintingNode(
      bool tend_to_flatten,
      const fml::RefPtr<PropBundle>& painting_data) override;

  void OnNodeReady() override;
  void FlushOverlayAttachment(NativePaintingContext& context);

  bool CreateLayerIfNeeded(const fml::RefPtr<PropBundle>& init_data);
  void HandleAttributes(const fml::RefPtr<PropBundle>& painting_data) const;

  void UpdateLayout(LayoutResultForRendering layout_result_for_rendering);

  void SetBehavior(std::unique_ptr<FragmentBehavior> behavior);

  // Called when the element is being destroyed. Notifies the behavior to
  // release platform resources while they are still accessible.
  void OnElementDestroying();

  void Draw();

  void Draw(DisplayListBuilder& display_list_builder,
            LayoutChangeScope* layout_changes = nullptr);

  void OnDraw(DisplayListBuilder& display_list_builder,
              LayoutChangeScope* layout_changes = nullptr);

  // List update animations modulate CSS opacity. A factor of 1 clears the
  // animation's contribution.
  void SetListItemAnimationOpacity(float factor);

  // Install bindings after style resolution so removal can reset properties.
  void SetCustomDrawHandler(fml::RefPtr<CustomDrawHandler> handler);
  bool HasCustomDraw() const { return custom_draw_handler_ != nullptr; }
  bool HasCustomLayerProperties() const {
    return custom_draw_handler_ &&
           custom_draw_handler_->HasDrawLayerProperties();
  }
  void DrawBehind(DisplayListBuilder& builder);
  void DrawForeground(DisplayListBuilder& builder);

  // Uses the same CSS shadow geometry, checked before a custom batch emits.
  static bool PrepareCustomOutsetShadow(const RoundedRectangle& shape,
                                        float offset_x, float offset_y,
                                        float spread, RoundedRectangle* output);
  void MarkCustomOutsetShadowDrawn() { custom_outset_shadow_drawn_ = true; }
  void SetEventProp(PlatformEventPropName name, const lepus::Value& value);

  void ClearEventProps();

  void AddEventName(PlatformEventName name);

  void ClearEventNames();

  const PlatformEventPropMap& EventProps() const { return event_props_; }

  const base::Vector<PlatformEventName>& EventNames() const {
    return event_names_;
  }

  // Send pending event names and props to the platform event targets.
  void SyncEventBundle();

  void DrawChildren(DisplayListBuilder& display_list_builder,
                    LayoutChangeScope* layout_changes = nullptr);

  size_t PlatformLayerCount() const { return platform_layer_count_; }

  void AddChildBefore(Fragment* child, Fragment* sibling);

  void RemoveSelf();

  void RemoveChild(Fragment* child);

  void UpdatePlatformExtraBundle(PlatformExtraBundle* bundle) override;

  bool IsReliableSibling() const;

  const auto& LayoutResult() const { return layout_info_; }

  bool ShouldSyncLayoutOnlyToEventTarget() const;

  int32_t DefineBorderBox(DisplayListBuilder& display_list_builder);
  int32_t DefinePaddingBox(DisplayListBuilder& display_list_builder);
  int32_t DefineContentBox(DisplayListBuilder& display_list_builder);

  void SetTextBundle(intptr_t bundle);

 protected:
  static const int32_t kDefaultDrawNodeCapacity;

  bool is_fragment() const override { return true; }
  void ApplyPlacementZIndex() override;

 private:
  enum class StackingPlacement : uint8_t {
    kNormalFlow,    // !fixed && z_index == 0
    kZHoisted,      // !fixed && z_index != 0
    kFixedHoisted,  // fixed
  };

  struct StackingState {
    StackingPlacement placement;
    int32_t z_index;
    bool fixed;
    bool is_stacking_context;
  };

  void CheckRootIfNeedClipBounds(DisplayListBuilder& display_list_builder);
  void MarkNeedRestacking();
  void ClearNeedRestacking();
  void MarkNeedRestackingIfNeeded();
  bool IsAttachedToPage() const;
  static StackingPlacement ComputeStackingPlacement(bool fixed,
                                                    int32_t z_index);
  StackingState CaptureCommittedStackingState() const;
  StackingState CaptureDesiredStackingState(bool handle_fixed) const;
  Fragment* ResolveTargetParent(StackingPlacement placement,
                                bool use_committed_ancestors) const;
  Fragment* FindNormalFlowAnchor(Fragment* target_parent) const;
  void SyncLogicalParentHoistSets(const StackingState& next);
  bool ReconcileSelfPlacement(const StackingState& prev,
                              const StackingState& next,
                              bool use_committed_ancestors);
  Fragment* ReconcileStackingDescendants(bool current_stacking_context,
                                         bool use_committed_ancestors);
  void MarkDrawingOffsetsDirtyIfNeeded(Fragment* previous_parent,
                                       const StackingState& prev,
                                       const StackingState& next,
                                       Fragment* descendants_target);
  void ReconcileStackingState(bool handle_fixed, bool use_committed_ancestors);
  void InvalidateLayerPropertiesIfSizeChanged(
      const LayoutResultForRendering& layout_result_for_rendering);
  void UpdateBorderRadiusAccordingToLayoutInfo();
  size_t UpdateRenderOffsetRecursively(float left, float top, Fragment* root);

  void RefreshDrawingOffsetsRecursively();
  void RefreshDrawingOffsetsRecursively(float left, float top);
  void UpdateDrawingOffset();
  void ReparentStackingNode(Fragment* target_parent, Fragment* sibling);
  Fragment* ResolveEnclosingStackingContext(Element* start,
                                            bool use_committed_state) const;
  Fragment* ResolveEnclosingStackingContextParent(
      bool use_committed_state = false) const;
  void DrawBorder(DisplayListBuilder& display_list_builder);
  void DrawClip(DisplayListBuilder& display_list_builder);
  void DrawCSSClipPath(DisplayListBuilder& display_list_builder);
  void DrawClipPathProperty(DisplayListBuilder& display_list_builder);
  void UpdateCachedClipPath();
  void InvalidateClipPath();
  void InvalidateClipPathIfSourceScaleChanged();

  void DrawBackground(DisplayListBuilder& display_list_builder);
  void DrawBoxShadow(DisplayListBuilder& display_list_builder);
  void DrawTransform(DisplayListBuilder& display_list_builder);
  void DrawOpacity(DisplayListBuilder& display_list_builder);
  void DrawFilter(DisplayListBuilder& display_list_builder);
  void DrawLayerProperties(DisplayListBuilder& display_list_builder);
  void ResetLayerProperties();
  void DrawLayer(LayoutChangeScope* layout_changes);

  // Performs a full redraw of this fragment including background, border,
  // children, etc. Called by OnDraw when NeedRedraw() is true.
  void DrawFull(DisplayListBuilder& display_list_builder,
                LayoutChangeScope* layout_changes = nullptr);

  bool ShouldSyncNativePlatformRenderer() const;
  void MarkNodeReadyIfNeeded();
  void FlushPendingNodeReadyIfNeeded();
  void MarkLayoutChangeIfNeeded();
  void CollectPendingLayoutChange(LayoutChangeScope* layout_changes);

  void SetPageTreeAttachment(bool attached);

  void ReinsertDescendantsToCorrectParent();

  void RemoveDescendantsFromCurrentParent();

  void MoveDirectStackingChildren(Fragment* parent, Fragment* child);

  void SyncEventBundlesRecursively();

  void MarkHasExposureEventIfNeeded() const;

  void ReconstructEventTargetTreeForExposure() const;

  void ResetFlattenedDescendantRedrawState();
  void DispatchUpdateDisplayList(LayoutChangeScope* layout_changes = nullptr);

  struct LayerImageResource {
    base::String url;
    fml::RefPtr<PaintImage> image;
  };

  int32_t DefineImageClipBox(DisplayListBuilder& builder,
                             const starlight::BackgroundData& data,
                             size_t layer_index);
  void DrawImageLayers(DisplayListBuilder& builder,
                       const starlight::BackgroundData& data,
                       base::Vector<LayerImageResource>& resources);
  fml::RefPtr<PaintImage> GetOrCreateLayerImage(LayerImageResource& resource,
                                                const base::String& url,
                                                float image_width,
                                                float image_height);

  void InvokeCustomDraw(DisplayListBuilder& builder,
                        CustomDrawHandler::Phase phase);

  fml::RefPtr<CustomDrawHandler> custom_draw_handler_;
  float list_item_animation_opacity_{1.f};
  bool list_item_animation_opacity_changed_{false};
  bool has_platform_renderer_{false};
  bool pending_node_ready_{false};
  bool need_restacking_{false};
  struct {
    ResolvedClipPath resolved;
    float source_to_layout_scale{1.f};
    bool dirty{true};
    bool restore_css_clip{false};
  } cached_clip_path_;

  // If the fragment has positon fixed or z-index != 0, store the fragment from
  // element parent using this pointer. Which means if the
  // fragment_from_element_parent_ is not null, the fragment has position fixed
  // or z-index != 0.
  Fragment* fragment_from_element_parent_{nullptr};

  base::MoveOnlyClosure<bool> should_create_layer_;

  // TODO(zhongyr): children management methods.
  base::InlineVector<Fragment*, kChildrenInlineVectorSize> children_;

  // Store the children fragment with z-index, which's parent may not equal to
  // this but the corresponding element's parent is current fragment's element.
  base::InlineLinearFlatSet<Fragment*, kChildrenInlineVectorSize> z_children_;

  // Store the children fragment with position fixed, which's parent may not
  // equal to this but the corresponding element's parent is current fragment's
  // element.
  base::InlineLinearFlatSet<Fragment*, kChildrenInlineVectorSize>
      fixed_children_;

  LayoutInfoForDraw layout_info_;
  // Whether the last full content draw recorded a custom outset shadow. Like a
  // CSS outset box-shadow, it must not be cut by clipping the platform layer.
  bool custom_outset_shadow_drawn_{false};

  BoxModelRecorder box_recorder_;

  std::unique_ptr<FragmentBehavior> behavior_;

  PlatformEventPropMap event_props_;
  base::Vector<PlatformEventName> event_names_;
  base::Vector<LayerImageResource> background_image_resources_;
  bool event_bundle_dirty_{false};
  bool pending_layout_change_{false};
  bool awaiting_list_position_{false};

  // Only maintained for backends that mount overlays outside the page tree.
  bool in_page_tree_{false};
  bool overlay_attachment_pending_{false};
  // The first mount is handled by onNodeReady. Only publish transitions.
  bool last_overlay_attachment_{true};

  // Translation already present on the parent display-list canvas between
  // the nearest platform renderer and this fragment.
  float render_offset_[2] = {0, 0};
  // This fragment's position relative to its actual Fragment parent. It may
  // differ from the layout offset when z-index changes the Fragment tree.
  float drawing_offset_[2] = {0, 0};

  int32_t draw_node_capacity_{0};

  size_t platform_layer_count_{0};
};

// Computes the outset-adjusted border radius for box-shadow spread
// interpolation per W3C CSS Backgrounds and Borders Module Level 3.
float ComputeOutsetAdjustedRadius(float radius, float spread, float coverage);

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_FRAGMENT_FRAGMENT_H_
