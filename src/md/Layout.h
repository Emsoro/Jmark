// SPDX-License-Identifier: MIT
// Fenwick row-height index + pure viewport selection (rumark StrideIndex idea).
#pragma once

#include <cstddef>
#include <vector>

namespace jrim {

class RowFenwick {
public:
    void Init(size_t count, float height);
    // Grows/shrinks the row count while keeping existing heights: O(added rows
    // × log n) instead of the full rebuild Init() performs.
    void Resize(size_t count, float height);
    // After a structural edit (newline inserted/removed) the heights in this
    // suffix belong to old line indices. Drop them back to `height` so the
    // parser can re-measure the blocks that now live there.
    void ResetFrom(size_t from, float height);
    size_t Count() const { return heights_.size(); }
    float Total() const { return total_; }
    float Get(size_t i) const { return i < heights_.size() ? heights_[i] : 0.0f; }
    float Prefix(size_t i) const;   // sum of heights [0, i)
    void Update(size_t i, float height);
    size_t Find(float y) const;     // row containing y

private:
    std::vector<float> heights_;    // 4 bytes/row: 100 MB text stays cheap
    std::vector<float> tree_;
    float total_ = 0.0f;
};

struct VisibleWindow {
    size_t first = 0;
    size_t last = 0;   // one past last
};

// Pure function: no widget state, headless-testable.
VisibleWindow RenderedWindow(const RowFenwick& rows, float scrollY, float viewportH,
                             size_t overdraw = 2);

} // namespace jrim
