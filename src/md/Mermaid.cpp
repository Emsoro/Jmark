// SPDX-License-Identifier: MIT
#include "Mermaid.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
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

// --- date helpers for gantt ------------------------------------------------
// Days since 1970-01-01 (Howard Hinnant's civil calendar algorithms).
int DaysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy =
        (153u * (m > 2u ? m - 3u : m + 9u) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + static_cast<int>(doe) - 719468;
}

void CivilFromDays(int z, int& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    y = static_cast<int>(yoe) + era * 400;
    const unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const unsigned mp = (5u * doy + 2u) / 153u;
    d = doy - (153u * mp + 2u) / 5u + 1u;
    m = mp < 10u ? mp + 3u : mp - 9u;
    y += (m <= 2u) ? 1 : 0;
}

bool ParseDate(const std::string& s, int& serial) {
    const std::string t = Trim(s);
    // Expect exactly YYYY-MM-DD (digits separated by '-').
    size_t i = 0;
    auto digits = [&](int& out, size_t minLen, size_t maxLen) {
        const size_t start = i;
        int v = 0;
        while (i < t.size() && t[i] >= '0' && t[i] <= '9' && i - start < maxLen) {
            v = v * 10 + (t[i] - '0');
            ++i;
        }
        if (i - start < minLen) return false;
        out = v;
        return true;
    };
    int y = 0, m = 0, d = 0;
    if (!digits(y, 4, 4)) return false;
    if (i >= t.size() || t[i] != '-') return false;
    ++i;
    if (!digits(m, 1, 2)) return false;
    if (i >= t.size() || t[i] != '-') return false;
    ++i;
    if (!digits(d, 1, 2)) return false;
    if (i != t.size()) return false;
    if (m < 1 || m > 12 || d < 1 || d > 31) return false;
    serial = DaysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
    return true;
}

// --- shared painting helpers ----------------------------------------------
void DrawArrowHead(wui::PaintCtx& ctx, wui::Point tip, float dx, float dy,
                   wui::Color color) {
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
}

void DrawDashedLine(wui::PaintCtx& ctx, wui::Point a, wui::Point b, wui::Color color,
                    float width, float dash, float gap) {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.5f) return;
    const float ux = dx / len;
    const float uy = dy / len;
    for (float t = 0.0f; t < len; t += dash + gap) {
        const float t2 = std::min(len, t + dash);
        ctx.DrawLine({a.x + ux * t, a.y + uy * t}, {a.x + ux * t2, a.y + uy * t2},
                     color, width);
    }
}

void DrawCubic(wui::PaintCtx& ctx, wui::Point p0, wui::Point p1, wui::Point p2,
               wui::Point p3, wui::Color color, float width) {
    constexpr int kSteps = 18;
    wui::Point prev = p0;
    for (int i = 1; i <= kSteps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSteps);
        const float u = 1.0f - t;
        const float x = u * u * u * p0.x + 3.0f * u * u * t * p1.x +
                        3.0f * u * t * t * p2.x + t * t * t * p3.x;
        const float y = u * u * u * p0.y + 3.0f * u * u * t * p1.y +
                        3.0f * u * t * t * p2.y + t * t * t * p3.y;
        ctx.DrawLine(prev, {x, y}, color, width);
        prev = {x, y};
    }
}

// Soft-elevated card surface: expanding translucent round rects form a diffuse
// micro-shadow, a 1px hairline defines the edge and a faint top highlight adds
// the "lifted paper" sheen. Uses only basic PaintCtx primitives so the D2D,
// software raster and headless recording backends all render the same way.
void PaintSoftCard(wui::PaintCtx& ctx, const wui::Rect& r, float radius,
                   const wui::Color& fill, const wui::Color& border,
                   const MermaidStyle& style, float shadowScale = 1.0f,
                   bool topHighlight = true) {
    if (style.shadow.a > 0.0f && style.shadowSpread > 0.0f && shadowScale > 0.0f) {
        constexpr int kLayers = 5;
        for (int i = kLayers; i >= 1; --i) {
            const float spread = style.shadowSpread * shadowScale *
                                 static_cast<float>(i) / static_cast<float>(kLayers);
            wui::Color layer = style.shadow;
            // Wide faint halo outside, slightly denser closer to the card.
            layer.a = style.shadow.a * (0.10f + 0.06f * static_cast<float>(kLayers - i));
            ctx.FillRoundRect(wui::Rect{r.x - spread, r.y + style.shadowOffsetY - spread,
                                        r.w + 2.0f * spread, r.h + 2.0f * spread},
                              radius + spread, layer);
        }
    }
    ctx.FillRoundRect(r, radius, fill);
    if (border.a > 0.0f) ctx.StrokeRect(r, border, 1.0f, radius);
    if (topHighlight && style.highlight.a > 0.0f && r.w > radius * 2.0f + 8.0f) {
        ctx.DrawLine({r.x + radius, r.y + 0.75f},
                     {r.Right() - radius, r.y + 0.75f}, style.highlight, 1.0f);
    }
}

// Diamond vertices clockwise from the top, for FillPolygon.
void DiamondPoints(const wui::Rect& r, wui::Point (&pts)[4]) {
    pts[0] = {r.x + r.w * 0.5f, r.y};
    pts[1] = {r.Right(), r.y + r.h * 0.5f};
    pts[2] = {r.x + r.w * 0.5f, r.Bottom()};
    pts[3] = {r.x, r.y + r.h * 0.5f};
}

// Diamond decision node with the same soft-elevated card treatment.
void PaintSoftDiamond(wui::PaintCtx& ctx, const wui::Rect& r,
                      const wui::Color& fill, const wui::Color& border,
                      const MermaidStyle& style) {
    wui::Point pts[4];
    if (style.shadow.a > 0.0f && style.shadowSpread > 0.0f) {
        constexpr int kLayers = 5;
        for (int i = kLayers; i >= 1; --i) {
            const float spread = style.shadowSpread * static_cast<float>(i) /
                                 static_cast<float>(kLayers);
            wui::Color layer = style.shadow;
            layer.a = style.shadow.a * (0.10f + 0.06f * static_cast<float>(kLayers - i));
            DiamondPoints(wui::Rect{r.x - spread, r.y + style.shadowOffsetY - spread,
                                    r.w + 2.0f * spread, r.h + 2.0f * spread}, pts);
            ctx.FillPolygon(pts, 4, layer);
        }
    }
    DiamondPoints(r, pts);
    ctx.FillPolygon(pts, 4, fill);
    ctx.DrawLine(pts[0], pts[1], border, 1.0f);
    ctx.DrawLine(pts[1], pts[2], border, 1.0f);
    ctx.DrawLine(pts[2], pts[3], border, 1.0f);
    ctx.DrawLine(pts[3], pts[0], border, 1.0f);
}

// --- flowchart parsing -----------------------------------------------------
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

MermaidGraph ParseFlowchart(const std::vector<std::string>& lines) {
    MermaidGraph graph;
    graph.kind = MermaidKind::Flowchart;
    const std::string first = Trim(lines.front());
    const size_t space = first.find_first_of(" \t");
    std::string dir = space == std::string::npos ? std::string() : Trim(first.substr(space));
    std::transform(dir.begin(), dir.end(), dir.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    graph.horizontal = dir.rfind("LR", 0) == 0 || dir.rfind("RL", 0) == 0;
    for (size_t i = 1; i < lines.size(); ++i) {
        const std::string s = Trim(lines[i]);
        size_t start = 0;
        while (start <= s.size()) {
            const size_t semi = s.find(';', start);
            ParseStatement(graph, s.substr(
                start, semi == std::string::npos ? std::string::npos : semi - start));
            if (semi == std::string::npos) break;
            start = semi + 1;
        }
    }
    if (graph.nodes.empty()) return {};
    graph.valid = true;
    return graph;
}

// --- sequence diagram parsing ----------------------------------------------
MermaidGraph ParseSequence(const std::vector<std::string>& lines) {
    MermaidGraph graph;
    graph.kind = MermaidKind::Sequence;
    auto findActor = [&](const std::wstring& id, const std::wstring& label) -> size_t {
        for (size_t i = 0; i < graph.actors.size(); ++i) {
            if (graph.actors[i].id != id) continue;
            if (!label.empty() && label != id) graph.actors[i].label = label;
            return i;
        }
        MermaidActor actor;
        actor.id = id;
        actor.label = label.empty() ? id : label;
        graph.actors.push_back(actor);
        return graph.actors.size() - 1;
    };

    for (size_t i = 1; i < lines.size(); ++i) {
        const std::string s = Trim(lines[i]);
        if (s.empty() || s[0] == '%') continue;
        if (StartsWithWord(s, "participant") || StartsWithWord(s, "actor")) {
            const size_t sp = s.find_first_of(" \t");
            if (sp == std::string::npos) continue;
            const std::string rest = Trim(s.substr(sp + 1));
            if (rest.empty()) continue;
            std::string id;
            std::string label;
            const size_t sp2 = rest.find_first_of(" \t");
            if (sp2 == std::string::npos) {
                id = rest;
                label = rest;
            } else {
                id = rest.substr(0, sp2);
                const std::string tail = Trim(rest.substr(sp2 + 1));
                if (StartsWithWord(tail, "as")) {
                    label = Trim(tail.substr(2));
                } else {
                    label = rest;
                }
            }
            findActor(wui::Utf8ToWide(id), wui::Utf8ToWide(label));
            continue;
        }
        if (StartsWithWord(s, "title")) {
            graph.title = wui::Utf8ToWide(Trim(s.substr(5)));
            continue;
        }
        if (StartsWithWord(s, "loop") || StartsWithWord(s, "alt") ||
            StartsWithWord(s, "opt") || StartsWithWord(s, "par") ||
            StartsWithWord(s, "critical") || StartsWithWord(s, "break") ||
            StartsWithWord(s, "rect") || StartsWithWord(s, "end") ||
            StartsWithWord(s, "else") || StartsWithWord(s, "and") ||
            StartsWithWord(s, "option") || StartsWithWord(s, "note") ||
            StartsWithWord(s, "activate") || StartsWithWord(s, "deactivate")) {
            continue;
        }
        const size_t colon = s.find(':');
        const std::string head = colon == std::string::npos ? s : Trim(s.substr(0, colon));
        const std::string label = colon == std::string::npos ? std::string()
                                                             : Trim(s.substr(colon + 1));
        static const char* kPatterns[] = {
            "-->>", "->>", "-->", "->", "--x", "-x", "--)", "-)"};
        size_t bestPos = std::string::npos;
        size_t bestLen = 0;
        std::string bestPattern;
        for (const char* pattern : kPatterns) {
            const size_t pos = head.find(pattern);
            const size_t len = std::char_traits<char>::length(pattern);
            if (pos == std::string::npos) continue;
            if (pos < bestPos || (pos == bestPos && len > bestLen)) {
                bestPos = pos;
                bestLen = len;
                bestPattern = pattern;
            }
        }
        if (bestPos == std::string::npos) continue;
        const std::string left = Trim(head.substr(0, bestPos));
        const std::string right = Trim(head.substr(bestPos + bestLen));
        if (left.empty() || right.empty()) continue;
        const size_t from = findActor(wui::Utf8ToWide(left), L"");
        const size_t to = findActor(wui::Utf8ToWide(right), L"");
        MermaidMessage msg;
        msg.from = from;
        msg.to = to;
        msg.label = wui::Utf8ToWide(label);
        msg.dashed = bestPattern.size() >= 2 && bestPattern[0] == '-' && bestPattern[1] == '-';
        msg.arrow = bestPattern.find('>') != std::string::npos ||
                    bestPattern.find('x') != std::string::npos ||
                    bestPattern.find(')') != std::string::npos;
        graph.messages.push_back(msg);
    }
    if (graph.actors.empty()) return {};
    graph.valid = true;
    return graph;
}

// --- mindmap parsing -------------------------------------------------------
MermaidGraph ParseMindmap(const std::vector<std::string>& lines) {
    MermaidGraph graph;
    graph.kind = MermaidKind::Mindmap;
    std::vector<std::pair<int, size_t>> stack; // (indent, node index)
    for (size_t i = 1; i < lines.size(); ++i) {
        const std::string& raw = lines[i];
        const std::string s = Trim(raw);
        if (s.empty() || s.rfind("%%", 0) == 0 || s.rfind("::", 0) == 0) continue;
        int indent = 0;
        for (char c : raw) {
            if (c == ' ') ++indent;
            else if (c == '\t') indent += 4;
            else break;
        }
        std::string text = s;
        if (text.rfind("root", 0) == 0 && text.size() > 4 &&
            (text[4] == '(' || text[4] == '[' || text[4] == '{')) {
            text = Trim(text.substr(4));
        }
        MermaidMindNode node;
        auto endsWith = [&](const std::string& suffix) {
            return text.size() >= suffix.size() &&
                   text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
        };
        if (text.size() >= 4 && text.rfind("((", 0) == 0 && endsWith("))")) {
            node.circle = true;
            text = Trim(text.substr(2, text.size() - 4));
        } else if (text.size() >= 4 && text.rfind("{{", 0) == 0 && endsWith("}}")) {
            node.boxed = true;
            text = Trim(text.substr(2, text.size() - 4));
        } else if (text.size() >= 2 && text.front() == '(' && text.back() == ')') {
            node.rounded = true;
            text = Trim(text.substr(1, text.size() - 2));
        } else if (text.size() >= 2 && text.front() == '[' && text.back() == ']') {
            node.boxed = true;
            text = Trim(text.substr(1, text.size() - 2));
        }
        if (text.empty()) text = s;
        node.label = wui::Utf8ToWide(text);
        while (!stack.empty() && stack.back().first >= indent) stack.pop_back();
        node.parent = stack.empty() ? static_cast<size_t>(-1) : stack.back().second;
        node.depth = stack.empty() ? 0
                                   : graph.mindNodes[stack.back().second].depth + 1;
        const size_t index = graph.mindNodes.size();
        graph.mindNodes.push_back(node);
        stack.emplace_back(indent, index);
    }
    if (graph.mindNodes.empty()) return {};
    graph.valid = true;
    return graph;
}

// --- gantt parsing ---------------------------------------------------------
// A hundred-year timeline is already far beyond any readable chart; clamping
// keeps tick loops, float conversions and date arithmetic bounded even when a
// document contains a huge duration or dates centuries apart.
constexpr int kMaxGanttDays = 36600;

MermaidGraph ParseGantt(const std::vector<std::string>& lines) {
    MermaidGraph graph;
    graph.kind = MermaidKind::Gantt;
    std::wstring currentSection;
    for (size_t i = 1; i < lines.size(); ++i) {
        const std::string s = Trim(lines[i]);
        if (s.empty() || s[0] == '%') continue;
        if (StartsWithWord(s, "title")) {
            graph.title = wui::Utf8ToWide(Trim(s.substr(5)));
            continue;
        }
        if (StartsWithWord(s, "section")) {
            currentSection = wui::Utf8ToWide(Trim(s.substr(7)));
            continue;
        }
        if (StartsWithWord(s, "dateFormat") || StartsWithWord(s, "axisFormat") ||
            StartsWithWord(s, "excludes") || StartsWithWord(s, "includes") ||
            StartsWithWord(s, "todayMarker") || StartsWithWord(s, "tickInterval") ||
            StartsWithWord(s, "weekday") || StartsWithWord(s, "inclusiveEndDates") ||
            StartsWithWord(s, "topAxis") || StartsWithWord(s, "displayMode") ||
            StartsWithWord(s, "accTitle") || StartsWithWord(s, "accDescr")) {
            continue;
        }
        const size_t colon = s.find(':');
        if (colon == std::string::npos) continue;
        MermaidGanttTask task;
        task.name = wui::Utf8ToWide(Trim(s.substr(0, colon)));
        task.section = currentSection;
        const std::string meta = s.substr(colon + 1);
        std::vector<std::string> parts;
        size_t start = 0;
        while (start <= meta.size()) {
            const size_t comma = meta.find(',', start);
            parts.push_back(Trim(meta.substr(
                start, comma == std::string::npos ? std::string::npos : comma - start)));
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        bool hasId = false;
        for (const auto& part : parts) {
            if (part.empty()) continue;
            const std::string lower = Lower(part);
            if (lower == "done" || lower == "active" || lower == "crit" ||
                lower == "milestone") {
                if (lower == "milestone") task.milestone = true;
                continue;
            }
            if (StartsWithWord(lower, "after")) {
                const std::string rest = Trim(part.substr(5));
                const size_t sp = rest.find_first_of(" \t");
                task.afterId = wui::Utf8ToWide(sp == std::string::npos
                                                   ? rest : rest.substr(0, sp));
                continue;
            }
            int serial = 0;
            if (ParseDate(part, serial)) {
                task.startDate = serial;
                task.hasDate = true;
                continue;
            }
            if (part.size() >= 2 && std::isdigit(static_cast<unsigned char>(part[0]))) {
                errno = 0;
                char* end = nullptr;
                const long n = std::strtol(part.c_str(), &end, 10);
                if (errno != ERANGE && end && end != part.c_str() && *end && !end[1]) {
                    const char unit = static_cast<char>(
                        std::tolower(static_cast<unsigned char>(*end)));
                    if (unit == 'd' || unit == 'w' || unit == 'h' ||
                        unit == 'm' || unit == 'y') {
                        long long days = n;
                        if (unit == 'w') days = static_cast<long long>(n) * 7;
                        else if (unit == 'h') days = std::max(1LL, static_cast<long long>(n) / 8);
                        else if (unit == 'm') days = static_cast<long long>(n) * 30;
                        else if (unit == 'y') days = static_cast<long long>(n) * 365;
                        days = std::clamp(days, 1LL,
                                          static_cast<long long>(kMaxGanttDays));
                        task.durationDays = static_cast<int>(days);
                        continue;
                    }
                }
            }
            if (!hasId) {
                task.id = wui::Utf8ToWide(part);
                hasId = true;
            }
        }
        if (task.milestone) task.durationDays = 0;
        graph.ganttTasks.push_back(task);
    }
    if (graph.ganttTasks.empty()) return {};

    // Resolve explicit dates to a common origin, then chain `after <id>` tasks.
    int minSerial = 0;
    bool haveDate = false;
    for (const auto& task : graph.ganttTasks) {
        if (!task.hasDate) continue;
        if (!haveDate || task.startDate < minSerial) {
            minSerial = task.startDate;
            haveDate = true;
        }
    }
    if (!haveDate) minSerial = DaysFromCivil(2026, 1, 1);
    graph.ganttStartDate = minSerial;
    std::vector<bool> resolved(graph.ganttTasks.size(), false);
    for (size_t i = 0; i < graph.ganttTasks.size(); ++i) {
        auto& task = graph.ganttTasks[i];
        if (task.hasDate) {
            task.startDay = static_cast<int>(std::clamp<long long>(
                static_cast<long long>(task.startDate) - minSerial, 0, kMaxGanttDays));
            resolved[i] = true;
        } else if (task.afterId.empty()) {
            task.startDay = 0;
            resolved[i] = true;
        }
    }
    for (size_t pass = 0; pass < graph.ganttTasks.size(); ++pass) {
        bool changed = false;
        for (size_t i = 0; i < graph.ganttTasks.size(); ++i) {
            if (resolved[i] || graph.ganttTasks[i].afterId.empty()) continue;
            for (size_t j = 0; j < graph.ganttTasks.size(); ++j) {
                if (!resolved[j] || graph.ganttTasks[j].id != graph.ganttTasks[i].afterId) {
                    continue;
                }
                const long long day =
                    static_cast<long long>(graph.ganttTasks[j].startDay) +
                    graph.ganttTasks[j].durationDays;
                graph.ganttTasks[i].startDay = static_cast<int>(
                    std::clamp(day, 0LL, static_cast<long long>(kMaxGanttDays)));
                resolved[i] = true;
                changed = true;
                break;
            }
        }
        if (!changed) break;
    }
    for (size_t i = 0; i < graph.ganttTasks.size(); ++i) {
        if (!resolved[i]) graph.ganttTasks[i].startDay = 0;
    }
    int days = 1;
    for (const auto& task : graph.ganttTasks) {
        const long long end = static_cast<long long>(task.startDay) +
                              std::max(1, task.durationDays);
        days = std::max(days, static_cast<int>(
            std::min<long long>(end, kMaxGanttDays)));
    }
    graph.ganttDays = days;
    graph.valid = true;
    return graph;
}

// --- flowchart layout ------------------------------------------------------
void LayoutFlowchart(MermaidGraph& graph, float maxWidth, const MermaidMeasure& measure) {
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

// --- sequence layout -------------------------------------------------------
void LayoutSequence(MermaidGraph& graph, float maxWidth, const MermaidMeasure& measure) {
    if (graph.actors.empty()) return;
    constexpr float kMargin = 16.0f;
    constexpr float kActorH = 34.0f;
    constexpr float kMinActorW = 96.0f;
    constexpr float kMsgGap = 46.0f;
    constexpr float kFontSize = 12.0f;

    for (auto& actor : graph.actors) {
        const float textW = measure ? measure(actor.label, kFontSize)
                                    : static_cast<float>(actor.label.size()) * kFontSize * 0.6f;
        actor.w = Snap4(std::max(kMinActorW, textW + 36.0f));
    }
    const size_t n = graph.actors.size();
    float minSpacing = 0.0f;
    for (size_t i = 0; i + 1 < n; ++i) {
        minSpacing = std::max(minSpacing,
            (graph.actors[i].w + graph.actors[i + 1].w) * 0.5f + 28.0f);
    }
    const float usable = std::max(maxWidth,
        kMargin * 2.0f + graph.actors.front().w * 0.5f +
        graph.actors.back().w * 0.5f + minSpacing * static_cast<float>(n > 1 ? n - 1 : 0));
    if (n == 1) {
        graph.actors[0].x = usable * 0.5f;
    } else {
        const float first = kMargin + graph.actors.front().w * 0.5f;
        const float last = usable - kMargin - graph.actors.back().w * 0.5f;
        const float even = (last - first) / static_cast<float>(n - 1);
        const float spacing = std::max(even, minSpacing);
        for (size_t i = 0; i < n; ++i) {
            graph.actors[i].x = first + spacing * static_cast<float>(i);
        }
    }
    graph.width = usable;
    float y = 14.0f + kActorH + 36.0f;
    for (auto& msg : graph.messages) {
        msg.y = y;
        msg.labelW = measure ? measure(msg.label, 11.0f)
                             : static_cast<float>(msg.label.size()) * 11.0f * 0.6f;
        y += kMsgGap;
    }
    graph.height = (graph.messages.empty() ? 14.0f + kActorH : y - kMsgGap) + 30.0f;
}

// --- mindmap layout --------------------------------------------------------
void LayoutMindmap(MermaidGraph& graph, float maxWidth, const MermaidMeasure& measure) {
    auto& nodes = graph.mindNodes;
    if (nodes.empty()) return;
    constexpr float kMargin = 16.0f;
    constexpr float kFontSize = 12.0f;
    constexpr float kRootFont = 13.0f;
    constexpr float kNodeH = 32.0f;
    constexpr float kRootH = 44.0f;
    constexpr float kRowH = 38.0f;
    constexpr float kMinGap = 18.0f;
    constexpr float kGap = 44.0f;

    int maxDepth = 0;
    for (const auto& node : nodes) maxDepth = std::max(maxDepth, node.depth);
    std::vector<float> colW(static_cast<size_t>(maxDepth) + 1, 0.0f);
    for (auto& node : nodes) {
        const float fontSize = node.depth == 0 ? kRootFont : kFontSize;
        const float textW = measure ? measure(node.label, fontSize)
                                    : static_cast<float>(node.label.size()) * fontSize * 0.6f;
        const float pad = node.depth == 0 ? 44.0f : 26.0f;
        float w = std::max(node.depth == 0 ? 110.0f : 68.0f, textW + pad);
        if (node.depth == 0 && node.circle) w = std::max(w, 96.0f);
        node.w = Snap4(w);
        node.h = node.depth == 0 ? kRootH : kNodeH;
        colW[static_cast<size_t>(node.depth)] =
            std::max(colW[static_cast<size_t>(node.depth)], node.w);
    }

    std::vector<std::vector<size_t>> children(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].parent < nodes.size()) children[nodes[i].parent].push_back(i);
    }
    float sumW = 0.0f;
    for (float w : colW) sumW += w;
    float gap = kGap;
    if (maxDepth > 0 && sumW + kMargin * 2.0f + gap * static_cast<float>(maxDepth) > maxWidth) {
        gap = std::max(kMinGap,
            (maxWidth - kMargin * 2.0f - sumW) / static_cast<float>(maxDepth));
    }
    std::vector<float> colX(static_cast<size_t>(maxDepth) + 1, kMargin);
    for (int d = 1; d <= maxDepth; ++d) {
        colX[static_cast<size_t>(d)] = colX[static_cast<size_t>(d - 1)] +
            colW[static_cast<size_t>(d - 1)] + gap;
    }

    float nextRow = 0.0f;
    // Iterative post-order traversal: a deeply nested mindmap must not consume
    // one native stack frame per level (stack overflow cannot be caught).
    std::vector<std::pair<size_t, bool>> stack;
    const auto placeX = [&](size_t index) {
        const size_t depth = static_cast<size_t>(nodes[index].depth);
        nodes[index].x = colX[depth] + (colW[depth] - nodes[index].w) * 0.5f;
    };
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].parent < nodes.size()) continue;
        stack.emplace_back(i, false);
        while (!stack.empty()) {
            const auto [index, expanded] = stack.back();
            stack.pop_back();
            const auto& kids = children[index];
            if (!expanded) {
                if (kids.empty()) {
                    const float center = nextRow * kRowH + kRowH * 0.5f;
                    nodes[index].y = center - nodes[index].h * 0.5f;
                    ++nextRow;
                    placeX(index);
                } else {
                    stack.emplace_back(index, true);
                    for (size_t k = kids.size(); k-- > 0;) {
                        stack.emplace_back(kids[k], false);
                    }
                }
            } else {
                float sum = 0.0f;
                for (size_t child : kids) {
                    sum += nodes[child].y + nodes[child].h * 0.5f;
                }
                const float center = sum / static_cast<float>(kids.size());
                nodes[index].y = center - nodes[index].h * 0.5f;
                placeX(index);
            }
        }
    }
    graph.width = std::max(maxWidth, colX.back() + colW.back() + kMargin);
    graph.height = kMargin * 2.0f + nextRow * kRowH;
}

// --- gantt layout ----------------------------------------------------------
void LayoutGantt(MermaidGraph& graph, float maxWidth, const MermaidMeasure& measure) {
    auto& tasks = graph.ganttTasks;
    if (tasks.empty()) return;
    constexpr float kMargin = 16.0f;
    constexpr float kTitleH = 30.0f;
    constexpr float kHeaderH = 26.0f;
    constexpr float kSectionH = 22.0f;
    constexpr float kTaskH = 30.0f;
    constexpr float kFont = 11.5f;

    graph.ganttRows.clear();
    float labelW = 112.0f;
    for (const auto& task : tasks) {
        const float nameW = measure ? measure(task.name, kFont)
                                    : static_cast<float>(task.name.size()) * kFont * 0.6f;
        labelW = std::max(labelW, nameW + 34.0f);
        if (!task.section.empty()) {
            const float secW = measure ? measure(task.section, kFont)
                                       : static_cast<float>(task.section.size()) * kFont * 0.6f;
            labelW = std::max(labelW, secW + 34.0f);
        }
    }
    labelW = std::min(labelW, std::max(120.0f, maxWidth * 0.42f));
    graph.ganttLabelW = Snap4(labelW);
    const int days = std::max(1, graph.ganttDays);
    const float timelineW = std::max(80.0f, maxWidth - kMargin * 2.0f - graph.ganttLabelW);
    graph.ganttDayW = timelineW / static_cast<float>(days);

    float y = kMargin;
    if (!graph.title.empty()) y += kTitleH;
    graph.ganttHeaderY = y;
    y += kHeaderH;
    std::wstring currentSection;
    for (size_t i = 0; i < tasks.size(); ++i) {
        auto& task = tasks[i];
        if (task.section != currentSection) {
            currentSection = task.section;
            if (!currentSection.empty()) {
                MermaidGanttRow row;
                row.label = currentSection;
                row.section = true;
                row.y = y;
                row.h = kSectionH;
                graph.ganttRows.push_back(row);
                y += kSectionH;
            }
        }
        MermaidGanttRow row;
        row.label = task.name;
        row.task = i;
        row.y = y;
        row.h = kTaskH;
        graph.ganttRows.push_back(row);
        task.y = y;
        task.h = kTaskH;
        y += kTaskH;
    }
    graph.width = kMargin * 2.0f + graph.ganttLabelW + timelineW;
    graph.height = y + kMargin;
}

// --- painting --------------------------------------------------------------
float PaintFlowchart(wui::PaintCtx& ctx, const MermaidGraph& graph,
                     const wui::Rect& rect, const MermaidStyle& style) {
    if (!graph.valid || graph.nodes.empty()) return 0.0f;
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
        if (edge.arrow) DrawArrowHead(ctx, b, direction.x, direction.y, line);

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
        const wui::Color border = focal ? style.accent : style.cardBorder;

        if (node.shape == MermaidShape::Diamond) {
            PaintSoftDiamond(ctx, r, style.nodeFill, style.cardBorder, style);
        } else if (node.shape == MermaidShape::Oval) {
            const float radius = r.h * 0.42f;
            PaintSoftCard(ctx, r, radius, fill, border, style, 0.7f, false);
        } else {
            PaintSoftCard(ctx, r, 10.0f, fill, border, style);
        }
        ctx.DrawText(node.label, r, style.ink, 12.0f,
                     wui::WeightSemiBold, wui::TextAlign::Center, L"Segoe UI");
    }
    return graph.height + 20.0f;
}

void PaintSequence(wui::PaintCtx& ctx, const MermaidGraph& graph, const wui::Rect& rect,
                   const MermaidStyle& style) {
    const float ox = rect.x + 10.0f;
    const float oy = rect.y + 10.0f;
    const float headerY = 14.0f;
    const float actorH = 34.0f;
    const float lifelineBottom = graph.height - 14.0f;

    // Dashed vertical lifelines.
    for (const auto& actor : graph.actors) {
        const float x = ox + actor.x;
        const float y0 = oy + headerY + actorH;
        for (float y = y0; y < oy + lifelineBottom; y += 8.0f) {
            ctx.DrawLine({x, y}, {x, std::min(y + 4.0f, oy + lifelineBottom)},
                         style.rule, 1.1f);
        }
    }
    // Participant boxes.
    for (const auto& actor : graph.actors) {
        const wui::Rect r{ox + actor.x - actor.w * 0.5f, oy + headerY, actor.w, actorH};
        PaintSoftCard(ctx, r, 8.0f, style.nodeFill, style.cardBorder, style);
        ctx.DrawText(actor.label, r, style.ink, 12.0f, wui::WeightSemiBold,
                     wui::TextAlign::Center, L"Segoe UI");
    }
    // Messages.
    for (const auto& msg : graph.messages) {
        if (msg.from >= graph.actors.size() || msg.to >= graph.actors.size()) continue;
        const float x1 = ox + graph.actors[msg.from].x;
        const float x2 = ox + graph.actors[msg.to].x;
        const float y = oy + msg.y;
        const wui::Color line = style.muted;
        const float labelW = std::max(48.0f, msg.labelW + 12.0f);
        if (msg.from == msg.to) {
            const float reach = 26.0f;
            const float down = 20.0f;
            auto segment = [&](wui::Point a, wui::Point b) {
                if (msg.dashed) DrawDashedLine(ctx, a, b, line, 1.3f, 5.0f, 4.0f);
                else ctx.DrawLine(a, b, line, 1.3f);
            };
            segment({x1, y}, {x1 + reach, y});
            segment({x1 + reach, y}, {x1 + reach, y + down});
            segment({x1 + reach, y + down}, {x1 + 2.0f, y + down});
            if (msg.arrow) DrawArrowHead(ctx, {x1 + 2.0f, y + down}, -1.0f, 0.0f, line);
            if (!msg.label.empty()) {
                const wui::Rect lr{x1 + reach + 8.0f, y + 4.0f, labelW, 18.0f};
                ctx.DrawText(msg.label, lr, style.ink, 11.0f, wui::WeightNormal,
                             wui::TextAlign::Left, L"Segoe UI");
            }
        } else {
            const float dir = x2 > x1 ? 1.0f : -1.0f;
            if (msg.dashed) DrawDashedLine(ctx, {x1, y}, {x2, y}, line, 1.3f, 6.0f, 4.0f);
            else ctx.DrawLine({x1, y}, {x2, y}, line, 1.3f);
            if (msg.arrow) DrawArrowHead(ctx, {x2, y}, dir, 0.0f, line);
            if (!msg.label.empty()) {
                const float mid = (x1 + x2) * 0.5f;
                const wui::Rect lr{mid - labelW * 0.5f, y - 24.0f, labelW, 18.0f};
                ctx.DrawText(msg.label, lr, style.ink, 11.0f, wui::WeightNormal,
                             wui::TextAlign::Center, L"Segoe UI");
            }
        }
    }
}

void PaintMindmap(wui::PaintCtx& ctx, const MermaidGraph& graph, const wui::Rect& rect,
                  const MermaidStyle& style) {
    const float ox = rect.x + 10.0f;
    const float oy = rect.y + 10.0f;
    const auto& nodes = graph.mindNodes;
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (node.parent >= nodes.size()) continue;
        const auto& parent = nodes[node.parent];
        const wui::Point p0{ox + parent.x + parent.w, oy + parent.y + parent.h * 0.5f};
        const wui::Point p3{ox + node.x, oy + node.y + node.h * 0.5f};
        const float dx = std::max(12.0f, (p3.x - p0.x) * 0.5f);
        DrawCubic(ctx, p0, {p0.x + dx, p0.y}, {p3.x - dx, p3.y}, p3, style.rule, 1.4f);
    }
    for (const auto& node : nodes) {
        const wui::Rect r{ox + node.x, oy + node.y, node.w, node.h};
        if (node.depth == 0) {
            const float radius = r.h * 0.5f;
            PaintSoftCard(ctx, r, radius, style.accentTint, style.accent, style, 0.8f, false);
            ctx.DrawText(node.label, r, style.ink, 13.0f, wui::WeightSemiBold,
                         wui::TextAlign::Center, L"Segoe UI");
        } else if (node.depth == 1) {
            PaintSoftCard(ctx, r, 10.0f, style.nodeFill, style.cardBorder, style);
            ctx.DrawText(node.label, r, style.ink, 12.0f, wui::WeightSemiBold,
                         wui::TextAlign::Center, L"Segoe UI");
        } else {
            PaintSoftCard(ctx, r, 8.0f, style.terminalFill, style.cardBorder, style, 0.7f);
            ctx.DrawText(node.label, r, style.ink, 12.0f, wui::WeightNormal,
                         wui::TextAlign::Center, L"Segoe UI");
        }
    }
}

void PaintGantt(wui::PaintCtx& ctx, const MermaidGraph& graph, const wui::Rect& rect,
                const MermaidStyle& style) {
    const float ox = rect.x + 10.0f;
    const float oy = rect.y + 10.0f;
    const float labelW = graph.ganttLabelW;
    const float dayW = graph.ganttDayW;
    const float totalW = labelW + dayW * static_cast<float>(graph.ganttDays);
    const float timelineX = ox + labelW;
    constexpr float kHeaderH = 26.0f;

    if (!graph.title.empty()) {
        ctx.DrawText(graph.title, wui::Rect{ox, oy, totalW, 24.0f}, style.ink, 14.0f,
                     wui::WeightSemiBold, wui::TextAlign::Left, L"Segoe UI");
    }
    const float headerY = oy + graph.ganttHeaderY;
    const wui::Rect headerRect{ox, headerY, totalW, kHeaderH};
    ctx.FillRoundRect(headerRect, 6.0f, style.terminalFill);
    ctx.StrokeRect(headerRect, style.cardBorder, 1.0f, 6.0f);
    ctx.DrawText(L"任务", wui::Rect{ox + 8.0f, headerY, labelW - 12.0f, kHeaderH},
                 style.muted, 10.5f, wui::WeightSemiBold, wui::TextAlign::Left, L"Segoe UI");

    int tickStep = 1;
    while (tickStep < (1 << 20) && tickStep * dayW < 44.0f) tickStep *= 2;
    for (int d = 0; d < graph.ganttDays; d += tickStep) {
        int year = 0;
        unsigned month = 0, day = 0;
        CivilFromDays(graph.ganttStartDate + d, year, month, day);
        const std::wstring text = std::to_wstring(month) + L"-" +
            (day < 10u ? L"0" : L"") + std::to_wstring(day);
        ctx.DrawText(text, wui::Rect{timelineX + d * dayW, headerY, dayW, kHeaderH},
                     style.muted, 10.5f, wui::WeightNormal, wui::TextAlign::Center,
                     L"Segoe UI");
    }

    // Row bands, left-column labels and row separators.
    for (const auto& row : graph.ganttRows) {
        const wui::Rect rr{ox, oy + row.y, totalW, row.h};
        if (row.section) {
            ctx.FillRect(rr, style.terminalFill);
            if (!row.label.empty()) {
                ctx.DrawText(row.label, wui::Rect{ox + 8.0f, oy + row.y, labelW - 12.0f, row.h},
                             style.accent, 11.0f, wui::WeightSemiBold, wui::TextAlign::Left,
                             L"Segoe UI");
            }
        } else {
            ctx.DrawLine({ox, oy + row.y + row.h}, {ox + totalW, oy + row.y + row.h},
                         style.rule, 0.8f);
            if (row.task < graph.ganttTasks.size()) {
                const auto& task = graph.ganttTasks[row.task];
                ctx.DrawText(task.name,
                             wui::Rect{ox + 16.0f, oy + row.y, labelW - 20.0f, row.h},
                             style.ink, 11.5f, wui::WeightNormal, wui::TextAlign::Left,
                             L"Segoe UI");
            }
        }
    }

    // Grid lines over the timeline.
    const float gridTop = headerY + kHeaderH;
    const float gridBottom = oy + graph.height - 16.0f;
    for (int d = 0; d <= graph.ganttDays; d += tickStep) {
        const float x = timelineX + d * dayW;
        ctx.DrawLine({x, gridTop}, {x, gridBottom}, style.rule, 1.0f);
    }
    if ((graph.ganttDays % tickStep) != 0) {
        const float x = timelineX + graph.ganttDays * dayW;
        ctx.DrawLine({x, gridTop}, {x, gridBottom}, style.rule, 1.0f);
    }

    // Task bars on top of the grid.
    for (const auto& task : graph.ganttTasks) {
        if (task.milestone) {
            const float cx = timelineX + (task.startDay + 0.5f) * dayW;
            const float cy = oy + task.y + task.h * 0.5f;
            const float r = 6.0f;
            const wui::Point top{cx, cy - r};
            const wui::Point right{cx + r, cy};
            const wui::Point bottom{cx, cy + r};
            const wui::Point left{cx - r, cy};
            ctx.DrawLine(top, right, style.accent, 1.5f);
            ctx.DrawLine(right, bottom, style.accent, 1.5f);
            ctx.DrawLine(bottom, left, style.accent, 1.5f);
            ctx.DrawLine(left, top, style.accent, 1.5f);
            continue;
        }
        const float x = timelineX + task.startDay * dayW + 2.0f;
        const float w = std::max(6.0f, task.durationDays * dayW - 4.0f);
        const float y = oy + task.y + 6.0f;
        const float h = task.h - 12.0f;
        PaintSoftCard(ctx, wui::Rect{x, y, w, h}, 5.0f, style.accent,
                      style.accent, style, 0.5f, false);
        if (w >= 44.0f && task.durationDays > 0) {
            const std::wstring text = std::to_wstring(task.durationDays) + L"d";
            ctx.DrawText(text, wui::Rect{x, y, w, h}, style.paper, 10.0f,
                         wui::WeightSemiBold, wui::TextAlign::Center, L"Segoe UI");
        }
    }
}

} // namespace

MermaidStyle DiagramDesignLightStyle() {
    const auto rgb = [](unsigned hex, float alpha = 1.0f) {
        return wui::Color{static_cast<float>((hex >> 16) & 0xFF) / 255.0f,
                          static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
                          static_cast<float>(hex & 0xFF) / 255.0f,
                          alpha, wui::Token::None};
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
    style.cardBorder = rgb(0xE2E5EB);   // hairline card edge
    style.shadow = rgb(0x1F2430, 0.06f);// soft cool-slate micro-shadow
    style.highlight = rgb(0xFFFFFF, 0.90f); // inner top-edge sheen
    style.shadowSpread = 3.0f;
    style.shadowOffsetY = 1.5f;
    return style;
}

MermaidStyle ThemeLightMermaidStyle(const wui::ThemePalette& palette, wui::Color canvas) {
    const auto at = [&](wui::Token t) {
        return wui::ResolveColor(wui::Color{0.0f, 0.0f, 0.0f, 1.0f, t}, palette);
    };
    const auto mix = [](const wui::Color& a, const wui::Color& b, float t) {
        return wui::Color{a.r + (b.r - a.r) * t,
                          a.g + (b.g - a.g) * t,
                          a.b + (b.b - a.b) * t, 1.0f, wui::Token::None};
    };
    MermaidStyle style;
    style.paper = canvas;                            // theme's code/diagram surface
    style.ink = at(wui::Token::TextPrimary);
    style.muted = at(wui::Token::TextSecondary);
    style.rule = at(wui::Token::CardBorder);
    style.accent = at(wui::Token::Accent);
    style.accentTint = mix(canvas, style.accent, 0.10f); // soft accent wash over canvas
    style.nodeFill = at(wui::Token::CardBackground);     // white card lifted off canvas
    style.terminalFill = mix(canvas, style.nodeFill, 0.55f);
    style.cardBorder = at(wui::Token::CardBorder);
    style.shadow = wui::Color{0.12f, 0.14f, 0.19f, 0.06f, wui::Token::None};
    style.highlight = wui::Color{1.0f, 1.0f, 1.0f, 0.90f, wui::Token::None};
    style.shadowSpread = 3.0f;
    style.shadowOffsetY = 1.5f;
    return style;
}

MermaidStyle DiagramDesignDarkStyle() {
    const auto rgb = [](unsigned hex, float alpha = 1.0f) {
        return wui::Color{static_cast<float>((hex >> 16) & 0xFF) / 255.0f,
                          static_cast<float>((hex >> 8) & 0xFF) / 255.0f,
                          static_cast<float>(hex & 0xFF) / 255.0f,
                          alpha, wui::Token::None};
    };
    MermaidStyle style;
    // Same couture palette as the Obsidian editor theme: black paper, ivory ink,
    // champagne secondary, antique gold accent.
    style.paper = rgb(0x1A1A1A);
    style.ink = rgb(0xF5F0E8);
    style.muted = rgb(0xC3B394);
    style.rule = rgb(0x3B342A);
    style.accent = rgb(0xA88D5C);
    style.accentTint = rgb(0x453A26);
    style.nodeFill = rgb(0x232019);
    style.terminalFill = rgb(0x201E1A);
    style.cardBorder = rgb(0x4A4336);
    style.shadow = rgb(0x000000, 0.18f);
    style.highlight = rgb(0xF5F0E8, 0.10f);
    style.shadowSpread = 3.5f;
    style.shadowOffsetY = 1.5f;
    return style;
}

MermaidGraph ParseMermaid(const std::string& src) {
    std::vector<std::string> lines;
    std::istringstream in(src);
    std::string line;
    while (std::getline(in, line)) {
        const std::string s = Trim(line);
        if (s.empty() || s.rfind("%%", 0) == 0) continue;
        lines.push_back(line);
    }
    if (lines.empty()) return {};
    const std::string first = Trim(lines.front());
    if (StartsWithWord(first, "graph") || StartsWithWord(first, "flowchart")) {
        return ParseFlowchart(lines);
    }
    if (StartsWithWord(first, "sequenceDiagram")) return ParseSequence(lines);
    if (StartsWithWord(first, "mindmap")) return ParseMindmap(lines);
    if (StartsWithWord(first, "gantt")) return ParseGantt(lines);
    return {};
}

void LayoutMermaid(MermaidGraph& graph, float maxWidth, const MermaidMeasure& measure) {
    if (!graph.valid) return;
    switch (graph.kind) {
        case MermaidKind::Flowchart:
            LayoutFlowchart(graph, maxWidth, measure);
            break;
        case MermaidKind::Sequence:
            LayoutSequence(graph, maxWidth, measure);
            break;
        case MermaidKind::Mindmap:
            LayoutMindmap(graph, maxWidth, measure);
            break;
        case MermaidKind::Gantt:
            LayoutGantt(graph, maxWidth, measure);
            break;
    }
}

float PaintMermaid(wui::PaintCtx& ctx, const MermaidGraph& graph,
                   const wui::Rect& rect, const MermaidStyle& style) {
    if (!graph.valid) return 0.0f;
    if (graph.kind == MermaidKind::Flowchart && graph.nodes.empty()) return 0.0f;
    if (graph.kind != MermaidKind::Flowchart &&
        (graph.width <= 0.0f || graph.height <= 0.0f)) return 0.0f;
    PaintSoftCard(ctx, rect, 12.0f, style.paper, style.cardBorder, style, 1.2f);
    switch (graph.kind) {
        case MermaidKind::Flowchart:
            PaintFlowchart(ctx, graph, rect, style);
            break;
        case MermaidKind::Sequence:
            PaintSequence(ctx, graph, rect, style);
            break;
        case MermaidKind::Mindmap:
            PaintMindmap(ctx, graph, rect, style);
            break;
        case MermaidKind::Gantt:
            PaintGantt(ctx, graph, rect, style);
            break;
    }
    return graph.height + 20.0f;
}

} // namespace jrim
