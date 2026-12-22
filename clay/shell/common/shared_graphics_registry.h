// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_COMMON_SHARED_GRAPHICS_REGISTRY_H_
#define CLAY_SHELL_COMMON_SHARED_GRAPHICS_REGISTRY_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

namespace lynx::fml {
class TaskRunner;
}

namespace clay {

// The platform normalizes these fields before looking up a group. The IDs
// denote compatibility classes, not hashes of view properties or addresses.
struct GraphicsKey {
  enum class Backend { kD3D11Hardware, kD3D11Warp, kMetal };
  enum class Output { kWindow, kHeadless };
  enum class Renderer { kSkia, kSkity };
  enum class Adapter { kDefault, kHighPerformance, kLowPower, kExplicit };

  Backend backend;
  Output output;
  Renderer renderer;
  Adapter adapter = Adapter::kDefault;
  uint64_t adapter_id = 0;  // LUID or Metal registry ID for kExplicit.
  uint64_t context_config = 0;
  uint64_t abi_domain = 0;
  uint64_t host_domain = 0;

  bool operator<(const GraphicsKey& other) const;
};

class SharedGLContext;

class SharedGraphicsEnvironment {
 public:
  virtual ~SharedGraphicsEnvironment() = default;
  // Borrowed for the lifetime of a lease. A device-only environment cannot
  // host an engine until it supplies its own raster thread.
  virtual lynx::fml::TaskRunner* GetRasterTaskRunner() const { return nullptr; }
  virtual SharedGLContext* GetSharedGLContext() { return nullptr; }
};

class GraphicsEnvironmentLease;

class SharedGraphicsRegistry
    : public std::enable_shared_from_this<SharedGraphicsRegistry> {
 public:
  using Environment = std::unique_ptr<SharedGraphicsEnvironment>;
  using Lease = std::shared_ptr<const GraphicsEnvironmentLease>;
  using Acquired = std::function<void(Lease)>;
  using Initialized = std::function<void(Environment)>;
  using Initialize = std::function<void(const GraphicsKey&, Initialized)>;

  // Initialize runs outside the mutex. Publish only a verified device and
  // context, or return null on failure. The last lease releases the group.
  explicit SharedGraphicsRegistry(Initialize initialize);

  // Each success creates a separate lease. Copies of that lease may keep an
  // output or in-flight operation alive. A cache hit can call back inline;
  // waiters on initialization run on the thread that completes it.
  void AcquireAsync(const GraphicsKey& key, Acquired acquired);

 private:
  friend class GraphicsEnvironmentLease;
  struct Entry;
  void Finish(const std::shared_ptr<Entry>& entry, Environment environment);
  Lease MakeLeaseLocked(const std::shared_ptr<Entry>& entry);
  void Release(const std::shared_ptr<Entry>& entry);
  void MarkLost(const std::shared_ptr<Entry>& entry);

  const Initialize initialize_;
  std::mutex mutex_;
  std::map<GraphicsKey, std::shared_ptr<Entry>> groups_;
};

class GraphicsEnvironmentLease {
 public:
  ~GraphicsEnvironmentLease();
  GraphicsEnvironmentLease(const GraphicsEnvironmentLease&) = delete;
  GraphicsEnvironmentLease& operator=(const GraphicsEnvironmentLease&) = delete;

  SharedGraphicsEnvironment& environment() const;
  bool IsLost() const;
  void MarkLost() const;

 private:
  friend class SharedGraphicsRegistry;
  GraphicsEnvironmentLease(
      std::shared_ptr<SharedGraphicsRegistry> registry,
      std::shared_ptr<SharedGraphicsRegistry::Entry> entry);

  const std::shared_ptr<SharedGraphicsRegistry> registry_;
  const std::shared_ptr<SharedGraphicsRegistry::Entry> entry_;
};

}  // namespace clay

#endif  // CLAY_SHELL_COMMON_SHARED_GRAPHICS_REGISTRY_H_
