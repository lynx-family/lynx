// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define FML_USED_ON_EMBEDDER

#include "base/include/fml/message_loop_task_queues.h"

#include <algorithm>
#include <iostream>
#include <memory>

#include "base/include/fml/make_copyable.h"
#include "base/include/fml/task_source.h"

namespace lynx {
namespace fml {

TaskQueueEntry::TaskQueueEntry(TaskQueueId created_for_arg,
                               bool is_aligned_with_vsync)
    : subsumed_by(_kUnmerged),
      created_for(created_for_arg),
      is_aligned_with_vsync_(is_aligned_with_vsync) {
  wakeable = NULL;
  task_observers = TaskObservers();
  task_source = std::make_unique<TaskSource>(created_for);
}

MessageLoopTaskQueues* MessageLoopTaskQueues::GetInstance() {
  static base::NoDestructor<MessageLoopTaskQueues> instance;
  return instance.get();
}

TaskQueueId MessageLoopTaskQueues::CreateTaskQueue(
    bool is_vsync_aligned_task_queue) {
  std::lock_guard guard(queue_mutex_);
  TaskQueueId loop_id = TaskQueueId(task_queue_id_counter_);
  ++task_queue_id_counter_;
  queue_entries_[loop_id] =
      std::make_unique<TaskQueueEntry>(loop_id, is_vsync_aligned_task_queue);
  return loop_id;
}

MessageLoopTaskQueues::MessageLoopTaskQueues()
    : task_queue_id_counter_(0), order_(0) {}

MessageLoopTaskQueues::~MessageLoopTaskQueues() = default;

void MessageLoopTaskQueues::Dispose(TaskQueueId queue_id) {
  DisposeQueue(queue_id, _kUnmerged);
}

void MessageLoopTaskQueues::DisposeQueue(TaskQueueId queue_id,
                                         TaskQueueId inbox) {
  // Destroy entries after releasing queue_mutex_ because observer/task-source
  // teardown may re-enter MessageLoopTaskQueues via RegisterTask().
  std::vector<std::unique_ptr<TaskQueueEntry>> entries_to_dispose;
  {
    std::lock_guard guard(queue_mutex_);
    if (inbox != _kUnmerged) {
      queue_entries_.at(inbox)->pending_disposals->erase(queue_id);
    }
    auto subsumed_set = std::move(queue_entries_.at(queue_id)->owner_of);
    entries_to_dispose.reserve(subsumed_set.size() + 1);
    // Preserve the old teardown order: destroy subsumed queues before the
    // owner queue, and keep the subsumed destruction order stable.
    entries_to_dispose.push_back(std::move(queue_entries_.at(queue_id)));
    queue_entries_.erase(queue_id);
    for (auto it = subsumed_set.rbegin(); it != subsumed_set.rend(); ++it) {
      auto subsumed = *it;
      entries_to_dispose.push_back(std::move(queue_entries_.at(subsumed)));
      queue_entries_.erase(subsumed);
    }
  }
}

void MessageLoopTaskQueues::DisposeTasks(TaskQueueId queue_id) {
  // Drain tasks under queue_mutex_, but destroy captured closures after
  // unlocking to avoid deadlocking on re-entrant RegisterTask() calls.
  std::vector<TaskSource::PendingTasks> pending_tasks;
  {
    std::lock_guard guard(queue_mutex_);
    const auto& queue_entry = queue_entries_.at(queue_id);
    // TODO(zhengsenyao): Uncomment DCHECK code when DCHECK available.
    // DCHECK(queue_entry->subsumed_by == _kUnmerged);
    auto& subsumed_set = queue_entry->owner_of;
    pending_tasks.reserve(subsumed_set.size() + 1);
    // Preserve the old task teardown order: destroy the owner queue tasks
    // before the subsumed queue tasks, and keep subsumed teardown stable.
    for (auto it = subsumed_set.rbegin(); it != subsumed_set.rend(); ++it) {
      auto subsumed = *it;
      pending_tasks.push_back(
          queue_entries_.at(subsumed)->task_source->TakePendingTasks());
    }
    pending_tasks.push_back(queue_entry->task_source->TakePendingTasks());
  }
}

void MessageLoopTaskQueues::RegisterTask(TaskQueueId queue_id,
                                         base::closure task,
                                         fml::TimePoint target_time,
                                         fml::TaskSourceGrade task_source_grade,
                                         bool instant_task_hint) {
  std::lock_guard guard(queue_mutex_);
  RegisterTaskUnlocked(*queue_entries_.at(queue_id), std::move(task),
                       target_time, task_source_grade, instant_task_hint);
}

namespace {
bool MayDispatchElsewhere(const TaskQueueEntry& entry) {
  // Even after unmerge, the previous consumer may still be notifying an
  // observer from its dispatch snapshot.
  return entry.subsumed_by != _kUnmerged || !entry.owner_of.empty() ||
         (entry.was_merged && !entry.task_observers.empty());
}
}  // namespace

void MessageLoopTaskQueues::CloseInternalQueue(TaskQueueId internal) {
  TaskSource::PendingTasks pending;
  std::vector<TaskQueueId> disposals;
  {
    std::lock_guard guard(queue_mutex_);
    auto& inbox = *queue_entries_.at(internal);
    // A previously merged inbox can have a callback in flight on another loop.
    if (inbox.was_merged) {
      return;
    }
    if (inbox.pending_disposals) {
      for (auto id : *inbox.pending_disposals) {
        auto it = queue_entries_.find(id);
        if (it == queue_entries_.end()) {
          continue;
        }
        if (MayDispatchElsewhere(*it->second)) {
          return;  // Keep the existing deferred disposal and merge lifetime.
        }
        disposals.push_back(id);
      }
      for (auto id : disposals) {
        queue_entries_.at(id)->disposal_claimed = true;
      }
      inbox.pending_disposals.reset();
    }
    inbox.inbox_closed = true;
    pending = inbox.task_source->TakePendingTasks();
  }
  // Only these runners have already been destroyed. Their cleanup callbacks
  // were discarded with the inbox. Never flush a retained runner's queue.
  for (auto id : disposals) {
    DisposeTasks(id);
    Dispose(id);
  }
}

bool MessageLoopTaskQueues::TryRegisterTask(TaskQueueId queue_id,
                                            base::closure&& task,
                                            fml::TimePoint target_time,
                                            TaskSourceGrade task_source_grade,
                                            bool instant_task_hint,
                                            TaskQueueId retiring) {
  std::lock_guard guard(queue_mutex_);
  auto& inbox = *queue_entries_.at(queue_id);
  const bool closed = inbox.inbox_closed && !inbox.was_merged;
  // A retained runner may have joined a live owner after its thread exited.
  // Preserve deferred disposal while that owner can still use the queue.
  if (retiring != _kUnmerged) {
    auto it = queue_entries_.find(retiring);
    if (it == queue_entries_.end()) {
      return true;  // A merged owner has already disposed this queue.
    }
    auto& runner = *it->second;
    if (closed && !MayDispatchElsewhere(runner)) {
      runner.disposal_claimed = true;
      return false;
    }
    if (!inbox.pending_disposals) {
      inbox.pending_disposals = std::make_unique<std::set<TaskQueueId>>();
    }
    inbox.pending_disposals->insert(retiring);
  } else if (closed) {
    return false;
  }
  RegisterTaskUnlocked(inbox, std::move(task), target_time, task_source_grade,
                       instant_task_hint);
  return true;
}

void MessageLoopTaskQueues::RegisterTaskUnlocked(
    TaskQueueEntry& entry, base::closure&& task, fml::TimePoint target_time,
    TaskSourceGrade task_source_grade, bool instant_task_hint) {
  size_t order = order_++;
  entry.task_source->RegisterTask(
      {order, std::move(task), target_time, task_source_grade});
  const auto queue_id = entry.created_for;
  TaskQueueId loop_to_wake = queue_id;
  if (entry.subsumed_by != _kUnmerged) {
    loop_to_wake = entry.subsumed_by;
  }
  if (loop_to_wake == queue_id) {
    // A task was just added to queue_id, no need to check
    // HasPendingTasksUnlocked(loop_to_wake)
    if (instant_task_hint) {
      // WakeUp immediately using 0 time point.
      WakeUpUnlocked(entry, fml::TimePoint());
    } else {
      WakeUpUnlocked(entry, GetNextWakeTimeUnlocked(loop_to_wake));
    }
  } else if (HasPendingTasksUnlocked(loop_to_wake)) {
    WakeUpUnlocked(loop_to_wake, GetNextWakeTimeUnlocked(loop_to_wake));
  }
}

bool MessageLoopTaskQueues::IsTaskQueueRunningOnGivenMessageLoop(
    Wakeable* loop, TaskQueueId queue_id) {
  std::lock_guard guard(queue_mutex_);

  auto& entry = queue_entries_.at(queue_id);

  if (entry->subsumed_by == _kUnmerged) {
    // If the TaskQueue has not been merged with another queue,
    // simply check whether the wakeable is the same as the given loop.
    return entry->wakeable == loop;
  }

  // If the TaskQueue has been merged with another queue, we should check the
  // owner's wakeable instead.
  return queue_entries_.at(entry->subsumed_by)->wakeable == loop;
}

bool MessageLoopTaskQueues::IsTaskQueueAlignedWithVSync(TaskQueueId queue_id) {
  std::lock_guard guard(queue_mutex_);
  return queue_entries_.at(queue_id)->IsAlignedWithVSync();
}

bool MessageLoopTaskQueues::HasPendingTasks(TaskQueueId queue_id) const {
  std::lock_guard guard(queue_mutex_);
  return HasPendingTasksUnlocked(queue_id);
}

bool MessageLoopTaskQueues::HasTaskToRun(
    const std::vector<TaskQueueId>& queue_ids, fml::TimePoint from_time) const {
  std::lock_guard guard(queue_mutex_);
  return HasPendingTasksUnlocked(queue_ids) &&
         PeekNextTaskUnlocked(queue_ids).task.GetTargetTime() <= from_time;
}

base::closure MessageLoopTaskQueues::GetNextTaskToRun(
    const std::vector<TaskQueueId>& queue_ids, fml::TimePoint from_time,
    std::vector<const base::closure*>* observers) {
  base::closure result;

  struct TopTaskInfo {
    const TaskQueueEntry& queue_entry;
    const DelayedTask& task;
  };

  std::optional<TopTaskInfo> top_task;
  auto update_top_task_from_queue_entry =
      [&top_task](const TaskQueueEntry& queue_entry) {
        if (queue_entry.task_source) {
          const auto* task = queue_entry.task_source->TopOrNull();
          if (task) {
            if (!top_task.has_value() || top_task->task > *task) {
              top_task.emplace(TopTaskInfo{queue_entry, *task});
            }
          }
        }
      };

  // Combining `HasPendingTasksUnlocked`, `PeekNextTaskUnlocked` and
  // `GetNextWakeTimeUnlocked` into single one to reduce redundant judgments and
  // repetitive logic.
  std::lock_guard guard(queue_mutex_);

  // Select the top-most task from all queues.
  for (const auto& queue_id : queue_ids) {
    const auto& entry = queue_entries_.at(queue_id);
    if (entry->subsumed_by != _kUnmerged) {
      continue;  // Owned by other
    }
    update_top_task_from_queue_entry(*entry);
    if (!entry->owner_of.empty()) {
      for (const auto& subsumed : entry->owner_of) {
        const auto& subsumed_entry = queue_entries_.at(subsumed);
        update_top_task_from_queue_entry(*subsumed_entry);
      }
    }
  }

  // No task found.
  if (!top_task.has_value()) {
    return result;
  }

  // The top-most task has not yet been triggered, wake up in future.
  if (auto target_time = top_task->task.GetTargetTime();
      target_time > from_time) {
    WakeUpUnlocked(queue_ids.front(), target_time);
    return result;
  }

  // This task has been confirmed to be executed and should be removed from the
  // queue.
  const auto& queue_entry = top_task->queue_entry;
  result = top_task->task.GetTask();
  queue_entry.task_source->PopTask(top_task->task.GetTaskSourceGrade());

  // Get attached observers.
  if (observers) {
    if (!queue_entry.task_observers.empty()) {
      for (const auto& observer : queue_entry.task_observers) {
        observers->push_back(&(observer.second));
      }
    }

    auto& subsumed_set = queue_entry.owner_of;
    if (!subsumed_set.empty()) {
      for (auto& subsumed : subsumed_set) {
        for (const auto& observer :
             queue_entries_.at(subsumed)->task_observers) {
          observers->push_back(&(observer.second));
        }
      }
    }
  }

  return result;
}

void MessageLoopTaskQueues::WakeUpUnlocked(TaskQueueId queue_id,
                                           fml::TimePoint time) const {
  auto& q = queue_entries_.at(queue_id);
  if (q->wakeable) {
    q->wakeable->WakeUp(time, q->IsAlignedWithVSync());
  }
}

void MessageLoopTaskQueues::WakeUpUnlocked(TaskQueueEntry& queue,
                                           fml::TimePoint time) const {
  if (queue.wakeable) {
    queue.wakeable->WakeUp(time, queue.IsAlignedWithVSync());
  }
}

size_t MessageLoopTaskQueues::GetNumPendingTasks(TaskQueueId queue_id) const {
  std::lock_guard guard(queue_mutex_);
  const auto& queue_entry = queue_entries_.at(queue_id);
  if (queue_entry->subsumed_by != _kUnmerged) {
    return 0;
  }

  size_t total_tasks = 0;
  total_tasks += queue_entry->task_source->GetNumPendingTasks();

  auto& subsumed_set = queue_entry->owner_of;
  for (auto& subsumed : subsumed_set) {
    const auto& subsumed_entry = queue_entries_.at(subsumed);
    total_tasks += subsumed_entry->task_source->GetNumPendingTasks();
  }
  return total_tasks;
}

void MessageLoopTaskQueues::AddTaskObserver(TaskQueueId queue_id, intptr_t key,
                                            base::closure callback) {
  std::lock_guard guard(queue_mutex_);
  // TODO(zhengsenyao): Uncomment DCHECK code when DCHECK available.
  // DCHECK(callback != nullptr) << "Observer callback must be non-null.";
  queue_entries_.at(queue_id)->task_observers[key] = std::move(callback);
}

void MessageLoopTaskQueues::RemoveTaskObserver(TaskQueueId queue_id,
                                               intptr_t key) {
  std::lock_guard guard(queue_mutex_);
  queue_entries_.at(queue_id)->task_observers.erase(key);
}

std::vector<const base::closure*> MessageLoopTaskQueues::GetObserversToNotify(
    TaskQueueId queue_id) const {
  std::lock_guard guard(queue_mutex_);
  std::vector<const base::closure*> observers;

  if (queue_entries_.at(queue_id)->subsumed_by != _kUnmerged) {
    return observers;
  }

  for (const auto& observer : queue_entries_.at(queue_id)->task_observers) {
    observers.push_back(&(observer.second));
  }

  auto& subsumed_set = queue_entries_.at(queue_id)->owner_of;
  for (auto& subsumed : subsumed_set) {
    for (const auto& observer : queue_entries_.at(subsumed)->task_observers) {
      observers.push_back(&(observer.second));
    }
  }

  return observers;
}

void MessageLoopTaskQueues::SetWakeable(TaskQueueId queue_id,
                                        fml::Wakeable* wakeable) {
  std::lock_guard guard(queue_mutex_);
  queue_entries_.at(queue_id)->wakeable = wakeable;
}

bool MessageLoopTaskQueues::Merge(TaskQueueId owner, TaskQueueId subsumed) {
  if (owner == subsumed) {
    return true;
  }
  std::lock_guard guard(queue_mutex_);
  auto& owner_entry = queue_entries_.at(owner);
  auto& subsumed_entry = queue_entries_.at(subsumed);
  if (owner_entry->disposal_claimed || subsumed_entry->disposal_claimed) {
    return false;
  }
  auto& subsumed_set = owner_entry->owner_of;
  if (subsumed_set.find(subsumed) != subsumed_set.end()) {
    return true;
  }

  // Won't check owner_entry->owner_of, because it may contains items when
  // merged with other different queues.

  // Ensure owner_entry->subsumed_by being _kUnmerged
  if (owner_entry->subsumed_by != _kUnmerged) {
    // TODO(zhengsenyao): Uncomment LOGW code when LOGW available.
    // LOGW(
    //     "Thread merging failed: owner_entry was already "
    //     "subsumed by others, owner="
    //     << owner << ", subsumed=" << subsumed
    //     << ", owner->subsumed_by=" << owner_entry->subsumed_by);
    return false;
  }
  // Ensure subsumed_entry->owner_of being empty
  if (!subsumed_entry->owner_of.empty()) {
    // TODO(zhengsenyao): Uncomment LOGW code when LOGW available.
    // LOGW("Thread merging failed: subsumed_entry already owns others, owner="
    //      << owner << ", subsumed=" << subsumed
    //      << ", subsumed->owner_of.size()=" <<
    //      subsumed_entry->owner_of.size());
    return false;
  }
  // Ensure subsumed_entry->subsumed_by being _kUnmerged
  if (subsumed_entry->subsumed_by != _kUnmerged) {
    // TODO(zhengsenyao): Uncomment LOGW code when LOGW available.
    // LOGW(
    //     "Thread merging failed: subsumed_entry was already "
    //     "subsumed by others, owner="
    //     << owner << ", subsumed=" << subsumed
    //     << ", subsumed->subsumed_by=" << subsumed_entry->subsumed_by);
    return false;
  }
  // All checking is OK, set merged state.
  owner_entry->owner_of.insert(subsumed);
  subsumed_entry->subsumed_by = owner;
  owner_entry->was_merged = subsumed_entry->was_merged = true;

  if (HasPendingTasksUnlocked(owner)) {
    WakeUpUnlocked(owner, GetNextWakeTimeUnlocked(owner));
  }

  return true;
}

bool MessageLoopTaskQueues::Unmerge(TaskQueueId owner, TaskQueueId subsumed) {
  std::lock_guard guard(queue_mutex_);
  const auto& owner_entry = queue_entries_.at(owner);
  if (owner_entry->owner_of.empty()) {
    // TODO(zhengsenyao): Uncomment LOGW code when LOGW available.
    // LOGW("Thread unmerging failed: owner_entry doesn't own anyone, owner="
    //      << owner << ", subsumed=" << subsumed);
    return false;
  }
  if (owner_entry->subsumed_by != _kUnmerged) {
    // TODO(zhengsenyao): Uncomment LOGW code when LOGW available.
    // LOGW("Thread unmerging failed: owner_entry was subsumed by others,
    // owner="
    //      << owner << ", subsumed=" << subsumed
    //      << ", owner_entry->subsumed_by=" << owner_entry->subsumed_by);
    return false;
  }
  if (queue_entries_.at(subsumed)->subsumed_by == _kUnmerged) {
    // TODO(zhengsenyao): Uncomment LOGW code when LOGW available.
    // LOGW(
    //     "Thread unmerging failed: subsumed_entry wasn't "
    //     "subsumed by others, owner="
    //     << owner << ", subsumed=" << subsumed);
    return false;
  }
  if (owner_entry->owner_of.find(subsumed) == owner_entry->owner_of.end()) {
    // TODO(zhengsenyao): Uncomment LOGW code when LOGW available.
    // LOGW(
    //     "Thread unmerging failed: owner_entry didn't own the "
    //     "given subsumed queue id, owner="
    //     << owner << ", subsumed=" << subsumed);
    return false;
  }

  queue_entries_.at(subsumed)->subsumed_by = _kUnmerged;
  owner_entry->owner_of.erase(subsumed);

  if (HasPendingTasksUnlocked(owner)) {
    WakeUpUnlocked(owner, GetNextWakeTimeUnlocked(owner));
  }

  if (HasPendingTasksUnlocked(subsumed)) {
    WakeUpUnlocked(subsumed, GetNextWakeTimeUnlocked(subsumed));
  }

  return true;
}

bool MessageLoopTaskQueues::Owns(TaskQueueId owner,
                                 TaskQueueId subsumed) const {
  std::lock_guard guard(queue_mutex_);
  if (owner == _kUnmerged || subsumed == _kUnmerged) {
    return false;
  }
  auto& subsumed_set = queue_entries_.at(owner)->owner_of;
  return subsumed_set.find(subsumed) != subsumed_set.end();
}

std::set<TaskQueueId> MessageLoopTaskQueues::GetSubsumedTaskQueueId(
    TaskQueueId owner) const {
  std::lock_guard guard(queue_mutex_);
  return queue_entries_.at(owner)->owner_of;
}

// Subsumed queues will never have pending tasks.
// Owning queues will consider both their and their subsumed tasks.
bool MessageLoopTaskQueues::HasPendingTasksUnlocked(
    TaskQueueId queue_id) const {
  const auto& entry = queue_entries_.at(queue_id);
  bool is_subsumed = entry->subsumed_by != _kUnmerged;
  if (is_subsumed) {
    return false;
  }

  if (!entry->task_source->IsEmpty()) {
    return true;
  }

  auto& subsumed_set = entry->owner_of;
  return std::any_of(
      subsumed_set.begin(), subsumed_set.end(), [&](const auto& subsumed) {
        return !queue_entries_.at(subsumed)->task_source->IsEmpty();
      });
}

bool MessageLoopTaskQueues::HasPendingTasksUnlocked(
    const std::vector<TaskQueueId>& queue_ids) const {
  return std::any_of(
      queue_ids.begin(), queue_ids.end(),
      [this](auto& queue_id) { return HasPendingTasksUnlocked(queue_id); });
}

fml::TimePoint MessageLoopTaskQueues::GetNextWakeTimeUnlocked(
    const std::vector<TaskQueueId>& queue_ids) const {
  std::optional<fml::TimePoint> time_point;
  for (auto& queue_id : queue_ids) {
    if (!HasPendingTasksUnlocked(queue_id)) {
      continue;
    }
    fml::TimePoint other_time_point = GetNextWakeTimeUnlocked(queue_id);
    if (!time_point.has_value() || time_point > other_time_point) {
      time_point.emplace(other_time_point);
    }
  }
  return *time_point;
}

fml::TimePoint MessageLoopTaskQueues::GetNextWakeTimeUnlocked(
    TaskQueueId queue_id) const {
  return PeekNextTaskUnlocked(queue_id).task.GetTargetTime();
}

TaskSource::TopTask MessageLoopTaskQueues::PeekNextTaskUnlocked(
    const std::vector<TaskQueueId>& queue_ids) const {
  std::optional<TaskSource::TopTask> top_task;
  const auto top_task_updater =
      [&top_task](const TaskSource::TopTask other_task) {
        if (!top_task.has_value() || top_task->task > other_task.task) {
          top_task.emplace(other_task);
        }
      };
  for (auto& queue_id : queue_ids) {
    if (HasPendingTasksUnlocked(queue_id)) {
      auto task = PeekNextTaskUnlocked(queue_id);
      top_task_updater(task);
    }
  }

  return *top_task;
}

TaskSource::TopTask MessageLoopTaskQueues::PeekNextTaskUnlocked(
    TaskQueueId owner) const {
  // TODO(zhengsenyao): Uncomment DCHECK code when DCHECK available.
  // DCHECK(HasPendingTasksUnlocked(owner));
  const auto& entry = queue_entries_.at(owner);
  if (entry->owner_of.empty()) {
    // TODO(zhengsenyao): Replace LYNX_BASE_CHECK with CHECK when CHECK
    // available.
    LYNX_BASE_CHECK(!entry->task_source->IsEmpty());
    return entry->task_source->Top();
  }

  // Use optional for the memory of TopTask object.
  std::optional<TaskSource::TopTask> top_task;

  std::function<void(const TaskSource*)> top_task_updater =
      [&top_task](const TaskSource* source) {
        if (source && !source->IsEmpty()) {
          TaskSource::TopTask other_task = source->Top();
          if (!top_task.has_value() || top_task->task > other_task.task) {
            top_task.emplace(other_task);
          }
        }
      };

  TaskSource* owner_tasks = entry->task_source.get();
  top_task_updater(owner_tasks);

  for (TaskQueueId subsumed : entry->owner_of) {
    TaskSource* subsumed_tasks = queue_entries_.at(subsumed)->task_source.get();
    top_task_updater(subsumed_tasks);
  }
  // At least one task at the top because PeekNextTaskUnlocked() is called after
  // HasPendingTasksUnlocked()
  // TODO(zhengsenyao): Replace LYNX_BASE_CHECK with CHECK when CHECK available.
  LYNX_BASE_CHECK(top_task.has_value());
  return *top_task;
}

std::vector<TaskQueueId> MessageLoopTaskQueues::GetAllQueueIds() {
  std::vector<TaskQueueId> ids;

  std::lock_guard guard(queue_mutex_);
  for (const auto& [id, entry] : queue_entries_) {
    ids.emplace_back(id);
  }

  return ids;
}

bool MessageLoopTaskQueues::IsSubsumed(TaskQueueId queue_id) const {
  std::lock_guard guard(queue_mutex_);
  return queue_entries_.at(queue_id)->subsumed_by != _kUnmerged;
}

void MessageLoopTaskQueues::WakeUp(
    const std::vector<TaskQueueId>& queue_ids) const {
  std::lock_guard guard(queue_mutex_);
  if (!HasPendingTasksUnlocked(queue_ids)) {
    WakeUpUnlocked(queue_ids.front(), fml::TimePoint::Max());
  } else {
    WakeUpUnlocked(queue_ids.front(), GetNextWakeTimeUnlocked(queue_ids));
  }
}

}  // namespace fml
}  // namespace lynx
