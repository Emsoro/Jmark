// SPDX-License-Identifier: MIT
// Lightweight Mermaid subset: no JS, no external parser. The block source
// stays in the TextBuffer; this module only turns it into drawable data.
// Supported diagram kinds: flowchart/graph, sequenceDiagram, mindmap, gantt.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "Core.h"

namespace jrim {

enum class MermaidKind : unsigned char { Flowchart, Sequence, Mindmap, Gantt };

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

// Sequence diagram participant and message. Actor `x` is the lifeline centre.
struct MermaidActor {
    std::wstring id;
    std::wstring label;
    float x = 0.0f;
    float w = 0.0f;
};

struct MermaidMessage {
    size_t from = 0;
    size_t to = 0;
    std::wstring label;
    bool dashed = false;
    bool arrow = true;
    float y = 0.0f;
    float labelW = 0.0f;
};

// Mindmap node. `parent` indexes mindNodes (or -1 for the root); depth is
// derived from indentation at parse time and positions are filled by layout.
struct MermaidMindNode {
    std::wstring label;
    size_t parent = static_cast<size_t>(-1);
    int depth = 0;
    bool circle = false;
    bool rounded = false;
    bool boxed = false;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

// Gantt task. Raw date/dependency fields are resolved to `startDay` offsets in
// ParseMermaid; layout fills y/h.
struct MermaidGanttTask {
    std::wstring name;
    std::wstring section;
    std::wstring id;
    std::wstring afterId;
    bool hasDate = false;
    int startDate = 0; // serial day from the civil epoch
    int durationDays = 1;
    bool milestone = false;
    int startDay = 0;  // offset from the earliest task
    float y = 0.0f;
    float h = 0.0f;
};

struct MermaidGanttRow {
    std::wstring label;
    bool section = false;
    size_t task = static_cast<size_t>(-1);
    float y = 0.0f;
    float h = 0.0f;
};

struct MermaidGraph {
    bool valid = false;
    MermaidKind kind = MermaidKind::Flowchart;
    bool horizontal = true;
    std::vector<MermaidNode> nodes;
    std::vector<MermaidEdge> edges;
    // Sequence diagram
    std::vector<MermaidActor> actors;
    std::vector<MermaidMessage> messages;
    // Mindmap
    std::vector<MermaidMindNode> mindNodes;
    // Gantt
    std::wstring title;
    std::vector<MermaidGanttTask> ganttTasks;
    std::vector<MermaidGanttRow> ganttRows;
    int ganttDays = 0;
    int ganttStartDate = 0;
    float ganttLabelW = 0.0f;
    float ganttDayW = 0.0f;
    float ganttHeaderY = 0.0f;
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
    // Soft-elevated card surface: hairline edge, diffuse micro-shadow and a
    // faint inner top highlight (same backend-safe layering as Border::OnPaint).
    wui::Color cardBorder;   // subtle 1px edge around cards
    wui::Color shadow;       // diffuse shadow colour, alpha drives strength
    wui::Color highlight;    // faint inner top-edge highlight
    float shadowSpread = 5.0f;
    float shadowOffsetY = 2.0f;
};

using MermaidMeasure = std::function<float(const std::wstring&, float)>;

// Diagram Design default light skin, independent of the editor theme.
MermaidStyle DiagramDesignLightStyle();
// Light skin derived from the active editor theme: `canvas` is the diagram's
// surface (the theme's code-block tint) and the ink, border, accent and card
// colours come from `palette`, so the diagram blends into the surrounding theme
// while keeping the white-card-on-tinted-canvas elevation.
MermaidStyle ThemeLightMermaidStyle(const wui::ThemePalette& palette, wui::Color canvas);
// Dark skin used by dark editor themes (Dracula): deep blue-grey canvas with
// warm off-white ink and a soft purple focal colour.
MermaidStyle DiagramDesignDarkStyle();

MermaidGraph ParseMermaid(const std::string& src);
void LayoutMermaid(MermaidGraph& graph, float maxWidth, const MermaidMeasure& measure);
float PaintMermaid(wui::PaintCtx& ctx, const MermaidGraph& graph,
                   const wui::Rect& rect, const MermaidStyle& style);

} // namespace jrim
