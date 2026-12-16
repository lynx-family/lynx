// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/lepus/bindings/resource/response_handler_in_lepus.h"

#include <vector>

#include "core/runtime/common/bindings/resource/response_promise.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {

namespace {
class TestDelegate : public runtime::ResponseHandlerProxy::Delegate {
 public:
  void InvokeResponsePromiseCallback(base::closure) override { FAIL(); }

  ResponseDispatcher GetResponseDispatcher() override {
    ++dispatcher_requests;
    return [](base::closure closure) { closure(); };
  }

  int dispatcher_requests = 0;
};
}  // namespace

TEST(ResponseHandlerInLepusTest, ListenerFiresWithoutHoldingHandler) {
  auto promise =
      std::make_shared<runtime::ResponsePromise<tasm::BundleResourceInfo>>();
  bool resource_callback_called = false;
  {
    TestDelegate delegate;
    auto handler = fml::MakeRefCounted<ResponseHandlerInLepus>(
        delegate, /*url=*/"test-url", promise);

    handler->AddResourceListener(
        [&resource_callback_called](tasm::BundleResourceInfo info) {
          resource_callback_called = true;
        });

    // Both the handler and the delegate go away before completion.
  }

  tasm::BundleResourceInfo info;
  info.url = "test-url";
  info.code = 200;
  promise->SetValue(info);

  EXPECT_TRUE(resource_callback_called);
}

TEST(ResponseHandlerInLepusTest, DeliversOnceInOrderIncludingLateListener) {
  for (int code : {LYNX_BUNDLE_RESOURCE_INFO_SUCCESS,
                   LYNX_BUNDLE_RESOURCE_INFO_REQUEST_FAILED}) {
    TestDelegate delegate;
    auto promise =
        std::make_shared<runtime::ResponsePromise<BundleResourceInfo>>();
    auto handler =
        fml::MakeRefCounted<ResponseHandlerInLepus>(delegate, "url", promise);
    EXPECT_EQ(delegate.dispatcher_requests, 0);
    std::vector<int> results;
    auto listen = [&](int id) {
      handler->AddResourceListener([&, id](BundleResourceInfo info) {
        EXPECT_EQ(info.code, code);
        results.push_back(id);
      });
    };
    listen(1);
    listen(2);
    EXPECT_EQ(delegate.dispatcher_requests, 2);
    promise->SetValue({"url", code});
    promise->SetValue({"url", LYNX_BUNDLE_RESOURCE_INFO_TIMEOUT});
    listen(3);
    EXPECT_EQ(delegate.dispatcher_requests, 3);
    EXPECT_EQ(results, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(handler->WaitAndGetResource(0).code, code);
  }
}

}  // namespace tasm
}  // namespace lynx
