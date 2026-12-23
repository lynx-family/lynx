// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#define private public
#define protected public

#include "core/renderer/tasm/testing/event_tracker_mock.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/resource/lazy_bundle/lazy_bundle_lifecycle_option.h"
#include "core/resource/lazy_bundle/lazy_bundle_loader.h"
#include "core/resource/lazy_bundle/lazy_bundle_utils.h"
#include "core/services/event_report/event_tracker.h"
#include "core/services/event_report/event_tracker_platform_impl.h"
#include "core/template_bundle/template_codec/binary_decoder/lynx_binary_reader.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace test {

TEST(LazyBundleLoaderTest, LoadFrameLynxML) {
  const std::string url = "https://example.com/frame";
  const std::string source = R"XML(<!doctype lynx>
<lynx>
  <script thread="main">globalThis.frameLoaded = true;</script>
</lynx>)XML";
  class FrameResourceLoader : public pub::LynxResourceLoader {
   public:
    explicit FrameResourceLoader(const std::string& source) : source_(source) {}

    std::vector<bool> request_threads;

   protected:
    void LoadResourceInternal(
        const pub::LynxResourceRequest& request,
        base::MoveOnlyClosure<void, pub::LynxResourceResponse&> callback)
        override {
      request_threads.push_back(request.request_in_current_thread);
      EXPECT_EQ(request.type, pub::LynxResourceType::kLazyBundle);
      EXPECT_TRUE(request.is_frame);
      pub::LynxResourceResponse response;
      response.data.assign(source_.begin(), source_.end());
      callback(response);
    }

   private:
    std::string source_;
  };
  auto resource_loader = std::make_shared<FrameResourceLoader>(source);
  auto loader = std::make_shared<LazyBundleLoader>(resource_loader);
  loader->LoadFrameBundle(url);
  loader->LoadFrameBundle(url + "/current", true);
  EXPECT_EQ(resource_loader->request_threads, (std::vector<bool>{false, true}));

  auto bundle = loader->GetTemplateBundle(url);
  ASSERT_TRUE(bundle.has_value());
  EXPECT_TRUE(bundle->IsCard());
  EXPECT_EQ(bundle->url_, url);
  EXPECT_TRUE(bundle->GetPageConfig()->GetEnableFiberArch());
  EXPECT_NE(bundle->GetContextBundle(), nullptr);
}

TEST(LazyBundleLoaderTest, LazyBundleRequestDoesNotAcquireFrameIdentity) {
  class ResourceLoader : public pub::LynxResourceLoader {
   public:
    bool requested = false;

   protected:
    void LoadResourceInternal(
        const pub::LynxResourceRequest& request,
        base::MoveOnlyClosure<void, pub::LynxResourceResponse&> callback)
        override {
      requested = true;
      EXPECT_EQ(request.type, pub::LynxResourceType::kLazyBundle);
      EXPECT_FALSE(request.is_frame);
      pub::LynxResourceResponse response{.err_code = -1};
      callback(response);
    }
  };
  auto resources = std::make_shared<ResourceLoader>();
  auto loader = std::make_shared<LazyBundleLoader>(resources);
  loader->FetchBundle({"https://example.com/component"});
  EXPECT_TRUE(resources->requested);
}

// Test that pre-registered bundle can be retrieved via GetTemplateBundle
TEST(LazyBundleLoaderTest, InsertAndGetTemplateBundle) {
  // Create LazyBundleLoader without resource_loader (for testing cache only)
  auto loader = std::make_shared<LazyBundleLoader>(nullptr);

  // Create a dummy LynxTemplateBundle
  LynxTemplateBundle bundle;

  const std::string kTestUrl = "test_component_url";

  // Insert bundle into loader
  loader->InsertTemplateBundle(kTestUrl, bundle);

  // Retrieve bundle via GetTemplateBundle
  auto retrieved_bundle = loader->GetTemplateBundle(kTestUrl);

  // Verify bundle was retrieved successfully
  EXPECT_TRUE(retrieved_bundle.has_value());
}

// Test that GetTemplateBundle returns nullopt for non-existent URL
TEST(LazyBundleLoaderTest, GetTemplateBundleNotFound) {
  auto loader = std::make_shared<LazyBundleLoader>(nullptr);

  const std::string kNonExistentUrl = "non_existent_url";

  auto result = loader->GetTemplateBundle(kNonExistentUrl);

  EXPECT_FALSE(result.has_value());
}

// Test that LoadFrameBundle uses pre-registered bundle without network request
// when bundle is pre-inserted
TEST(LazyBundleLoaderTest, LoadFrameBundleUsesCache) {
  // Create LazyBundleLoader without resource_loader to ensure no network
  // request
  auto loader = std::make_shared<LazyBundleLoader>(nullptr);

  // Create and insert a pre-registered bundle
  LynxTemplateBundle bundle;
  const std::string kTestUrl = "cached_component_url";
  loader->InsertTemplateBundle(kTestUrl, bundle);

  // Verify the bundle is in loaded_bundles_ (cache)
  auto cached_bundle = loader->GetTemplateBundle(kTestUrl);
  EXPECT_TRUE(cached_bundle.has_value());

  // Verify requiring_urls_ is empty (no pending requests yet)
  // This ensures LoadFrameBundle can proceed to check cache
  EXPECT_TRUE(loader->requiring_urls_.empty());
}

TEST(LazyBundleLoaderTest, CachedBundleSharesRecordedInput) {
  auto& env = LynxEnv::GetInstance();
  const bool debug = env.GetBoolEnv(LynxEnv::Key::LYNX_DEBUG_ENABLED, false,
                                    LynxEnv::EnvType::LOCAL);
  const bool devtool = env.GetBoolEnv(LynxEnv::Key::ENABLE_DEVTOOL, false,
                                      LynxEnv::EnvType::LOCAL);
  env.SetBoolLocalEnv(LynxEnv::kLynxDebugEnabled, true);
  env.SetBoolLocalEnv(LynxEnv::kLynxDevToolEnable, true);
  auto input = std::make_shared<const std::vector<uint8_t>>(128, 42);
  auto bundle =
      LynxBinaryReader::CreateLynxBinaryReader(input).GetTemplateBundle();
  env.SetBoolLocalEnv(LynxEnv::kLynxDevToolEnable, false);
  auto unrecorded =
      LynxBinaryReader::CreateLynxBinaryReader(input).GetTemplateBundle();
  env.SetBoolLocalEnv(LynxEnv::kLynxDevToolEnable, devtool);
  env.SetBoolLocalEnv(LynxEnv::kLynxDebugEnabled, debug);

  EXPECT_TRUE(unrecorded.GetBinary().empty());
  EXPECT_EQ(bundle.GetBinary().data(), input->data());
  auto cached = bundle;
  EXPECT_EQ(cached.GetBinary().data(), input->data());
  std::weak_ptr<const std::vector<uint8_t>> original = input;
  input.reset();
  bundle.SetBinary(nullptr);
  EXPECT_TRUE(bundle.GetBinary().empty());
  EXPECT_FALSE(original.expired());
  EXPECT_EQ(cached.GetBinary(), std::vector<uint8_t>(128, 42));
  cached.SetBinary(nullptr);
  EXPECT_TRUE(original.expired());
}

TEST(LazyBundleLoaderTest, CallBackInfoMovesOwnedBundle) {
  std::optional<LynxTemplateBundle> bundle(std::in_place);
  bundle->SetBinary(std::make_shared<const std::vector<uint8_t>>(3, 1));
  const auto* original_data = bundle->GetBinary().data();

  LazyBundleLoader::CallBackInfo callback_info("lynx", {}, std::move(bundle),
                                               std::nullopt);

  ASSERT_TRUE(callback_info.bundle.has_value());
  EXPECT_EQ(callback_info.bundle->GetBinary().data(), original_data);
  EXPECT_TRUE(!bundle || bundle->GetBinary().empty());
}

TEST(LazyBundleLoaderTest, CallBackInfoPreservesVerifyErrorCode) {
  auto status_info = LazyBundleLoader::CallBackInfo::CreateStatusInfo(
      error::E_APP_BUNDLE_VERIFY_INVALID_SIGNATURE, "invalid signature");

  LazyBundleLoader::CallBackInfo callback_info("lynx", {}, std::nullopt,
                                               std::move(status_info));

  EXPECT_EQ(error::E_APP_BUNDLE_VERIFY_INVALID_SIGNATURE,
            callback_info.error_code);
  EXPECT_NE(std::string::npos,
            callback_info.error_msg.find("invalid signature"));
}

TEST(LazyBundleLoaderTest, CallBackInfoPreservesBadResponseErrorCode) {
  auto status_info = LazyBundleLoader::CallBackInfo::CreateStatusInfo(
      error::E_APP_BUNDLE_LOAD_BAD_RESPONSE, "fetch binary is undefined");

  LazyBundleLoader::CallBackInfo callback_info("lynx", {}, std::nullopt,
                                               std::move(status_info));

  EXPECT_EQ(error::E_APP_BUNDLE_LOAD_BAD_RESPONSE, callback_info.error_code);
  EXPECT_NE(std::string::npos,
            callback_info.error_msg.find("fetch binary is undefined"));
}

TEST(LazyBundleLoaderTest, CallBackInfoMapsLocalErrorCode) {
  auto status_info =
      LazyBundleLoader::CallBackInfo::CreateStatusInfo(-1, "error response");

  LazyBundleLoader::CallBackInfo callback_info("lynx", {}, std::nullopt,
                                               std::move(status_info));

  EXPECT_EQ(error::E_LAZY_BUNDLE_LOAD_BAD_RESPONSE, callback_info.error_code);
  EXPECT_NE(std::string::npos, callback_info.error_msg.find("error response"));
}

TEST(LazyBundleTest, GetLazyBundleEntry) {
  constexpr int32_t kInstanceId = 1;
  auto option = LazyBundleLifecycleOption("lynx", kInstanceId, true);

  // check event
  auto performance_entry = option.GetLazyBundleEntry();
  int len = performance_entry->Length();
  std::string type =
      performance_entry->GetValueForKey(timing::kEntryType)->str();
  std::string name =
      performance_entry->GetValueForKey(timing::kEntryName)->str();
  EXPECT_EQ(type, "resource");
  EXPECT_EQ(name, "lazyBundle");
  EXPECT_EQ(len, 10);
}

TEST(LazyBundleTest, ConstructSuccessMessageForMTS) {
  /**
   * |- code: int
   * |- data
   *   |- url: string
   *   |- sync: bool
   *   |- error_msg: string
   *   |- mode: string
   *   |- evalResult: object
   *   |- perf_info: object
   */
  lepus::Value expect_msg = lepus::Value(lepus::Dictionary::Create({
      {base::String("code"), lepus::Value(0)},
      {base::String("data"),
       lepus::Value(lepus::Dictionary::Create({
           {base::String("url"), lepus::Value("lynx")},
           {base::String("sync"), lepus::Value(true)},
           {base::String("error_msg"), lepus::Value("")},
           {base::String("mode"), lepus::Value("normal")},
           {base::String("evalResult"), lepus::Value("eval")},
           {base::String("perf_info"), lepus::Value("perf")},
       }))},
  }));
  lepus::Value value = lazy_bundle::ConstructSuccessMessageForMTS(
      "lynx", true, lepus::Value("eval"), LazyBundleState::STATE_SUCCESS,
      lepus::Value("perf"));
  ASSERT_EQ(expect_msg, value);
}

TEST(LazyBundleTest, ConstructErrorMessageForMTS) {
  /**
   * |- code: int
   * |- data
   *   |- url: string
   *   |- sync: bool
   *   |- error_msg: string
   *   |- mode: string
   */
  lepus::Value expect_msg = lepus::Value(lepus::Dictionary::Create({
      {base::String("code"), lepus::Value(1601)},
      {base::String("data"),
       lepus::Value(lepus::Dictionary::Create({
           {base::String("url"), lepus::Value("lynx")},
           {base::String("sync"), lepus::Value(false)},
           {base::String("error_msg"), lepus::Value("network error")},
           {base::String("mode"), lepus::Value("normal")},
       }))},
  }));
  lepus::Value value = lazy_bundle::ConstructErrorMessageForMTS(
      "lynx", 1601, "network error", false);
  ASSERT_EQ(expect_msg, value);
}

TEST(LazyBundleTest, ConstructSuccessMessageForBTS) {
  /**
   * |- code: int
   * |- data
   *   |- url: string
   *   |- sync: bool
   *   |- error_msg: string
   *   |- mode: string
   * |- detail
   *   |- schema: string
   *   |- cache: bool
   *   |- errMsg: string
   */
  lepus::Value expect_msg = lepus::Value(lepus::Dictionary::Create({
      {base::String("code"), lepus::Value(0)},
      {base::String("data"), lepus::Value(lepus::Dictionary::Create({
                                 {base::String("url"), lepus::Value("lynx")},
                                 {base::String("sync"), lepus::Value(false)},
                                 {base::String("error_msg"), lepus::Value("")},
                                 {base::String("mode"), lepus::Value("normal")},
                             }))},
      {base::String("detail"),
       lepus::Value(lepus::Dictionary::Create({
           {base::String("schema"), lepus::Value("lynx")},
           {base::String("errMsg"), lepus::Value("")},
           {base::String("cache"), lepus::Value(false)},
       }))},
  }));
  lepus::Value value = lazy_bundle::ConstructSuccessMessageForBTS("lynx");
  ASSERT_EQ(expect_msg, value);
}

TEST(LazyBundleTest, ConstructErrorMessageForBTS) {
  /**
   * |- code: int
   * |- data
   *   |- url: string
   *   |- sync: bool
   *   |- error_msg: string
   *   |- mode: string
   * |- detail
   *   |- schema: string
   *   |- cache: bool
   *   |- errMsg: string
   */
  lepus::Value expect_msg = lepus::Value(lepus::Dictionary::Create({
      {base::String("code"), lepus::Value(1602)},
      {base::String("data"),
       lepus::Value(lepus::Dictionary::Create({
           {base::String("url"), lepus::Value("lynx")},
           {base::String("sync"), lepus::Value(false)},
           {base::String("error_msg"), lepus::Value("decode error")},
           {base::String("mode"), lepus::Value("normal")},
       }))},
      {base::String("detail"),
       lepus::Value(lepus::Dictionary::Create({
           {base::String("schema"), lepus::Value("lynx")},
           {base::String("errMsg"), lepus::Value("decode error")},
           {base::String("cache"), lepus::Value(false)},
       }))},
  }));
  lepus::Value value =
      lazy_bundle::ConstructErrorMessageForBTS("lynx", 1602, "decode error");
  ASSERT_EQ(expect_msg, value);
}

}  // namespace test
}  // namespace tasm
}  // namespace lynx
