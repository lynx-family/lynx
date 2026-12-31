// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_LYNX_ADAPTOR_RECORDED_PAGE_CLAY_H_
#define CLAY_LYNX_ADAPTOR_RECORDED_PAGE_CLAY_H_

#include <atomic>
#include <cstddef>
#include <memory>
#include <vector>

#include "base/include/fml/memory/weak_ptr.h"
#include "base/include/fml/task_runner.h"

namespace clay {
class PageView;
}

namespace lynx::tasm {

class FragmentViewHost;
class PaintingCtxPlatformImpl;
class DisplayListRecorder;

// Borrowed on the UI thread while Clay builds a frame. Core owns the tree.
class RecordedLayerClay {
 public:
  virtual ~RecordedLayerClay() = default;
  virtual const DisplayListRecorder* GetRecording() const = 0;
  virtual const float* GetLayerTransform() const = 0;
  virtual float GetOpacity() const = 0;
  virtual const RecordedLayerClay* GetPaintChild(size_t index,
                                                 int id) const = 0;
};

// One binding per page. Only content updates need to be recorded again.
class RecordedPageContext {
 public:
  virtual ~RecordedPageContext() = default;
  void Detach() { attached_.store(false); }
  bool Attached() const { return attached_.load(); }
  virtual fml::RefPtr<fml::TaskRunner> GetUIRunner() const = 0;
  // Detach surviving components before Clay recursively destroys their host.
  virtual std::vector<int> DetachChildren(int id) = 0;
  virtual void SetRootRenderer(fml::WeakPtr<RecordedLayerClay> root) = 0;
  // Called on the producer thread. Never access PageView here.
  virtual std::unique_ptr<DisplayListRecorder> CreateRecorder() const = 0;
  virtual void RequestPaint() = 0;

 private:
  std::atomic_bool attached_{true};
};

using ClayFragmentPaintingContextFactory =
    std::unique_ptr<PaintingCtxPlatformImpl> (*)(
        std::shared_ptr<FragmentViewHost>,
        std::shared_ptr<RecordedPageContext>);

// Only the root renderer installs the layer provider on the UI thread.
std::shared_ptr<RecordedPageContext> CreateRecordedPageClay(
    clay::PageView& page);

}  // namespace lynx::tasm

#endif  // CLAY_LYNX_ADAPTOR_RECORDED_PAGE_CLAY_H_
