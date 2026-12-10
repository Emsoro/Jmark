// SPDX-License-Identifier: MIT
#include "Mermaid.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace jrim {
namespace {

float Snap4(float v) { return std::ceil(v / 4.0f) * 4.0f; }

std::string Trim(const std::string& s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool StartsWithWord(const std::string& s, const char* word) {
    size_t i = 0;
    for (; word[i]; ++i) {
        if (i >= s.size()) return false;
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(word[i]))) return false;
    }
    return i == s.size() || std::isspace(static_cast<unsigned char>(s[i]));
}

struct NodeRef {
    std::wstring id;
    std::wstring label;
    MermaidShape shape = MermaidShape::Rect;
};

NodeRef ParseNode(const std::string& token) {
    NodeRef ref;
    const std::string s = Trim(token);
    size_t i = 0;
    while (i < s.size() && s[i] != '[' && s[i] != '{' && s[i] != '(' &&
           !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    ref.id = wui::Utf8ToWide(s.substr(0, i));
    ref.label = ref.id;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    if (i >= s.size()) return ref;

    size_t content = i + 1;
    size_t end = std::string::npos;
    if (s[i] == '(' && i + 1 < s.size() && s[i + 1] == '[') {
        content = i + 2;
        end = s.find("])", content);
        if (end != std::string::npos) {
            ++end;
            ref.shape = MermaidShape::Oval;
        }
    } else if (s[i] == '[') {
        end = s.find(']', content);
        ref.shape = MermaidShape::Rect;
    } else if (s[i] == '{') {
        end = s.find('}', content);
        ref.shape = MermaidShape::Diamond;
    } else if (s[i] == '(') {
        end = s.find(')', content);
        ref.shape = MermaidShape::Round;
    } else {
        return ref;
    }
    if (end != std::string::npos) {
        const std::string text = Trim(s.substr(content, end - content));
        if (!text.empty()) ref.label = wui::Utf8ToWide(text);
    }
    return ref;
}

bool ParseEdgeStatement(const std::string& stmt, std::string& left,
                        std::string& right, std::string& label, bool& arrow) {
    arrow = true;
    label.clear();
    const size_t p = stmt.find("--");
    if (p == std::string::npos) return false;

    size_t k = p + 2;
    while (k < stmt.size() && stmt[k] == '-') ++k;
    size_t q = std::string::npos;
    if (k < stmt.size() && stmt[k] == '>') {
        q = k + 1;
        if (q < stmt.size() && stmt[q] == '|') {
            const size_t close = stmt.find('|', q + 1);
            if (close != std::string::npos) {
                label = Trim(stmt.substr(q + 1, close - q - 1));
                q = close + 1;
            }
        }
    } else {
        const size_t next = stmt.find("--", k);
        if (next == std::string::npos) {
            q = k;
            arrow = false;
        } else {
            label = Trim(stmt.substr(k, next - k));
            size_t k2 = next + 2;
            while (k2 < stmt.size() && stmt[k2] == '-') ++k2;
            if (k2 < stmt.size() && stmt[k2] == '>') {
                q = k2 + 1;
                arrow = true;
            } else {
                q = k2;
                arrow = false;
            }
        }
    }
    left = Trim(stmt.substr(0, p));
    right = Trim(stmt.substr(q));
    return !left.empty() && !right.empty();
}

size_t FindOrAdd(MermaidGraph& graph, const NodeRef& ref) {
    for (size_t i = 0; i < graph.nodes.size(); ++i) {
        if (graph.nodes[i].id != ref.id) continue;
        if (ref.label != ref.id) {
            graph.nodes[i].label = ref.label;
            graph.nodes[i].shape = ref.shape;
        }
        return i;
    }
    MermaidNode node;
    node.id = ref.id;
    node.label = ref.label;
    node.shape = ref.shape;
    graph.nodes.push_back(node);
    return graph.nodes.size() - 1;
}

void ParseStatement(MermaidGraph& graph, const std::string& statement) {
    const std::string s = Trim(statement);
    if (s.empty() || s[0] == '%') return;
    std::string left;
    std::string right;
    std::string label;
    bool arrow = true;
    if (ParseEdgeStatement(s, left, right, label, arrow)) {
        const size_t from = FindOrAdd(graph, ParseNode(left));
        const size_t to = FindOrAdd(graph, ParseNode(right));
        const std::wstring wideLabel = wui::Utf8ToWide(label);
        for (const auto& edge : graph.edges) {
            if (edge.from == from && edge.to == to && edge.label == wideLabel) return;
        }
        MermaidEdge edge;
        edge.from = from;
        edge.to = to;
        edge.label = wideLabel;
        edge.arrow = arrow;
        graph.edges.push_back(edge);
    } else {
        FindOrAdd(graph, ParseNode(s));
    }
}

} // namespace

MermaidStyle DiagramDesignLightStyle() {
    const auto rgb = [](unsigned hex) {
        return wui::Color{static_cast<float>((hex >> 16) & 0xFF) / 255.0f,
                          static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
                          static_cast<float>(hex & 0xFF) / 255.0f,
                          1.0f, wui::Token::None};
    };
    MermaidStyle style;
    style.paper = rgb(0xF5F5F5);        // white-smoke
    style.ink = rgb(0x2D3142);          // jet-black
    style.muted = rgb(0x4F5D75);        // blue-slate
    style.rule = rgb(0xBFC0C0);         // silver (rule-solid)
    style.accent = rgb(0xBF4520);       // burnt-tangerine
    style.accentTint = rgb(0xF7E9E4);   // accent @ 8% over paper
    style.nodeFill = rgb(0xFFFFFF);     // backend white
    style.terminalFill = rgb(0xF0F0F0); // external, ink @ 3-5%
    return style;
}

MermaidStyle DiagramDesignDarkStyle() {
    const auto rgb = [](unsigned hex) {
        return wui::Color{static_cast<float>((hex >> 16) & 0xFF) / 255.0f,
                          static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
                          static_cast<float>(hex & 0xFF) / 255.0f,
                          1.0f, wui::Token::None};
    };
    MermaidStyle style;
    style.paper = rgb(0x21222C);        // Dracula chrome, slightly below page
    style.ink = rgb(0xF8F8F2);          // Dracula foreground
    style.muted = rgb(0xB9BDD6);        // blue-grey secondary text / arrows
    style.rule = rgb(0x44475A);         // current line grey
    style.accent = rgb(0xBD93F9);       // Dracula purple
    style.accentTint = rgb(0x3B3357);   // purple tint over paper
    style.nodeFill = rgb(0x2B2D3A);     // raised step node
    style.terminalFill = rgb(0x272935); // start / end oval
    return style;
}

MermaidGraph ParseMermaid(const std::string& src) {
    MermaidGraph graph;
    std::istringstream in(src);
    std::string line;
    bool headerSeen = false;
    while (std::getline(in, line)) {
        const std::string s = Trim(line);
        if (s.empty() || s[0] == '%') continue;
        if (!headerSeen) {
            if (!StartsWithWord(s, "graph") && !StartsWithWord(s, "flowchart")) return {};
            const size_t space = s.find_first_of(" \t");
            std::string dir = space == std::string::npos ? std::string() : Trim(s.substr(space));
            std::transform(dir.begin(), dir.end(), dir.begin(), [](unsigned char c) {
                return static_cast<char>(std::toupper(c));
            });
            graph.horizontal = dir.rfind("LR", 0) == 0 || dir.rfind("RL", 0) == 0;
            headerSeen = true;
            continue;
        }
        size_t start = 0;
        while (start <= s.size()) {
            const size_t semi = s.find(';', start);
            ParseStatement(graph, s.substr(
                start, semi == std::string::npos ? std::string::npos : semi - start));
            if (semi == std::string::npos) break;
            start = semi + 1;
        }
    }
    if (!headerSeen || graph.nodes.empty()) return {};
    graph.valid = true;
    return graph;
}

void LayoutMermaid(MermaidGraph& graph, float maxWidth, const MermaidMeasure& measure) {
    if (!graph.valid || graph.nodes.empty()) return;
    constexpr float kFontSize = 12.0f;
    constexpr float kNodeH = 48.0f;
    constexpr float kPadX = 16.0f;
    constexpr float kMargin = 16.0f;
    constexpr float kLayerGap = 64.0f;
    constexpr float kNodeGap = 24.0f;

    float widest = 96.0f;
    for (auto& node : graph.nodes) {
        const float textW = measure ? measure(node.label, kFontSize)
                                    : static_cast<float>(node.label.size()) * kFontSize * 0.6f;
        const float pad = node.shape == MermaidShape::Diamond ? kPadX * 2.2f : kPadX;
        node.w = Snap4(std::max(96.0f, textW + pad * 2.0f));
        node.h = kNodeH;
        widest = std::max(widest, node.w);
    }

    const size_t count = graph.nodes.size();
    std::vector<int> depth(count, 0);
    for (size_t iter = 0; iter < count; ++iter) {
        bool changed = false;
        for (const auto& edge : graph.edges) {
            if (edge.from >= count || edge.to >= count) continue;
            if (depth[edge.to] < depth[edge.from] + 1) {
                depth[edge.to] = depth[edge.from] + 1;
                changed = true;
            }
        }
        if (!changed) break;
    }
    int maxDepth = 0;
    for (int d : depth) maxDepth = std::max(maxDepth, d);
    std::vector<std::vector<size_t>> layers(static_cast<size_t>(maxDepth) + 1);
    for (size_t i = 0; i < count; ++i) {
        layers[static_cast<size_t>(depth[i])].push_back(i);
    }
    size_t maxRows = 1;
    for (const auto& layer : layers) maxRows = std::max(maxRows, layer.size());

    const float layersF = static_cast<float>(layers.size());
    const float rowsF = static_cast<float>(maxRows);
    float layerGap = kLayerGap;
    const float fixedW = layersF * widest + kMargin * 2.0f;
    if (fixedW + (layersF - 1.0f) * layerGap > maxWidth && layers.size() > 1) {
        layerGap = Snap4(std::max(24.0f, (maxWidth - fixedW) / static_cast<float>(layers.size() - 1)));
    }
    const float alongSpan = rowsF * (graph.horizontal ? kNodeH : widest) +
                            (rowsF - 1.0f) * kNodeGap;
    const float mainSpan = layersF * (graph.horizontal ? widest : kNodeH) +
                           (layersF - 1.0f) * layerGap;
    graph.width = kMargin * 2.0f + (graph.horizontal ? mainSpan : alongSpan);
    graph.height = kMargin * 2.0f + (graph.horizontal ? alongSpan : mainSpan);

    for (size_t d = 0; d < layers.size(); ++d) {
        const auto& layer = layers[d];
        const float countF = static_cast<float>(layer.size());
        const float layerAlong = countF * (graph.horizontal ? kNodeH : widest) +
                                 (countF - 1.0f) * kNodeGap;
        const float startAlong = kMargin + (alongSpan - layerAlong) * 0.5f;
        const float mainAt = kMargin + static_cast<float>(d) *
            ((graph.horizontal ? widest : kNodeH) + layerGap);
        for (size_t k = 0; k < layer.size(); ++k) {
            MermaidNode& node = graph.nodes[layer[k]];
            const float along = startAlong + static_cast<float>(k) *
                ((graph.horizontal ? kNodeH : widest) + kNodeGap);
            if (graph.horizontal) {
                node.x = mainAt;
                node.y = along;
            } else {
                node.x = along;
                node.y = mainAt;
            }
            node.w = widest;
            node.h = kNodeH;
        }
    }
}

float PaintMermaid(wui::PaintCtx& ctx, const MermaidGraph& graph,
                   const wui::Rect& rect, const MermaidStyle& style) {
    if (!graph.valid || graph.nodes.empty()) return 0.0f;
    ctx.FillRoundRect(rect, 8.0f, style.paper);
    const float ox = rect.x + 10.0f;
    const float oy = rect.y + 10.0f;

    // Shape carries type; colour marks only one focal branch and one focal node.
    size_t focalEdge = static_cast<size_t>(-1);
    for (size_t i = 0; i < graph.nodes.size(); ++i) {
        if (graph.nodes[i].shape != MermaidShape::Diamond) continue;
        for (const auto& edge : graph.edges) {
            if (edge.from == i) { focalEdge = &edge - graph.edges.data(); break; }
        }
        if (focalEdge != static_cast<size_t>(-1)) break;
    }
    size_t focalNode = static_cast<size_t>(-1);
    for (size_t i = 0; i < graph.nodes.size(); ++i) {
        if (graph.nodes[i].shape == MermaidShape::Oval) focalNode = i;
    }

    auto arrowHead = [&](wui::Point tip, float dx, float dy, wui::Color color) {
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.001f) return;
        const float ux = dx / len;
        const float uy = dy / len;
        const float px = -uy * 4.0f;
        const float py = ux * 4.0f;
        const wui::Point back{tip.x - ux * 8.0f, tip.y - uy * 8.0f};
        const wui::Point sideA{back.x + px, back.y + py};
        const wui::Point sideB{back.x - px, back.y - py};
        ctx.DrawLine(tip, sideA, color, 1.2f);
        ctx.DrawLine(tip, sideB, color, 1.2f);
        ctx.DrawLine(sideA, sideB, color, 1.2f);
        ctx.DrawLine(tip, back, color, 1.2f);
    };

    for (size_t ei = 0; ei < graph.edges.size(); ++ei) {
        const MermaidEdge& edge = graph.edges[ei];
        if (edge.from >= graph.nodes.size() || edge.to >= graph.nodes.size()) continue;
        const MermaidNode& from = graph.nodes[edge.from];
        const MermaidNode& to = graph.nodes[edge.to];
        const bool focal = ei == focalEdge;
        const wui::Color line = focal ? style.accent : style.muted;
        const float width = focal ? 1.4f : 1.2f;

        wui::Point a;
        wui::Point b;
        wui::Point mid1;
        wui::Point mid2;
        wui::Point direction;
        if (graph.horizontal) {
            a = {ox + from.x + from.w, oy + from.y + from.h * 0.5f};
            b = {ox + to.x, oy + to.y + to.h * 0.5f};
            const float mx = (a.x + b.x) * 0.5f;
            mid1 = {mx, a.y};
            mid2 = {mx, b.y};
            direction = {1.0f, 0.0f};
        } else {
            a = {ox + from.x + from.w * 0.5f, oy + from.y + from.h};
            b = {ox + to.x + to.w * 0.5f, oy + to.y};
            const float my = (a.y + b.y) * 0.5f;
            mid1 = {a.x, my};
            mid2 = {b.x, my};
            direction = {0.0f, 1.0f};
        }
        ctx.DrawLine(a, mid1, line, width);
        ctx.DrawLine(mid1, mid2, line, width);
        ctx.DrawLine(mid2, b, line, width);
        if (edge.arrow) arrowHead(b, direction.x, direction.y, line);

        if (!edge.label.empty()) {
            const float lx = graph.horizontal ? mid1.x : (mid1.x + mid2.x) * 0.5f;
            const float ly = graph.horizontal ? (mid1.y + mid2.y) * 0.5f : mid1.y;
            const wui::Rect label{lx - 32.0f, ly - 9.0f, 64.0f, 18.0f};
            ctx.FillRoundRect(label, 2.0f, style.paper);
            ctx.DrawText(edge.label, label, focal ? style.accent : style.muted, 10.0f,
                         wui::WeightNormal, wui::TextAlign::Center, L"Segoe UI");
        }
    }

    for (size_t i = 0; i < graph.nodes.size(); ++i) {
        const MermaidNode& node = graph.nodes[i];
        const wui::Rect r{ox + node.x, oy + node.y, node.w, node.h};
        const bool focal = i == focalNode;
        const wui::Color fill = focal ? style.accentTint
            : node.shape == MermaidShape::Oval ? style.terminalFill : style.nodeFill;
        const wui::Color border = focal ? style.accent
            : node.shape == MermaidShape::Oval ? style.rule : style.ink;

        if (node.shape == MermaidShape::Diamond) {
            const wui::Point top{r.x + r.w * 0.5f, r.y};
            const wui::Point right{r.Right(), r.y + r.h * 0.5f};
            const wui::Point bottom{r.x + r.w * 0.5f, r.Bottom()};
            const wui::Point left{r.x, r.y + r.h * 0.5f};
            ctx.DrawLine(top, right, border, 1.0f);
            ctx.DrawLine(right, bottom, border, 1.0f);
            ctx.DrawLine(bottom, left, border, 1.0f);
            ctx.DrawLine(left, top, border, 1.0f);
        } else if (node.shape == MermaidShape::Oval) {
            const float radius = r.h * 0.42f;
            ctx.FillRoundRect(r, radius, fill);
            ctx.StrokeRect(r, border, 1.0f, radius);
        } else {
            ctx.FillRoundRect(r, 6.0f, fill);
            ctx.StrokeRect(r, border, 1.0f, 6.0f);
        }
        ctx.DrawText(node.label, r, style.ink, 12.0f,
                     wui::WeightSemiBold, wui::TextAlign::Center, L"Segoe UI");
    }
    return graph.height + 20.0f;
}

} // namespace jrim
