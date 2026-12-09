// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <utility>
#include <vector>

#include "platform/embedder/frame_timing_listener_impl.h"
#include "platform/embedder/lynx_view_clients.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace embedder {
namespace {

struct RecordingFrameClient {
  RecordingFrameClient() {
    client.user_data = this;
    client.on_frame_timing = [](lynx_view_client_t* client, int64_t start,
                                int64_t finish) {
      static_cast<RecordingFrameClient*>(client->user_data)
          ->frames.emplace_back(start, finish);
    };
  }

  lynx_view_client_t client;
  std::vector<std::pair<int64_t, int64_t>> frames;
};

TEST(FrameTimingListenerImplTest, ForwardsNanosecondsToAllClientsOnce) {
  FrameTimingListenerImpl listener;
  RecordingFrameClient first;
  RecordingFrameClient second;
  lynx_view_client_t unbound;
  LynxViewClients first_clients(nullptr);
  LynxViewClients second_clients(nullptr);
  first_clients.AddClient(&unbound);
  first_clients.AddClient(&first.client);
  second_clients.AddClient(&second.client);
  listener.AddClient(&first_clients);
  listener.AddClient(&first_clients);
  listener.AddClient(&second_clients);

  const int64_t start = 1234567890123;
  const int64_t finish = start + 16666667;
  listener.OnFrameTiming(start, finish);

  ASSERT_EQ(first.frames.size(), 1u);
  ASSERT_EQ(second.frames.size(), 1u);
  EXPECT_EQ(first.frames.front(), std::make_pair(start, finish));
  EXPECT_EQ(second.frames.front(), first.frames.front());
}

TEST(FrameTimingListenerImplTest, ClientRemovalStopsOnlyThatCallback) {
  FrameTimingListenerImpl listener;
  RecordingFrameClient first;
  RecordingFrameClient second;
  LynxViewClients clients(nullptr);
  clients.AddClient(&first.client);
  clients.AddClient(&second.client);
  listener.AddClient(&clients);
  listener.OnFrameTiming(1, 2);

  clients.RemoveClient(&first.client);
  listener.OnFrameTiming(3, 4);

  ASSERT_EQ(first.frames.size(), 1u);
  ASSERT_EQ(second.frames.size(), 2u);
  EXPECT_EQ(second.frames.back(), std::make_pair(int64_t{3}, int64_t{4}));
}

TEST(FrameTimingListenerImplTest, DetachStopsFramesBeforeClientDestruction) {
  auto listener = std::make_shared<FrameTimingListenerImpl>();
  // The instrumentation service or an already queued task may retain it.
  std::shared_ptr<clay::FrameTimingListener> retained_listener = listener;
  RecordingFrameClient client;
  auto clients = std::make_unique<LynxViewClients>(nullptr);
  clients->AddClient(&client.client);
  listener->AddClient(clients.get());
  listener->OnFrameTiming(1, 2);

  listener->RemoveAllClients();
  listener->RemoveAllClients();
  retained_listener->OnFrameTiming(3, 4);
  ASSERT_EQ(client.frames.size(), 1u);
  clients.reset();
  listener.reset();
  retained_listener->OnFrameTiming(5, 6);
  EXPECT_EQ(client.frames.size(), 1u);
}

}  // namespace
}  // namespace embedder
}  // namespace lynx
