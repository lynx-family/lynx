// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/semantics/semantics_owner.h"

#include <cstdlib>
#include <vector>

#include "clay/fml/logging.h"
#include "clay/ui/component/base_view.h"

namespace clay {

void SemanticsOwner::SendSemanticsUpdate() {
  if (dirty_nodes_.empty()) {
    return;
  }
  struct Entry {
    SemanticsNode* node;
    size_t sequence;
  };
  // dirty_nodes_ owns each pointer until the synchronous builder is finished.
  std::vector<Entry> pending;
  bool ordered = true;
  for (const auto& node : dirty_nodes_) {
    if (!detached_nodes_.count(node)) {
      ordered &=
          pending.empty() || pending.back().node->Depth() <= node->Depth();
      pending.push_back({node.get(), pending.size()});
    }
  }
  if (!ordered) {
    std::qsort(pending.data(), pending.size(), sizeof(Entry),
               [](const void* a, const void* b) {
                 const auto& lhs = *static_cast<const Entry*>(a);
                 const auto& rhs = *static_cast<const Entry*>(b);
                 if (lhs.node->Depth() != rhs.node->Depth()) {
                   return lhs.node->Depth() < rhs.node->Depth() ? -1 : 1;
                 }
                 // Preserve enumeration order for nodes at the same depth.
                 return (lhs.sequence > rhs.sequence) -
                        (lhs.sequence < rhs.sequence);
               });
  }

  SemanticsUpdateBuilder builder;
  for (const auto& entry : pending) {
    auto* node = entry.node;
    // All nodes that have been visited will be marked as not dirty.
    // And parent nodes will be visited prior to children nodes.
    FML_DCHECK(!node->Parent() ||
               !static_cast<SemanticsNode*>(node->Parent())->IsDirty());
    if (node->IsDirty() && node->Attached()) {
      node->AddToUpdate(&builder);
    }
  }
  dirty_nodes_.clear();
  detached_nodes_.clear();
  if (on_semantics_update_) {
    on_semantics_update_(builder.TakeSemanticsNodeUpdates());
  }
}

void SemanticsOwner::AddDirtySemanticsForDescendants(BaseView* node) {
  if (!IsSemanticsEnabled()) {
    return;
  }
  semantics_nodes_to_update_descendants_.insert(node);
}
void SemanticsOwner::RemoveDirtySemanticsForDescendants(BaseView* node) {
  if (!IsSemanticsEnabled() || !node) {
    return;
  }
  if (semantics_nodes_to_update_descendants_.empty()) return;
  semantics_nodes_to_update_descendants_.erase(node);
  for (auto* child : node->GetChildren()) {
    if (semantics_nodes_to_update_descendants_.empty()) break;
    RemoveDirtySemanticsForDescendants(child);
  }
}

BaseView* SemanticsOwner::GetViewFromId(int id) const {
  auto it = nodes_.find(id);
  if (it != nodes_.end()) {
    return it->second->OwnerView();
  }
  return nullptr;
}

void SemanticsOwner::Reset() {
  if (nodes_.size() != 0) {
    // Detach root node to detach the whole semantics tree.
    nodes_[0]->Detach();
  }
  FML_DCHECK(nodes_.size() == 0);
  dirty_nodes_.clear();
  detached_nodes_.clear();
  semantics_nodes_to_update_descendants_.clear();
  need_rebuild_semantics_tree_ = true;
}
}  // namespace clay
