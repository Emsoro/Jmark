// SPDX-License-Identifier: MIT
// 纯函数分页器：不依赖 D2D / DWrite / UI，供 PDF 导出与无头单元测试共用。
#pragma once

#include <cmath>
#include <cstddef>
#include <vector>

namespace jrim {

// 文档绝对坐标下的一段连续区间（如一个预览块的 [top, bottom)）。
struct PageSpan {
    float top = 0.0f;
    float bottom = 0.0f;
    bool keepWithNext = false;    // 标题等：尽量不孤悬在页底
    float lineOffset = 0.0f;      // 行内元素首行相对块顶偏移
    float linePitch = 0.0f;       // >0 时硬切位置吸附到行间隙
};

// 一页覆盖的文档区间 [top, bottom)。相邻页的 slice.bottom == 下一页 slice.top。
struct PageSlice {
    float top = 0.0f;
    float bottom = 0.0f;
};

// 把按 top 升序排列的块区间切分成高度不超过 contentH 的页区间。
// 规则：
//  1. 优先在最后一个「完整放进本页且从本页起排」的块末尾分页，避免切开段落/表格行；
//  2. 若本页一个完整块都放不下（例如单块本身高于一页的大代码块/长表格），则在 limit
//     硬切；跨页块由相邻两页分别绘制重叠部分并配合页面裁剪，内容既不遗漏也不重复；
//  3. 空文档仍返回一页空白切片，保证导出得到合法的 1 页 PDF。
inline std::vector<PageSlice> PaginateSlices(const std::vector<PageSpan>& blocks,
                                             float contentH) {
    std::vector<PageSlice> pages;
    if (!(contentH > 1.0f)) return pages;

    float docHeight = 0.0f;
    for (const auto& b : blocks) {
        if (b.bottom > docHeight) docHeight = b.bottom;
    }
    if (docHeight <= 0.5f) {
        pages.push_back(PageSlice{0.0f, contentH});
        return pages;
    }

    float pos = 0.0f;
    constexpr size_t kMaxPages = 100000; // 防御性上限，避免异常输入死循环
    while (pos < docHeight - 0.5f && pages.size() < kMaxPages) {
        const float limit = pos + contentH;
        float lastFitEnd = pos;
        float keepChainTop = pos;   // 页尾连续 keepWithNext 块链的起点
        bool chainActive = false;
        bool hardCut = false;
        float cutLineOffset = 0.0f, cutLinePitch = 0.0f, cutBlockTop = 0.0f;

        for (const auto& b : blocks) {
            if (b.bottom <= pos) continue;   // 已在前序页完整输出
            if (b.top >= limit) break;       // 从后续页才开始出现
            if (b.bottom <= limit) {
                if (b.top >= pos && b.bottom > lastFitEnd) {
                    lastFitEnd = b.bottom;
                    if (b.keepWithNext) {
                        if (!chainActive) {
                            keepChainTop = b.top;
                            chainActive = true;
                        }
                    } else {
                        chainActive = false;
                    }
                }
                continue;
            }
            // 块 b 跨越本页下边界：若 b 本身能放进一整页、且本页已排下至少一个完整块，
            // 则在上一完整块末尾干净收页；否则（b 高于一整页，或本页只有跨页尾巴）
            // 直接切到 limit 用满本页空间，避免大代码块/长表格前出现大片空白纸。
            hardCut = !(b.bottom - b.top <= contentH && lastFitEnd > pos);
            if (hardCut) {
                cutBlockTop = b.top;
                cutLineOffset = b.lineOffset;
                cutLinePitch = b.linePitch;
            }
            break;
        }

        float next = hardCut ? limit : lastFitEnd;
        if (!hardCut && chainActive && keepChainTop > pos + 1.0f) {
            // 收页点紧贴一个或多个标题，而标题后的内容跑到了下一页：
            // 把断页点回退到这组标题之前，避免孤悬标题独占页底。
            next = keepChainTop;
        }
        if (hardCut && cutLinePitch > 1.0f) {
            // 超高代码块必须跨页时，把切点吸附到行与行之间的间隙，不切穿字形。
            const float base = cutBlockTop + cutLineOffset - 0.5f;
            const float snapped = base + std::floor((limit - base) / cutLinePitch) * cutLinePitch;
            if (snapped > pos + 1.0f && snapped <= limit) next = snapped;
        }
        if (next <= pos || next > limit) next = limit;
        if (next > docHeight) next = docHeight;
        pages.push_back(PageSlice{pos, next});
        pos = next;
    }
    return pages;
}

} // namespace jrim
