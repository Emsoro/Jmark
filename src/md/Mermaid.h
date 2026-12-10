// SPDX-License-Identifier: MIT
// Lightweight Mermaid flowchart subset: no JS, no external parser. The block
// source stays in the TextBuffer; this module only turns it into drawable data.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "Core.h"

namespace jrim {

enum class MermaidShape : unsigned char { Rect, Round, Diamond, Oval };

struct MermaidNode {
    std::wstring id;
    std::wstring label;
    MermaidShape shape = MermaidShape::Rect;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

struct MermaidEdge {
    size_t from = 0;
    size_t to = 0;
    std::wstring label;
    bool arrow = true;
};

struct MermaidGraph {
    bool valid = false;
    bool horizontal = true;
    std::vector<MermaidNode> nodes;
    std::vector<MermaidEdge> edges;
    float width = 0.0f;
    float height = 0.0f;
};

// Diagram Design semantic roles, resolved from the active editor theme:
// paper/ink/muted/accent plus the node and label surfaces derived from them.
struct MermaidStyle {
    wui::Color paper;        // canvas and arrow-label mask
    wui::Color ink;          // primary text and node stroke
    wui::Color muted;        // secondary text and default arrow stroke
    wui::Color rule;         // hairline borders
    wui::Color accent;       // the single focal colour
    wui::Color accentTint;   // fill for the focal node
    wui::Color nodeFill;     // normal step node fill
    wui::Color terminalFill; // start / end oval fill
};

using MermaidMeasure = std::function<float(const std::wstring&, float)>;

// Diagram Design default light skin, independent of the editor theme.
MermaidStyle DiagramDesignLightStyle();
// Dark skin used by dark editor themes (Dracula): deep blue-grey canvas with
// warm off-white ink and a soft purple focal colour.
MermaidStyle DiagramDesignDarkStyle();

MermaidGraph ParseMermaid(const std::string& src);
void LayoutMermaid(MermaidGraph& graph, float maxWidth, const MermaidMeasure& measure);
float PaintMermaid(wui::PaintCtx& ctx, const MermaidGraph& graph,
                   const wui::Rect& rect, const MermaidStyle& style);

} // namespace jrim
