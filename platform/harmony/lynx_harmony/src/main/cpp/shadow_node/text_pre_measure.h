// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_SHADOW_NODE_TEXT_PRE_MEASURE_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_SHADOW_NODE_TEXT_PRE_MEASURE_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

#include "platform/harmony/lynx_harmony/src/main/cpp/text/font_collection_harmony.h"

namespace lynx {
namespace tasm {
namespace harmony {

/**
 * TextPreMeasure hands the first layout of text paragraphs to the concurrent
 * loop while the layout thread goes on building and measuring other text.
 *
 * The system text library serialises paragraphs that share a font collection.
 * Work on the concurrent loop may run on any worker thread, so instead of
 * giving each thread its own collection, the pre-measured paragraphs are
 * spread over a few collections of their own.
 */
class TextPreMeasure {
 public:
  static TextPreMeasure& Instance();

  /**
   * Lays out a short paragraph on every font collection. The first use of a
   * collection is expensive, and this keeps that cost off the first layout.
   */
  void WarmUp();

  /** Resets the per-layout node counter. Call when a layout starts. */
  void BeginLayout();

  /**
   * Picks the font collection for the next text node and reports whether that
   * node should be pre-measured at all. The first nodes of a layout are
   * skipped so that pages with little text do not pay for handing work to
   * other threads.
   */
  bool NextFontCollection(size_t& index);

  const std::shared_ptr<FontCollectionHarmony>& FontCollection(
      size_t index) const;

  /** Runs |job| on the concurrent loop. */
  void Post(std::function<void()> job);

 private:
  TextPreMeasure();
  friend class base::NoDestructor<TextPreMeasure>;

  std::vector<std::shared_ptr<FontCollectionHarmony>> font_collections_;
  size_t nodes_this_layout_{0};
  size_t round_robin_{0};
  std::once_flag warm_up_once_;
};

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_SHADOW_NODE_TEXT_PRE_MEASURE_H_
