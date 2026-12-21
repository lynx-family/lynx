// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/platform/windows/egl/dcomp_first_frame.h"

#include <dxgi.h>

#include <utility>

namespace clay::egl {

struct DCompFirstFrame::Generation {
  std::unique_ptr<Registration> registration;
  std::function<HRESULT()> commit;
  Task request_redraw;
  bool committed = false;
  bool deferred = false;
};

struct DCompFirstFrame::Registration {
  Post post;
  std::weak_ptr<Generation> generation;
  HANDLE event = nullptr;
  PTP_WAIT wait = nullptr;

  static void CALLBACK OnSignal(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT,
                                TP_WAIT_RESULT) {
    auto* self = static_cast<Registration*>(context);
    self->post([weak = self->generation] {
      auto frame = weak.lock();
      if (!frame || !frame->commit) {
        return;
      }
      auto commit = std::exchange(frame->commit, {});
      auto redraw = std::move(frame->request_redraw);
      frame->registration.reset();
      frame->committed = SUCCEEDED(commit());
      if (frame->committed && frame->deferred) {
        redraw();
      }
    });
  }

  ~Registration() {
    if (wait) {
      SetThreadpoolWait(wait, nullptr, nullptr);
      // Only join a CPU callback copying a weak token to the render queue.
      // It never waits for Raster and does not call DXGI or DComp.
      WaitForThreadpoolWaitCallbacks(wait, TRUE);
      CloseThreadpoolWait(wait);
    }
    if (event) {
      CloseHandle(event);
    }
  }
};

DCompFirstFrame::DCompFirstFrame() = default;
DCompFirstFrame::~DCompFirstFrame() { Reset(); }

HRESULT DCompFirstFrame::Begin(const std::function<HRESULT(HANDLE)>& enqueue,
                               Post post, std::function<HRESULT()> commit,
                               Task request_redraw) {
  Reset();
  auto frame = std::make_shared<Generation>();
  frame->commit = std::move(commit);
  frame->request_redraw = std::move(request_redraw);
  auto registration = std::make_unique<Registration>();
  registration->post = std::move(post);
  registration->generation = frame;
  registration->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (!registration->event) {
    return HRESULT_FROM_WIN32(GetLastError());
  }
  registration->wait =
      CreateThreadpoolWait(Registration::OnSignal, registration.get(), nullptr);
  if (!registration->wait) {
    return HRESULT_FROM_WIN32(GetLastError());
  }
  HRESULT hr = enqueue(registration->event);
  if (FAILED(hr)) {
    return hr;
  }
  frame->registration = std::move(registration);
  generation_ = frame;
  SetThreadpoolWait(frame->registration->wait, frame->registration->event,
                    nullptr);
  return S_OK;
}

bool DCompFirstFrame::IsCommitted() const {
  return generation_ && generation_->committed;
}

bool DCompFirstFrame::DeferDrawIfPending() {
  if (generation_ && generation_->commit) {
    generation_->deferred = true;
    return true;
  }
  return false;
}

void DCompFirstFrame::Reset() { generation_.reset(); }

struct DCompPresentRetry::Pending {
  std::function<HRESULT()> attempt;
  PostLater later;
  DCompFirstFrame::Task redraw;
  unsigned delay_ms = 16;
  bool deferred = false;
};

void DCompPresentRetry::Schedule(std::function<HRESULT()> attempt,
                                 PostLater later,
                                 DCompFirstFrame::Task redraw) {
  pending_ = std::make_shared<Pending>(
      Pending{std::move(attempt), std::move(later), std::move(redraw)});
  Post(pending_);
}

void DCompPresentRetry::Post(const std::shared_ptr<Pending>& pending) {
  pending->later(pending->delay_ms, [weak = std::weak_ptr<Pending>(pending)] {
    auto state = weak.lock();
    if (!state) {
      return;
    }
    HRESULT hr = state->attempt();
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
      if (state->delay_ms < 128) {
        state->delay_ms *= 2;
      }
      Post(state);
      return;
    }
    state->attempt = {};
    state->later = {};
    auto redraw = std::move(state->redraw);
    if (hr == S_OK && state->deferred) {
      redraw();
    }
  });
}

bool DCompPresentRetry::DeferDrawIfPending() {
  if (!pending_ || !pending_->attempt) {
    return false;
  }
  pending_->deferred = true;
  return true;
}

}  // namespace clay::egl
