// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/third_party/txt/src/tttext/tttext_index_mapper.h"

#include <algorithm>

namespace txt {

void TTTextIndexMapper::AppendText(std::u16string_view content) {
  const size_t offset = utf16_size_;
  utf16_size_ += content.size();
  size_t out = last_units_.size();
  last_units_.resize(out + content.size());
  for (size_t index = 0; index < content.size(); ++index) {
    if (content[index] >= 0xD800 && content[index] <= 0xDBFF &&
        index + 1 < content.size() && content[index + 1] >= 0xDC00 &&
        content[index + 1] <= 0xDFFF) {
      ++index;
    }
    last_units_[out++] = offset + index;
  }
  last_units_.erase(last_units_.begin() + out, last_units_.end());
}

size_t TTTextIndexMapper::ToTTTextPosition(size_t utf16_position) const {
  auto position =
      std::lower_bound(last_units_.begin(), last_units_.end(), utf16_position);
  return static_cast<size_t>(position - last_units_.begin());
}

size_t TTTextIndexMapper::ToTTTextRangeEnd(size_t utf16_position) const {
  if (utf16_position >= GetUTF16Size()) {
    return last_units_.size();
  }
  // The exclusive end includes the scalar containing the preceding code unit.
  return utf16_position == 0 ? 0 : ToTTTextPosition(utf16_position - 1) + 1;
}

size_t TTTextIndexMapper::ToUTF16Position(size_t tttext_position) const {
  const size_t end = std::min(tttext_position, last_units_.size());
  return end ? last_units_[end - 1] + 1 : 0;
}

}  // namespace txt
