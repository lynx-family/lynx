// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/desktop_ui_delegate.h"

#include <memory>
#include <string>
#include <utility>

#include "base/include/fml/message_loop.h"
#include "clay/flow/compositor_context.h"
#include "clay/flow/layers/layer_tree.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/component/view_context.h"
#include "clay/ui/render_delegate.h"
#include "clay/ui/window/viewport_metrics.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/fragment/display_list_builder.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
#include "core/renderer/ui_wrapper/painting/painting_context.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "core/shell/dynamic_ui_operation_queue.h"
#include "core/shell/testing/mock_tasm_delegate.h"
#include "gfx/geometry/matrix44.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::tasm {
namespace {

// Only replace the window surface. PageView paints and submits its real frame.
class DesktopUIDelegateTest : public ::testing::Test,
                              public clay::RenderDelegate {
 protected:
  static void SetUpTestSuite() {
    base::UIThread::Init();
    fml::MessageLoop::EnsureInitializedForCurrentThread();
  }

  void SetUp() override {
    page.SetRenderDelegate(this);
    page.SetViewportMetrics(clay::ViewportMetrics(1, 64, 64, 0));
    options.SetEmbeddedMode(static_cast<EmbeddedMode>(13));
    delegate =
        CreateDesktopUIDelegate(&view, nullptr, options.GetEmbeddedMode());
  }

  void TearDown() override { page.GetUnrefQueue()->Drain(); }

  void Draw() {
    EXPECT_EQ(first_layouts, 1);
    auto recorder = std::make_unique<clay::FrameTimingsRecorder>();
    auto now = fml::TimePoint::Now();
    recorder->RecordVsync(now, now + fml::TimeDelta::FromMilliseconds(16));
    ASSERT_TRUE(page.BeginFrame(std::move(recorder)));
  }
  void ScheduleFrame() override { scheduled = true; }
  void ForceBeginFrame() override {}
  void OnFirstMeaningfulLayout() override { ++first_layouts; }
  bool Raster(std::unique_ptr<clay::LayerTree> tree,
              std::unique_ptr<clay::FrameTimingsRecorder>, bool) override {
    if (!tree) return false;
    surface.Clear(0);
    auto frame = compositor.AcquireFrame(nullptr, surface.GetCanvas(), nullptr,
                                         skity::Matrix(), false, true);
    tree->Preroll(*frame, true);
    tree->Paint(*frame, true);
    surface.Flush();
    scheduled = false;
    return true;
  }
  void ShowSoftInput(int, int) override {}
  void HideSoftInput() override {}
  std::string ShouldInterceptUrl(const std::string&, bool) override {
    return {};
  }
  void MakeRasterSnapshot(
      std::unique_ptr<clay::LayerTree>,
      std::function<void(fml::RefPtr<clay::PaintImage>)>) override {}
  fml::RefPtr<clay::PaintImage> MakeRasterSnapshot(clay::GrPicturePtr,
                                                   skity::Vec2) override {
    return nullptr;
  }
  void SetClipboardData(const std::u16string&) override {}
  std::u16string GetClipboardData() override { return {}; }
  void SetTextInputClient(int, const char*, const char*) override {}
  void ClearTextInputClient() override {}
  void SetEditableTransform(const float[16]) override {}
  void SetEditingState(uint64_t, uint64_t, const std::string&,
                       const std::string&, bool, uint64_t, uint64_t) override {}
  void SetCaretRect(float, float, float, float) override {}
  void UpdateCaretPosition(float, float, float, float) override {}
  void setMarkedTextRect(float, float, float, float) override {}
  void ShowTextInput() override {}
  void HideTextInput() override {}
  void SetCursorPosition(int) override {}
  void WindowMove() override {}
  void ActivateSystemCursor(int, const std::string&) override {}
  void FilterInputAsync(const std::string&, const std::string&,
                        std::function<void(const std::string&)>) override {}
  void ReportTiming(const std::unordered_map<std::string, int64_t>&,
                    const std::string&) override {}
  clay::BaseView* FindViewById(int) override { return nullptr; }
  clay::ShadowNode* FindShadowNodeById(int) override { return nullptr; }
  void RegisterDrawableImage(std::shared_ptr<clay::DrawableImage>) override {}
  void UnregisterDrawableImage(int64_t) override {}

  clay::GrSoftwareSurface surface{64, 64};
  clay::CompositorContext compositor;
  fml::RefPtr<fml::TaskRunner> runner =
      fml::MessageLoop::GetCurrent().GetTaskRunner();
  clay::PageView page{0, fml::MakeRefCounted<clay::GPUUnrefQueue>(runner),
                      runner};
  clay::ViewContext view{&page, nullptr};
  PageOptions options;
  std::unique_ptr<UIDelegateClay> delegate;
  std::shared_ptr<shell::DynamicUIOperationQueue> operations =
      std::make_shared<shell::DynamicUIOperationQueue>(base::ALL_ON_UI, runner);
  int first_layouts = 0;
  bool scheduled = false;
};

TEST_F(DesktopUIDelegateTest, PaintsFiberStylesThroughFragmentLayout) {
  ::testing::NiceMock<test::MockTasmDelegate> tasm_delegate;
  ElementManager manager(delegate->CreatePaintingContext(), &tasm_delegate,
                         LynxEnvConfig(64, 64, 1, 1), options);
  manager.SetPropBundleCreator(delegate->CreatePropBundleCreator());
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  config->SetEnableZIndex(true);
  manager.SetConfig(config);
  auto* painting = manager.painting_context();
  painting->SetUIOperationQueue(operations);
  auto root = manager.CreateFiberPage("0", 0);
  manager.SetFiberPageElement(root);
  auto box = manager.CreateFiberView();
  root->InsertNode(box);
  root->SetStyle(kPropertyIDWidth, lepus::Value("64px"));
  root->SetStyle(kPropertyIDHeight, lepus::Value("64px"));
  root->SetStyle(kPropertyIDBackgroundColor, lepus::Value("blue"));
  box->SetStyle(kPropertyIDWidth, lepus::Value("32px"));
  box->SetStyle(kPropertyIDHeight, lepus::Value("32px"));
  box->SetStyle(kPropertyIDBorderRadius, lepus::Value("12px"));
  auto paint = [&](const char* color) {
    box->SetStyle(kPropertyIDBackgroundColor, lepus::Value(color));
    root->FlushActionsAsRoot();
    root->Layout(std::make_shared<PipelineOptions>());
    root->fragment_impl()->Draw();
    painting->UpdateNodeReadyPatching();
    painting->Flush();
    Draw();
  };
  paint("red");
  EXPECT_EQ(surface.GetPixelColor(16, 16), 0xffff0000u);
  EXPECT_EQ(surface.GetPixelColor(0, 0), 0xff0000ffu);
  paint("#00ff00");
  EXPECT_EQ(surface.GetPixelColor(16, 16), 0xff00ff00u);
}

TEST_F(DesktopUIDelegateTest, ComposesChildLayersAndReusesPage) {
  constexpr auto kView = PlatformRendererType::kView;
  constexpr uint32_t kBlue = 0xff0000ff;
  constexpr uint32_t kRed = 0xffff0000;
  auto context = delegate->CreatePaintingContext();
  context->SetUIOperationQueue(operations);
  auto* native = context->CastToNativeCtx();
  ASSERT_TRUE(native);
  native->CreatePlatformRenderer(kRootId, PlatformRendererType::kPage, nullptr);
  native->CreatePlatformRenderer(1, kView, nullptr);
  auto draw_child = [&](DisplayList list) {
    native->UpdateDisplayList(1, std::move(list));
    context->Flush();
    EXPECT_TRUE(scheduled);
    Draw();
  };

  RoundedRectangle clip;
  clip.SetRect({{0, 0}, {30, 30}});
  DisplayListBuilder root;
  root.Begin(kRootId, PlatformRendererType::kPage, 0, 0, 64, 64).Fill(kBlue);
  root.ClipRect(clip).DrawView(1, 10, 10);
  root.Begin(2, kView, 12, 12, 4, 4).Fill(0xff00ff00).End().End();
  native->UpdateDisplayList(kRootId, root.Build());

  // The child overflows its own bounds but is clipped by the parent.
  DisplayListBuilder child;
  child.Begin(1, kView, 10, 10, 10, 10).Begin(3, kView, 0, 0, 30, 30);
  draw_child(child.Fill(kRed).End().End().Build());
  EXPECT_EQ(surface.GetPixelColor(11, 11), kRed);
  EXPECT_EQ(surface.GetPixelColor(14, 14), 0xff00ff00u);
  EXPECT_EQ(surface.GetPixelColor(25, 15), kRed);
  EXPECT_EQ(surface.GetPixelColor(35, 15), kBlue);

  gfx::Matrix44 translation;
  translation.preTranslate(6, 0, 0);
  draw_child(DisplayListBuilder().Transform(translation).Opacity(0.5f).Build());
  EXPECT_EQ(surface.GetPixelColor(11, 11), kBlue);
  const auto blended = surface.GetPixelColor(18, 11);
  EXPECT_NEAR((blended >> 16) & 0xff, 128, 1);
  EXPECT_NEAR(blended & 0xff, 255 - 128, 1);
  draw_child(DisplayListBuilder().Begin(1, kView, 0, 0, 10, 10).End().Build());
  EXPECT_EQ(surface.GetPixelColor(18, 11), kBlue);

  context.reset();
  delegate = CreateDesktopUIDelegate(&view, nullptr, UNSET);
  auto legacy = delegate->CreatePaintingContext();
  EXPECT_EQ(legacy->CastToNativeCtx(), nullptr);
  page.SetBackgroundColor(clay::Color(0xff00ff00));
  Draw();
  EXPECT_EQ(surface.GetPixelColor(11, 11), 0xff00ff00u);
}

}  // namespace
}  // namespace lynx::tasm
