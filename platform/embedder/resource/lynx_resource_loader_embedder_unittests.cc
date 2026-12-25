// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <thread>

#include "base/include/fml/message_loop.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "platform/embedder/resource/lynx_resource_loader_embedder.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace embedder {
namespace {

class EmbedderResourcePathTest : public ::testing::Test {
 protected:
  void SetUp() override { base::UIThread::Init(); }

  void TearDown() override {
    if (response_) lynx_resource_response_release(response_);
    if (request_) lynx_resource_request_release(request_);
  }

  void SetFetcher() {
    auto* fetcher = lynx_generic_resource_fetcher_create(this);
    lynx_generic_resource_fetcher_bind_fetch_resource_path(
        fetcher, [](auto* source, auto* request, auto* response) {
          auto* test = static_cast<EmbedderResourcePathTest*>(
              lynx_generic_resource_fetcher_get_user_data(source));
          test->request_ = request;
          test->response_ = response;
        });
    loader_.SetResourceFetcherHolder(
        std::make_shared<LynxResourceFetcherHolder>(fetcher));
    lynx_generic_resource_fetcher_release(fetcher);
  }

  void LoadPath() {
    loader_.LoadResourcePath(
        {.url = kUrl, .type = pub::LynxResourceType::kImage},
        [this](pub::LynxPathResponse& result) {
          ++calls_;
          result_ = result;
        });
  }

  void CompleteFetch() {
    lynx_resource_response_callback(response_);
    lynx_resource_response_release(response_);
    lynx_resource_request_release(request_);
    response_ = nullptr;
    request_ = nullptr;
  }

  static constexpr const char* kUrl = "https://example.invalid/cover.png";
  LynxResourceLoaderEmbedder loader_;
  lynx_resource_request_t* request_ = nullptr;
  lynx_resource_response_t* response_ = nullptr;
  int calls_ = 0;
  pub::LynxPathResponse result_;
};

TEST_F(EmbedderResourcePathTest, WorkerResponseIsDeliveredOnUIThread) {
  SetFetcher();
  LoadPath();
  ASSERT_NE(request_, nullptr);
  ASSERT_NE(response_, nullptr);
  EXPECT_STREQ(lynx_resource_request_get_url(request_), kUrl);
  EXPECT_EQ(lynx_resource_request_get_type(request_), kLynxResourceTypeImage);

  std::thread worker([this] {
    uint8_t path[] = {'/', 'p', 'n', 'g'};
    lynx_resource_response_set_code(response_, 0);
    lynx_resource_response_set_data(response_, path, sizeof(path), nullptr,
                                    nullptr);
    CompleteFetch();
  });
  worker.join();
  EXPECT_EQ(calls_, 0);
  fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_EQ(calls_, 1);
  EXPECT_TRUE(result_.Success());
  EXPECT_EQ(result_.path, "/png");
}

TEST_F(EmbedderResourcePathTest, MissingAndEmptyResponsesReportFailure) {
  LoadPath();
  EXPECT_EQ(calls_, 1);
  EXPECT_FALSE(result_.Success());

  SetFetcher();
  LoadPath();
  ASSERT_NE(response_, nullptr);
  lynx_resource_response_set_code(response_, 0);
  CompleteFetch();
  EXPECT_EQ(calls_, 2);
  EXPECT_FALSE(result_.Success());
  EXPECT_TRUE(result_.path.empty());

  LoadPath();
  ASSERT_NE(response_, nullptr);
  lynx_resource_response_set_code(response_, -42);
  lynx_resource_response_set_error_message(response_, "cache miss");
  CompleteFetch();
  EXPECT_EQ(calls_, 3);
  EXPECT_EQ(result_.err_code, -42);
  EXPECT_EQ(result_.err_msg, "cache miss");
}

TEST_F(EmbedderResourcePathTest, MissingFetcherReportsWorkerRequestOnUIThread) {
  std::thread worker([this] { LoadPath(); });
  worker.join();
  EXPECT_EQ(calls_, 0);

  fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_EQ(calls_, 1);
  EXPECT_EQ(result_.err_code, -1);
  EXPECT_EQ(result_.err_msg, "Resource path fetcher is unavailable");
}

}  // namespace
}  // namespace embedder
}  // namespace lynx
