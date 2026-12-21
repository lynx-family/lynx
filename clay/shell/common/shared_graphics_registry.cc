// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/shell/common/shared_graphics_registry.h"

#include <atomic>
#include <tuple>
#include <utility>
#include <vector>

namespace clay {

bool GraphicsKey::operator<(const GraphicsKey& other) const {
  const auto fields = [](const GraphicsKey& k) {
    return std::tie(k.backend, k.output, k.renderer, k.adapter, k.adapter_id,
                    k.context_config, k.abi_domain, k.host_domain);
  };
  return fields(*this) < fields(other);
}

struct SharedGraphicsRegistry::Entry {
  explicit Entry(GraphicsKey key) : key(key) {}

  const GraphicsKey key;
  // A null environment is initializing; once published it is immutable.
  Environment environment;
  std::vector<Acquired> waiters;
  size_t leases = 0;
  std::atomic<bool> lost{false};
};

SharedGraphicsRegistry::SharedGraphicsRegistry(Initialize initialize)
    : initialize_(std::move(initialize)) {}

void SharedGraphicsRegistry::AcquireAsync(const GraphicsKey& key,
                                          Acquired acquired) {
  // An inline callback can release the caller's last registry reference.
  auto self = shared_from_this();
  std::shared_ptr<Entry> entry;
  Lease lease;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = groups_.find(key);
    if (it == groups_.end()) {
      entry = std::make_shared<Entry>(key);
      entry->waiters.push_back(std::move(acquired));
      groups_.emplace(key, entry);
    } else if (!it->second->environment) {
      it->second->waiters.push_back(std::move(acquired));
      return;
    } else {
      lease = MakeLeaseLocked(it->second);
    }
  }
  if (lease) {
    acquired(std::move(lease));
  } else {
    initialize_(entry->key, [self, group = std::weak_ptr<Entry>(entry)](
                                Environment environment) mutable {
      // The backend may retain the consumed completion. It must
      // not pin an old generation after delivering the result.
      auto registry = std::move(self);
      auto entry = group.lock();
      if (registry && entry) {
        registry->Finish(entry, std::move(environment));
      }
    });
  }
}

void SharedGraphicsRegistry::Finish(const std::shared_ptr<Entry>& entry,
                                    Environment environment) {
  std::vector<Acquired> waiters;
  std::vector<Lease> leases;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    waiters.swap(entry->waiters);
    if (environment) {
      entry->environment = std::move(environment);
      // Reserve every waiter's lease before dispatch. The first callback may
      // release its lease and reenter the registry before the next one runs.
      for (size_t i = 0; i < waiters.size(); ++i) {
        leases.push_back(MakeLeaseLocked(entry));
      }
    } else {
      groups_.erase(entry->key);
    }
  }
  for (size_t i = 0; i < waiters.size(); ++i) {
    waiters[i](leases.empty() ? nullptr : std::move(leases[i]));
  }
}

SharedGraphicsRegistry::Lease SharedGraphicsRegistry::MakeLeaseLocked(
    const std::shared_ptr<Entry>& entry) {
  ++entry->leases;
  return Lease(new GraphicsEnvironmentLease(shared_from_this(), entry));
}

void SharedGraphicsRegistry::Release(const std::shared_ptr<Entry>& entry) {
  std::lock_guard<std::mutex> lock(mutex_);
  // MarkLost already detached the old entry. Its last lease must not
  // erase a replacement group with the same key.
  if (--entry->leases == 0 && !entry->lost.load()) {
    groups_.erase(entry->key);
  }
}

void SharedGraphicsRegistry::MarkLost(const std::shared_ptr<Entry>& entry) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!entry->lost.exchange(true)) {
    // Called while holding a lease. Detach immediately so new acquisitions
    // can recover; existing holders keep this generation alive until release.
    groups_.erase(entry->key);
  }
}

GraphicsEnvironmentLease::GraphicsEnvironmentLease(
    std::shared_ptr<SharedGraphicsRegistry> registry,
    std::shared_ptr<SharedGraphicsRegistry::Entry> entry)
    : registry_(std::move(registry)), entry_(std::move(entry)) {}

GraphicsEnvironmentLease::~GraphicsEnvironmentLease() {
  registry_->Release(entry_);
}

SharedGraphicsEnvironment& GraphicsEnvironmentLease::environment() const {
  return *entry_->environment;
}

bool GraphicsEnvironmentLease::IsLost() const { return entry_->lost.load(); }

void GraphicsEnvironmentLease::MarkLost() const { registry_->MarkLost(entry_); }

}  // namespace clay
