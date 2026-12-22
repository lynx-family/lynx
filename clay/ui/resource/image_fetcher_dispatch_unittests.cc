// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <deque>
#include <functional>
#include <memory>
#include <tuple>
#include <utility>

#include "clay/common/service/service_manager.h"
#include "clay/net/loader/resource_loader_creator_service.h"
#include "clay/testing/thread_test.h"
#include "clay/ui/resource/image_fetcher.h"

namespace clay {
namespace {

class DeferredImageLoader final : public ResourceLoader {
 public:
  void Load(const std::string&,
            const std::function<void(const uint8_t*, size_t)>& done,
            ResourceType, bool redirect) override {
    redirects.push_back(redirect);
    pending_.push_back(done);
    ++loads;
  }
  RawResource LoadSync(const std::string&, ResourceType, bool) override {
    return {};
  }
  void Complete(const std::string& data = {}) {
    ASSERT_FALSE(pending_.empty());
    auto done = std::move(pending_.front());
    pending_.pop_front();
    done(reinterpret_cast<const uint8_t*>(data.data()), data.size());
  }
  std::vector<bool> redirects;
  int loads = 0;

 private:
  std::deque<std::function<void(const uint8_t*, size_t)>> pending_;
};

class ImageFetcherDispatchTest : public testing::ThreadTest {
 protected:
  void SetUp() override {
    auto ui = GetCurrentTaskRunner();
    auto services = ServiceManager::Create(std::make_tuple(ui, ui, ui, ui));

    services->RegisterService<ResourceLoaderCreatorService>(
        std::make_shared<ResourceLoaderCreatorService>(
            [loader = loader](auto, auto) { return loader; }));
    fetcher = ImageFetcher::Create(nullptr, TaskRunners("test", ui, ui, ui, ui),
                                   nullptr, services);
  }
  std::shared_ptr<DeferredImageLoader> loader =
      std::make_shared<DeferredImageLoader>();
  fml::RefPtr<ImageFetcher> fetcher;
};

TEST_F(ImageFetcherDispatchTest, FailureCanCancelLaterSubscriberAndRetry) {
  const std::string url = "https://example.org/cover.png";
  ImageFetchID second = 0;
  int retries = 0;
  auto first = fetcher->FetchImage(url, [&](ImageHandle image, bool cached) {
    EXPECT_FALSE(image);
    EXPECT_FALSE(cached);
    EXPECT_NE(fetcher->FetchImage(url, [&](ImageHandle, bool) { ++retries; }),
              0u);
    fetcher->TryCancelAsyncFetch(url, second);
  });
  second = fetcher->FetchImage(url, [](ImageHandle, bool) {
    ADD_FAILURE() << "Cancelled subscriber received the old completion";
  });
  ASSERT_NE(second, 0u);
  ASSERT_NE(first, second);
  ASSERT_EQ(loader->loads, 1);
  loader->Complete();
  ASSERT_EQ(loader->loads, 2);
  EXPECT_EQ(retries, 0);
  loader->Complete();
  EXPECT_EQ(retries, 1);
}

#ifdef ENABLE_SVG
TEST_F(ImageFetcherDispatchTest, SharedDownloadHonorsEachImageVariant) {
  const std::string url = "https://example.org/variants.svg";
  ImageHandle regular, promise;
  fetcher->FetchImage(url, [&](ImageHandle image, bool cached) {
    EXPECT_FALSE(cached);
    regular = std::move(image);
  });
  auto placeholder = fetcher->FetchPromiseImage(
      url,
      [&](ImageHandle image, bool cached) {
        EXPECT_FALSE(cached);
        promise = std::move(image);
      },
      true, true);
  ASSERT_TRUE(placeholder);
  int pending_promises = 0;
  auto other_placeholder = fetcher->FetchPromiseImage(
      url,
      [&](ImageHandle image, bool cached) {
        ASSERT_TRUE(image);
        EXPECT_FALSE(cached);
        EXPECT_EQ(image->GetImage(), placeholder->GetImage());
        ++pending_promises;
      },
      true, true);
  ASSERT_TRUE(other_placeholder);
  ASSERT_EQ(loader->loads, 1);
  loader->Complete(R"(<svg width="2" height="3"></svg>)");
  ASSERT_TRUE(regular);
  ASSERT_TRUE(promise);
  EXPECT_EQ(pending_promises, 1);
  EXPECT_FALSE(regular->GetImage()->UsePromise());
  EXPECT_TRUE(promise->GetImage()->UsePromise());
  EXPECT_EQ(placeholder->GetImage(), promise->GetImage());
  EXPECT_NE(regular->GetImage(), promise->GetImage());
  bool hit = false;
  fetcher->FetchImage(url, [&](ImageHandle image, bool cached) {
    hit = cached;
    ASSERT_TRUE(image);
    EXPECT_EQ(image->GetImage(), regular->GetImage());
  });
  EXPECT_TRUE(hit);
  auto again = fetcher->FetchPromiseImage(
      url, [](ImageHandle, bool) { ADD_FAILURE(); }, true, true);
  ASSERT_TRUE(again);
  EXPECT_EQ(again->GetImage(), promise->GetImage());
  EXPECT_EQ(loader->loads, 1);
}

TEST_F(ImageFetcherDispatchTest,
       RedirectPoliciesHaveIndependentDownloadsAndCache) {
  const std::string url = "https://example.org/redirect.svg";
  ImageHandle allowed;
  fetcher->FetchImage(
      url, [&](ImageHandle image, bool) { allowed = std::move(image); });
  ImageFetchOptions strict;
  strict.need_redirect = false;
  int failures = 0;
  auto fail = [&](ImageHandle image, bool cached) {
    EXPECT_FALSE(image);
    EXPECT_FALSE(cached);
    ++failures;
  };
  fetcher->FetchImage(url, fail, strict);
  ASSERT_EQ(loader->redirects, (std::vector<bool>{true, false}));
  loader->Complete(R"(<svg width="2" height="3"></svg>)");
  ASSERT_TRUE(allowed);
  loader->Complete();
  EXPECT_EQ(failures, 1);
  // Neither the decoded image nor its encoded data may bypass strict loading.
  EXPECT_NE(fetcher->FetchImage(url, fail, strict), 0u);
  ASSERT_EQ(loader->loads, 3);
  loader->Complete();
  EXPECT_EQ(failures, 2);
}
#endif

}  // namespace
}  // namespace clay
