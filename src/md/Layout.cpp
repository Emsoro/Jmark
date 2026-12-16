// SPDX-License-Identifier: MIT
#include "Layout.h"

#include <algorithm>

namespace jrim {

void RowFenwick::Init(size_t count, float height) {
    heights_.assign(count, height);
    tree_.assign(count + 1, 0.0f);
    total_ = height * static_cast<float>(count);
    for (size_t i = 1; i <= count; ++i) {
        tree_[i] += heights_[i - 1];
        const size_t parent = i + (i & (~i + 1));
        if (parent <= count) tree_[parent] += tree_[i];
    }
}

void RowFenwick::ResetFrom(size_t from, float height) {
    if (from >= heights_.size()) return;
    for (size_t i = from; i < heights_.size(); ++i) heights_[i] = height;
    // Rebuild the tree in one pass: a newline inserted mid-document shifts every
    // later line, so the old Fenwick sums no longer describe the new layout.
    std::fill(tree_.begin(), tree_.end(), 0.0f);
    total_ = 0.0f;
    const size_t n = heights_.size();
    for (size_t i = 1; i <= n; ++i) {
        tree_[i] += heights_[i - 1];
        total_ += heights_[i - 1];
        const size_t parent = i + (i & (~i + 1));
        if (parent <= n) tree_[parent] += tree_[i];
    }
}

void RowFenwick::Resize(size_t count, float height) {
    const size_t old = heights_.size();
    if (count == old) return;
    if (count < old) {
        for (size_t i = old; i > count; --i) {
            const float h = heights_[i - 1];
            heights_.pop_back();
            total_ -= h;
            for (size_t p = i; p < tree_.size(); p += p & (~p + 1)) tree_[p] -= h;
        }
        tree_.resize(count + 1);
        return;
    }
    heights_.resize(count, height);
    tree_.resize(count + 1, 0.0f);
    for (size_t i = old; i < count; ++i) {
        total_ += height;
        for (size_t p = i + 1; p < tree_.size(); p += p & (~p + 1)) tree_[p] += height;
    }
}

float RowFenwick::Prefix(size_t i) const {
    i = std::min(i, heights_.size());
    float sum = 0.0f;
    for (size_t p = i; p > 0; p -= p & (~p + 1)) sum += tree_[p];
    return sum;
}

void RowFenwick::Update(size_t i, float height) {
    if (i >= heights_.size()) return;
    const float delta = height - heights_[i];
    if (delta == 0.0f) return;
    heights_[i] = height;
    total_ += delta;
    for (size_t p = i + 1; p < tree_.size(); p += p & (~p + 1)) tree_[p] += delta;
}

size_t RowFenwick::Find(float y) const {
    if (heights_.empty()) return 0;
    y = std::max(0.0f, y);
    size_t index = 0;
    float acc = 0.0f;
    size_t step = 1;
    while ((step << 1) <= heights_.size()) step <<= 1;
    for (; step > 0; step >>= 1) {
        const size_t next = index + step;
        if (next <= heights_.size() && acc + tree_[next] <= y) {
            acc += tree_[next];
            index = next;
        }
    }
    return std::min(index, heights_.size() - 1);
}

VisibleWindow RenderedWindow(const RowFenwick& rows, float scrollY, float viewportH,
                             size_t overdraw) {
    VisibleWindow w;
    if (rows.Count() == 0) return w;
    w.first = rows.Find(scrollY);
    if (w.first > overdraw) w.first -= overdraw;
    else w.first = 0;
    const float endY = scrollY + viewportH;
    w.last = rows.Find(endY) + 1 + overdraw;
    if (w.last > rows.Count()) w.last = rows.Count();
    return w;
}

} // namespace jrim
