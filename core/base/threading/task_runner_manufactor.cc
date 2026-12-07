// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/base/threading/task_runner_manufactor.h"

#include <algorithm>
#include <condition_variable>
#include <unordered_map>
#include <utility>
#include <vector>

// TODO(zhengsenyao): move it to tasm source_set
#include "base/include/compiler_specific.h"
#include "base/include/fml/concurrent_message_loop.h"
#include "base/include/fml/concurrent_message_loop_backend.h"
#include "base/include/fml/message_loop.h"
#include "base/include/log/logging.h"
#include "base/include/no_destructor.h"
#include "core/base/threading/js_thread_config_getter.h"
#include "core/base/threading/vsync_monitor.h"
#include "core/renderer/utils/lynx_env.h"  // nogncheck

#ifdef OS_ANDROID
#include <sys/types.h>
#include <unistd.h>

#include "core/base/android/device_utils_android.h"
#endif

#if defined(OS_IOS) || defined(OS_OSX)
#include <pthread.h>
#endif

#ifdef OS_WIN
#include "base/include/fml/platform/win/task_runner_win32.h"
#endif

namespace lynx {
namespace base {

namespace {

inline size_t GetMaxThreadsAllowed() {
  // Reserve two threads for the UI thread and the JS thread.
  constexpr size_t kReservedThreadCount = 2;
  constexpr size_t kMinThreadCount = 2;

  static size_t cpu_cores =
      static_cast<size_t>(std::thread::hardware_concurrency());

  static size_t remaining_thread_count =
      cpu_cores >= kReservedThreadCount ? cpu_cores - kReservedThreadCount : 0;

  static size_t max_thread_count =
      std::max(remaining_thread_count, kMinThreadCount);

  return max_thread_count;
}

inline bool& HasInit() {
  static bool has_init = false;
  return has_init;
}

inline std::condition_variable& GetUIInitCV() {
  static base::NoDestructor<std::condition_variable> ui_thread_init_cv_;
  return *ui_thread_init_cv_;
}

#if !defined(OS_WIN)
// fix for unused function error.
inline std::mutex& GetUIThreadMutex() {
  static base::NoDestructor<std::mutex> ui_thread_init_mutex;
  return *ui_thread_init_mutex;
}

// Detects whether the current thread is the OS main thread.
// On platforms where Lynx UIThread is conventionally the OS main thread
// (iOS / macOS / Android), this is used by `UIThread::GetRunner` to
// safely self-init when `UIThread::Init` has not been called yet, avoiding
// a self-deadlock on the condition variable.
inline bool IsOSMainThread() {
#if defined(ENABLE_HEADLESS)
  return false;
#elif defined(OS_IOS) || defined(OS_OSX)
  return pthread_main_np() != 0;
#elif defined(OS_ANDROID)
  return ::getpid() == ::gettid();
#else
  // OS_HARMONY and other platforms: the rendering / UI thread is not
  // necessarily the OS main thread (e.g. Harmony injects an external
  // loop via UIThread::Init(loop), embedder uses InitTaskRunner with
  // a delegate). Be conservative here and keep the wait-for-init path.
  return false;
#endif
}
#endif

inline fml::RefPtr<fml::TaskRunner>& GetUITaskRunner() {
// win need use fml::TaskRunnerWin32
#ifdef OS_WIN
  static base::NoDestructor<fml::RefPtr<fml::TaskRunner>> runner(
      fml::TaskRunnerWin32::Create());
#else
  // other platform, UIThread::Init init ui thread loop and set runner here
  static base::NoDestructor<fml::RefPtr<fml::TaskRunner>> runner;
#endif
  return *runner;
}

class ThreadGroup {
 public:
  fml::RefPtr<fml::TaskRunner> GetTaskRunner(size_t thread_index) {
    size_t index = thread_index % max_count_;
    {
      std::lock_guard<std::mutex> lock(thread_group_mutex_);
      auto it = thread_groups_.find(index);
      if (it == thread_groups_.end()) {
        auto new_thread = std::make_unique<fml::Thread>(
            GetJSThreadConfig(prefix_name_ + std::to_string(index)));
        auto task_runner = new_thread->GetTaskRunner();
        thread_groups_.emplace(index, std::move(new_thread));
        LOGI("ThreadGroup for " << prefix_name_ << ", max_count:" << max_count_
                                << ", new thread for index:" << index);
        return task_runner;
      }
      return it->second->GetTaskRunner();
    }
  }

 private:
  friend class base::NoDestructor<ThreadGroup>;
  size_t max_count_;
  std::string prefix_name_;
  std::unordered_map<size_t, std::unique_ptr<fml::Thread>> thread_groups_;
  std::mutex thread_group_mutex_;

  ThreadGroup(const std::string& prefix_name, size_t max_count) {
    max_count_ = max_count;
    prefix_name_ = prefix_name;
  }
};

inline size_t GetMultiTASMThreadCacheSize() {
  static size_t max_thread_count = GetMaxThreadsAllowed();
  static size_t multi_tasm_thread_cache_size =
      std::min(static_cast<size_t>(tasm::LynxEnv::GetInstance().GetLongEnv(
                   tasm::LynxEnv::Key::MULTI_TASM_THREAD_SIZE,
                   static_cast<int>(max_thread_count))),
               max_thread_count);
  return multi_tasm_thread_cache_size;
}

inline size_t GetMultiLayoutThreadCacheSize() {
  // The Layout process takes less time in most scenarios, so it is not
  // necessary to set a high number of threads
  static const size_t kDefaultLayoutThreadCacheMaxSize = 3;
  static size_t max_thread_count =
      std::min(kDefaultLayoutThreadCacheMaxSize, GetMaxThreadsAllowed());

  static size_t multi_layout_thread_cache_size =
      std::min(static_cast<size_t>(tasm::LynxEnv::GetInstance().GetLongEnv(
                   tasm::LynxEnv::Key::MULTI_LAYOUT_THREAD_SIZE,
                   static_cast<int>(max_thread_count))),
               max_thread_count);
  return multi_layout_thread_cache_size;
}

inline ThreadGroup& GetJSGroupThreadCache(const std::string& prefix_name,
                                          size_t max_count) {
  static base::NoDestructor<ThreadGroup> js_thread_cache{
      prefix_name,
      max_count > 0 ? max_count : std::thread::hardware_concurrency()};
  return *js_thread_cache;
}

inline ThreadGroup& GetTASMThreadCache(const std::string& prefix_name) {
  static size_t tasm_thread_max_count = GetMultiTASMThreadCacheSize();
  static base::NoDestructor<ThreadGroup> tasm_thread_cache{
      prefix_name, tasm_thread_max_count};
  return *tasm_thread_cache;
}

inline ThreadGroup& GetLayoutThreadCache(const std::string& prefix_name) {
  static size_t layout_thread_max_count = GetMultiLayoutThreadCacheSize();
  static base::NoDestructor<ThreadGroup> layout_thread_cache{
      prefix_name, layout_thread_max_count};
  return *layout_thread_cache;
}

static size_t GetConcurrentLoopHighPriorityWorkerCount() {
  constexpr size_t min_count = 1;
  const size_t max_count =
      std::max(min_count, size_t(std::thread::hardware_concurrency()));
  size_t count = max_count;
#if defined(OS_ANDROID) && !defined(ENABLE_HEADLESS)
  size_t percent =
      std::clamp(tasm::LynxEnv::GetInstance().GetLongEnv(
                     tasm::LynxEnv::Key::
                         CONCURRENT_LOOP_HIGH_PRIORITY_WORKER_COUNT_PERCENT,
                     0),
                 0L, 100L);
  if (percent > 0) {
    count = max_count * percent / 100;
  } else if (!android::DeviceUtilsAndroid::Is64BitDevice()) {
    count = max_count / 2;
  }
#endif
  return std::clamp(count, min_count, max_count);
}

// The backend of a concurrent loop is chosen when the loop is created, so the
// switch has to be read before the first process level concurrent loop is
// created. Later changes to the switch do not take effect.
void SelectConcurrentLoopBackend() {
  static const bool selected = []() {
    fml::SetSystemBackendEnabled(
        tasm::LynxEnv::GetInstance().EnableSystemConcurrentLoopBackend());
    return true;
  }();
  (void)selected;
}

}  // namespace

inline fml::RefPtr<fml::TaskRunner>& GetUIVSyncTaskRunner() {
  static base::NoDestructor<fml::RefPtr<fml::TaskRunner>> runner;
  return *runner;
}

fml::RefPtr<fml::TaskRunner>& UIThread::GetRunner(
    bool enable_vsync_aligned_msg_loop) {
#if !defined(OS_WIN)
  if (!HasInit()) {
    if (IsOSMainThread()) {
      // Self-init fallback for OS main thread to avoid self-deadlock when
      // `GetRunner` is called before `UIThread::Init`. This only applies on
      // platforms where the UI thread == OS main thread; embedder /
      // delegate-driven setups must complete `InitTaskRunner` (or `Init`)
      // before this point and will not reach here.
      LOGI("UIThread::GetRunner self-init on OS main thread.");
      UIThread::Init();
    } else {
      LOGI("Waiting for UIThread to initialize.");
      std::unique_lock<std::mutex> local_lock(GetUIThreadMutex());
      GetUIInitCV().wait(local_lock);
    }
  }
#endif
  return enable_vsync_aligned_msg_loop ? GetUIVSyncTaskRunner()
                                       : GetUITaskRunner();
}

void UIThread::Init(void* platform_loop) {
  if (HasInit()) {
    return;
  }
  GetUITaskRunner() =
      fml::MessageLoop::EnsureInitializedForCurrentThread(platform_loop)
          .GetTaskRunner();

#if defined(OS_ANDROID) || (OS_IOS)
  auto vsync_monitor = base::VSyncMonitor::Create();
  vsync_monitor->BindToCurrentThread();
  vsync_monitor->Init();
  GetUITaskRunner()->GetLoop()->SetVSyncRequest(
      [vsync_monitor](fml::VSyncCallback vsync_callback) {
        vsync_monitor->RequestVSyncOnUIThread(
            [vsync_callback = std::move(vsync_callback)](
                int64_t frame_start_time_ns, int64_t frame_target_time_ns) {
              vsync_callback(frame_start_time_ns, frame_target_time_ns);
            });
      });
  GetUIVSyncTaskRunner() =
      fml::MakeRefCounted<fml::TaskRunner>(GetUITaskRunner()->GetLoop(), true);
#endif
  HasInit() = true;
  GetUIInitCV().notify_all();
}

void UIThread::InitTaskRunner(fml::TaskRunnerDelegate* task_runner_delegate) {
  if (HasInit()) {
    return;
  }
  if (task_runner_delegate) {
    GetUITaskRunner() = fml::MakeRefCounted<fml::TaskRunner>(nullptr);
    GetUITaskRunner()->SetDelegate(task_runner_delegate);
    HasInit() = true;
    GetUIInitCV().notify_all();
  } else {
    Init();
  }
}

TaskRunnerManufactor::TaskRunnerManufactor(ThreadStrategyForRendering strategy,
                                           bool enable_multi_tasm_thread,
                                           bool enable_multi_layout_thread,
                                           bool enable_vsync_aligned_msg_loop,
                                           bool enable_async_thread_cache,
                                           bool enable_js_thread,
                                           std::string js_group_thread_name)
    : thread_strategy_(strategy),
      enable_multi_tasm_thread_(enable_multi_tasm_thread),
      js_group_thread_name_(std::move(js_group_thread_name)) {
  LOGI("TaskRunnerManufactor setThreadStrategy:"
       << strategy << ", multi_tasm:" << enable_multi_tasm_thread
       << ", async_thread_cache:" << enable_async_thread_cache);
  static size_t current_label = 0;
  label_ = ++current_label;

  switch (strategy) {
    case ALL_ON_UI: {
      StartUIThread(enable_vsync_aligned_msg_loop);
      StartJSThread(enable_js_thread);
      CreateTASMRunner(ui_task_runner_->GetLoop(),
                       enable_vsync_aligned_msg_loop);
      layout_task_runner_ = tasm_task_runner_;
    } break;
    case MOST_ON_TASM: {
      StartUIThread(enable_vsync_aligned_msg_loop);
      StartJSThread(enable_js_thread);
      CreateTASMRunner(StartTASMThread(), enable_vsync_aligned_msg_loop);
      layout_task_runner_ = tasm_task_runner_;
    } break;
    case PART_ON_LAYOUT: {
      StartUIThread(enable_vsync_aligned_msg_loop);
      StartJSThread(enable_js_thread);
      CreateTASMRunner(ui_task_runner_->GetLoop(),
                       enable_vsync_aligned_msg_loop);
      StartLayoutThread(enable_multi_layout_thread);
    } break;
    case MULTI_THREADS: {
      StartUIThread(enable_vsync_aligned_msg_loop);
      StartJSThread(enable_js_thread);
      CreateTASMRunner(StartTASMThread(), enable_vsync_aligned_msg_loop);
      StartLayoutThread(enable_multi_layout_thread);
    } break;
    default:
      break;
  }
}

fml::RefPtr<fml::TaskRunner> TaskRunnerManufactor::GetJSRunner(
    const std::string& js_group_thread_name) {
  static constexpr const char* js_thread_name = "Lynx_JS";
  if (js_group_thread_name.empty()) {
    static base::NoDestructor<fml::Thread> js_thread(
        GetJSThreadConfig(js_thread_name));
    return js_thread->GetTaskRunner();
  } else {
    unsigned char group_thread_name_last_char =
        static_cast<unsigned char>(js_group_thread_name.back());
    static auto js_thread_count = tasm::LynxEnv::GetInstance().GetLongEnv(
        tasm::LynxEnv::Key::MULTI_JS_THREAD_COUNT,
        std::thread::hardware_concurrency());
    return GetJSGroupThreadCache(js_thread_name, js_thread_count)
        .GetTaskRunner(group_thread_name_last_char);
  }
}

fml::RefPtr<fml::TaskRunner> TaskRunnerManufactor::GetTASMTaskRunner() {
  return tasm_task_runner_;
}

fml::RefPtr<fml::TaskRunner> TaskRunnerManufactor::GetLayoutTaskRunner() {
  return layout_task_runner_;
}

fml::RefPtr<fml::TaskRunner> TaskRunnerManufactor::GetUITaskRunner() {
  return ui_task_runner_;
}

fml::RefPtr<fml::TaskRunner> TaskRunnerManufactor::GetJSTaskRunner() {
  return js_task_runner_;
}

ThreadStrategyForRendering TaskRunnerManufactor::GetManufactorStrategy() {
  return thread_strategy_;
}

void TaskRunnerManufactor::OnThreadStrategyUpdated(
    ThreadStrategyForRendering new_strategy) {
  thread_strategy_ = new_strategy;
}

void TaskRunnerManufactor::StartUIThread(bool enable_vsync_aligned_msg_loop) {
  ui_task_runner_ = UIThread::GetRunner(enable_vsync_aligned_msg_loop);
}

void TaskRunnerManufactor::CreateTASMRunner(
    fml::RefPtr<fml::MessageLoopImpl> loop,
    bool enable_vsync_aligned_msg_loop) {
#if defined(OS_WIN)
  tasm_task_runner_ = ui_task_runner_;
  return;
#elif defined(OS_LINUX) && !ENABLE_UNITTESTS
  tasm_task_runner_ = ui_task_runner_;
  return;
#elif (defined(OS_HARMONY) || defined(OS_ANDROID)) && defined(ENABLE_HEADLESS)
  tasm_task_runner_ = ui_task_runner_;
  return;
#endif
  if (!loop) {
    // Only under ALL_ON_UI and PART_ON_LAYOUT strategies, if the UI TaskRunner
    // has a delegate set and there is no loop, use the UI task runner directly.
    if (thread_strategy_ == ALL_ON_UI || thread_strategy_ == PART_ON_LAYOUT) {
      tasm_task_runner_ = ui_task_runner_;
      return;
    }
    LOGW("CreateTASMRunner got null loop under unexpected strategy ("
         << thread_strategy_ << "); falling back to UI task runner.");
    tasm_task_runner_ = ui_task_runner_;
    return;
  }

  tasm_task_runner_ = fml::MakeRefCounted<fml::TaskRunner>(
      std::move(loop), enable_vsync_aligned_msg_loop);
}

fml::RefPtr<fml::MessageLoopImpl> TaskRunnerManufactor::StartTASMThread() {
  static constexpr const char* tasm_thread_name = "Lynx_TASM";
  if (enable_multi_tasm_thread_) {
    tasm_loop_ =
        GetTASMThreadCache(tasm_thread_name).GetTaskRunner(label_)->GetLoop();
  } else {
    static base::NoDestructor<fml::Thread> tasm_thread(
        fml::Thread::ThreadConfig(tasm_thread_name,
                                  fml::Thread::ThreadPriority::HIGH, nullptr));
    tasm_loop_ = tasm_thread->GetLoop();
  }

  return tasm_loop_;
}

fml::RefPtr<fml::MessageLoopImpl> TaskRunnerManufactor::GetTASMLoop() {
  return tasm_loop_ ? tasm_loop_ : StartTASMThread();
}

void TaskRunnerManufactor::StartLayoutThread(bool enable_multi_layout_thread) {
  static constexpr const char* layout_thread_name = "Lynx_Layout";
  if (enable_multi_layout_thread) {
    layout_task_runner_ = fml::MakeRefCounted<fml::TaskRunner>(
        GetLayoutThreadCache(layout_thread_name)
            .GetTaskRunner(label_)
            ->GetLoop());
  } else {
    static base::NoDestructor<fml::Thread> layout_thread(
        fml::Thread::ThreadConfig(layout_thread_name,
                                  fml::Thread::ThreadPriority::HIGH, nullptr));

    layout_task_runner_ = fml::MakeRefCounted<fml::TaskRunner>(
        layout_thread->GetTaskRunner()->GetLoop());
  }
}

void TaskRunnerManufactor::StartJSThread(bool enable_js_thread) {
  if (!enable_js_thread) {
    js_task_runner_ = ui_task_runner_;
    return;
  }
#if LYNX_ENABLE_FROZEN_MODE
  js_task_runner_ = ui_task_runner_;
#else
  js_task_runner_ = GetJSRunner(js_group_thread_name_);
#endif
}

fml::Thread TaskRunnerManufactor::CreateJSWorkerThread(
    const std::string& worker_name) {
  std::string thread_name = std::string("Lynx_JS_Worker-") + worker_name;
  return fml::Thread(thread_name);
}

void TaskRunnerManufactor::PostTaskToConcurrentLoop(base::closure task,
                                                    ConcurrentTaskType type) {
  GetConcurrentLoop(type).PostTask(std::move(task));
}

bool TaskRunnerManufactor::IsOnConcurrentLoopWorker(ConcurrentTaskType type) {
  return GetConcurrentLoop(type).RunsTasksOnCurrentThreadWorker();
}

fml::ConcurrentMessageLoop& TaskRunnerManufactor::GetConcurrentLoop(
    ConcurrentTaskType type) {
  SelectConcurrentLoopBackend();
  switch (type) {
    case ConcurrentTaskType::HIGH_PRIORITY: {
      static base::NoDestructor<fml::ConcurrentMessageLoop> high_priority_loop(
          "LynxHighTask", fml::Thread::ThreadPriority::HIGH,
          GetConcurrentLoopHighPriorityWorkerCount());
      return *high_priority_loop;
    }
    case ConcurrentTaskType::NORMAL_PRIORITY: {
      constexpr size_t normal_worker_count = 1;
      static base::NoDestructor<fml::ConcurrentMessageLoop>
          normal_priority_loop("LynxNormalTask",
                               fml::Thread::ThreadPriority::NORMAL,
                               normal_worker_count);
      return *normal_priority_loop;
    }
  }
  LOGF("Unknown concurrent task type: " << static_cast<int>(type));
}

}  // namespace base
}  // namespace lynx

extern "C" LYNX_EXPORT void LynxPostTaskToNormalPriorityWorker(
    void (*task)(void*), void* context) {
  if (task == nullptr) {
    return;
  }
  lynx::base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
      [task, context]() { task(context); },
      lynx::base::ConcurrentTaskType::NORMAL_PRIORITY);
}

extern "C" LYNX_EXPORT bool LynxIsOnNormalPriorityWorker() {
  return lynx::base::TaskRunnerManufactor::IsOnConcurrentLoopWorker(
      lynx::base::ConcurrentTaskType::NORMAL_PRIORITY);
}
