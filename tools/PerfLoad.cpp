// SPDX-License-Identifier: MIT
// Headless load benchmark for large Markdown files (e.g. perf100mb.md).
// Times file open, first-screen parse and the full streaming parse.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>

#include "AppState.h"

using namespace jrim;

int wmain(int argc, wchar_t** argv) {
    const std::wstring path = argc > 1 ? argv[1] : L"perf100mb.md";
    // Sub-step breakdown: pure read, buffer assign, index init.
    std::string probe;
    {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return 1;
        const std::streamsize bytes = in.tellg();
        const auto a = std::chrono::steady_clock::now();
        probe.resize(static_cast<size_t>(bytes));
        in.seekg(0);
        in.read(probe.data(), bytes);
        const auto b = std::chrono::steady_clock::now();
        std::printf("read-only=%.1f ms\n",
                    std::chrono::duration<double, std::milli>(b - a).count());
    }
    {
        TextBuffer tb;
        const auto a = std::chrono::steady_clock::now();
        tb.Assign(probe);
        const auto b = std::chrono::steady_clock::now();
        std::printf("buffer.Assign=%.1f ms (lines=%zu)\n",
                    std::chrono::duration<double, std::milli>(b - a).count(),
                    tb.LineCount());
    }
    {
        Doc doc;
        RowFenwick rows;
        const auto a = std::chrono::steady_clock::now();
        doc.Reset(1585222);
        const auto b = std::chrono::steady_clock::now();
        rows.Init(1585222, 32.0f);
        const auto c = std::chrono::steady_clock::now();
        std::printf("doc.Reset=%.1f ms  rows.Init=%.1f ms\n",
                    std::chrono::duration<double, std::milli>(b - a).count(),
                    std::chrono::duration<double, std::milli>(c - b).count());
    }
    {
        TextBuffer tb;
        Doc doc;
        tb.Assign(probe);
        doc.Reset(tb.LineCount());
        Parser parser(tb, doc);
        const auto a = std::chrono::steady_clock::now();
        int frames = 0;
        while (!parser.Done()) {
            parser.ParseMore(size_t{1} << 20, 2.0);
            ++frames;
        }
        const auto b = std::chrono::steady_clock::now();
        std::printf("pure parser=%.1f ms (%d frames, %zu blocks)\n",
                    std::chrono::duration<double, std::milli>(b - a).count(), frames,
                    doc.blocks.size());
    }
    AppState state;
    const auto t0 = std::chrono::steady_clock::now();
    if (!state.OpenFile(path)) {
        std::printf("open failed: %s\n", "perf100mb.md");
        return 1;
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double openMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    state.ParseBudget(2000, 4.0);
    const auto t2 = std::chrono::steady_clock::now();
    const double firstMs = std::chrono::duration<double, std::milli>(t2 - t1).count();

    int frames = 0;
    while (!state.parser->Done()) {
        state.ParseBudget(size_t{1} << 20, 2.0);
        ++frames;
    }
    const auto t3 = std::chrono::steady_clock::now();
    const double restMs = std::chrono::duration<double, std::milli>(t3 - t2).count();

    std::printf("bytes=%zu lines=%zu blocks=%zu\n", state.buffer.Size(),
                state.buffer.LineCount(), state.doc.blocks.size());
    std::printf("open=%.1f ms  first-screen=%.1f ms  stream=%.1f ms (%d frames)  total=%.1f ms\n",
                openMs, firstMs, restMs, frames, openMs + firstMs + restMs);
    std::printf("(status: openMs=%.1f parseMs=%.2f)\n", state.openMs, state.parseMs);
    return 0;
}
