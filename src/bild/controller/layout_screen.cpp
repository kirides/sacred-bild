#include "layout_screen.h"
#include "gamepad.h"
#include "overlay/overlay.h"
#include "settings/config/controller.h"
#include "log.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace
{
    using Bindings::Action;
    using Gamepad::Style;
    using LayoutScreen::BindingList;

    constexpr ImU32 kShade = IM_COL32(0, 0, 0, 215);
    constexpr ImU32 kPanel = IM_COL32(18, 15, 13, 245);
    constexpr ImU32 kGold = IM_COL32(212, 168, 74, 255);
    constexpr ImU32 kGoldDim = IM_COL32(140, 110, 46, 255);
    constexpr ImU32 kText = IM_COL32(237, 227, 204, 255);
    constexpr ImU32 kTextDim = IM_COL32(140, 130, 112, 255);
    constexpr ImU32 kBody = IM_COL32(44, 39, 34, 255);
    constexpr ImU32 kPart = IM_COL32(70, 62, 52, 255);
    constexpr ImU32 kInk = IM_COL32(16, 13, 11, 255);
    constexpr ImU32 kLit = IM_COL32(232, 160, 40, 255);

    int g_page = 0;             // 0: the plain buttons, then one per modifier
    bool g_first = true;

    // Where things are drawn: units of a 1024x768 screen around the panel's center.
    struct View
    {
        ImDrawList* list;
        ImVec2 center;
        float s;

        ImVec2 at(float x, float y) const { return {center.x + x * s, center.y + y * s}; }
        float textWidth(const char* text, float size) const
        {
            return ImGui::GetFont()->CalcTextSizeA(size * s, FLT_MAX, 0.0f, text).x / s;
        }
        // (x, y): the left end (align 0), middle (0.5) or right end (1) of the line's vertical center.
        void text(const char* line, float x, float y, float size, ImU32 color, float align = 0.0f) const
        {
            const ImVec2 p = at(x - textWidth(line, size) * align, y - size * 0.5f);
            list->AddText(ImGui::GetFont(), size * s, ImVec2(std::floor(p.x), std::floor(p.y)), color, line);
        }
        void circle(float x, float y, float r, ImU32 fill, ImU32 edge, float width = 1.5f) const
        {
            list->AddCircleFilled(at(x, y), r * s, fill);
            list->AddCircle(at(x, y), r * s, edge, 0, width * s);
        }
        void box(float x0, float y0, float x1, float y1, float round, ImU32 fill, ImU32 edge) const
        {
            list->AddRectFilled(at(x0, y0), at(x1, y1), fill, round * s);
            list->AddRect(at(x0, y0), at(x1, y1), edge, round * s, 0, 1.5f * s);
        }
    };

    // ---- The pad's labels ----

    const char* shortName(Style style, uint32_t button)
    {
        const bool ps = style == Style::PlayStation, ns = style == Style::Switch;
        switch (button)
        {
        case Gamepad::A: return ns ? "B" : "A";
        case Gamepad::B: return ns ? "A" : "B";
        case Gamepad::X: return ns ? "Y" : "X";
        case Gamepad::Y: return ns ? "X" : "Y";
        case Gamepad::LB: return ps ? "L1" : ns ? "L" : "LB";
        case Gamepad::RB: return ps ? "R1" : ns ? "R" : "RB";
        case Gamepad::LT: return ps ? "L2" : ns ? "ZL" : "LT";
        case Gamepad::RT: return ps ? "R2" : ns ? "ZR" : "RT";
        case Gamepad::Back: return ps ? "Create" : ns ? "-" : "View";
        case Gamepad::Start: return ps ? "Options" : ns ? "+" : "Menu";
        case Gamepad::L3: return "L3";
        case Gamepad::R3: return "R3";
        case Gamepad::Up: return "Up";
        case Gamepad::Down: return "Down";
        case Gamepad::Left: return "Left";
        case Gamepad::Right: return "Right";
        default: return "";
        }
    }

    bool isFace(uint32_t button)
    {
        return button == Gamepad::A || button == Gamepad::B || button == Gamepad::X || button == Gamepad::Y;
    }

    bool isDpad(uint32_t button)
    {
        return button == Gamepad::Up || button == Gamepad::Down || button == Gamepad::Left || button == Gamepad::Right;
    }

    // A face button's mark in a circle of radius r: the letter, or on a PlayStation pad its plain geometric shape.
    void faceMark(const View& v, Style style, uint32_t button, float x, float y, float r, ImU32 color)
    {
        if (style != Style::PlayStation)
        {
            v.text(shortName(style, button), x, y, r * 1.5f, color, 0.5f);
            return;
        }
        const float h = r * 0.48f, w = 1.8f * v.s;
        switch (button)
        {
        case Gamepad::A:
            v.list->AddLine(v.at(x - h, y - h), v.at(x + h, y + h), color, w);
            v.list->AddLine(v.at(x - h, y + h), v.at(x + h, y - h), color, w);
            break;
        case Gamepad::B:
            v.list->AddCircle(v.at(x, y), h * 1.15f * v.s, color, 0, w);
            break;
        case Gamepad::X:
            v.list->AddRect(v.at(x - h, y - h), v.at(x + h, y + h), color, 0.0f, 0, w);
            break;
        default:
            v.list->AddTriangle(v.at(x, y - h * 1.2f), v.at(x + h * 1.15f, y + h * 0.8f),
                v.at(x - h * 1.15f, y + h * 0.8f), color, w);
            break;
        }
    }

    // The chip naming a button at the start of a callout, centered on (x, y).
    void chip(const View& v, Style style, uint32_t button, float x, float y)
    {
        if (isFace(button))
        {
            v.circle(x, y, 12.0f, kPart, kGold);
            faceMark(v, style, button, x, y, 12.0f, kText);
            return;
        }
        if (isDpad(button))
        {
            v.box(x - 4.0f, y - 12.0f, x + 4.0f, y + 12.0f, 1.0f, kPart, kGoldDim);
            v.box(x - 12.0f, y - 4.0f, x + 12.0f, y + 4.0f, 1.0f, kPart, kGoldDim);
            const float dx = button == Gamepad::Left ? -8.0f : button == Gamepad::Right ? 8.0f : 0.0f;
            const float dy = button == Gamepad::Up ? -8.0f : button == Gamepad::Down ? 8.0f : 0.0f;
            v.box(x + dx - 4.0f, y + dy - 4.0f, x + dx + 4.0f, y + dy + 4.0f, 1.0f, kLit, kLit);
            return;
        }
        const char* name = shortName(style, button);
        const float half = std::max(15.0f, v.textWidth(name, 13.0f) * 0.5f + 5.0f);
        v.box(x - half, y - 10.0f, x + half, y + 10.0f, 5.0f, kPart, kGold);
        v.text(name, x, y, 13.0f, kText, 0.5f);
    }

    // ---- What the buttons do ----

    // The actions of a button in a layer, " / " between those that share it.
    std::string actions(const BindingList& bindings, uint32_t button, uint32_t modifier)
    {
        std::string text;
        for (int i = 0; i < Bindings::actionCount; ++i)
        {
            if (bindings[i].button == button && bindings[i].modifier == modifier)
            {
                text += text.empty() ? "" : " / ";
                text += Bindings::info(static_cast<Action>(i)).label;
            }
        }
        return text;
    }

    struct Line
    {
        std::string text;
        ImU32 color = kText;
    };

    // A button's line in the layer of `modifier` (0: the plain buttons).
    Line describe(const BindingList& bindings, uint32_t button, uint32_t modifier,
        const std::vector<uint32_t>& modifiers, bool radial)
    {
        const bool isModifier = std::find(modifiers.begin(), modifiers.end(), button) != modifiers.end();
        if (button == modifier)
        {
            return {"(held)", kLit};
        }
        if (!modifier && button == Gamepad::LT && radial)
        {
            return {"Hold: radial menu", kGold};
        }
        if (!modifier && isModifier)
        {
            return {"Hold: second layer", kGold};
        }
        std::string text = actions(bindings, button, modifier);
        if (text.empty())
        {
            return {"-", kTextDim};
        }
        return {std::move(text), kText};
    }

    // ---- The drawing of the pad ----

    struct Places
    {
        ImVec2 leftStick, rightStick, dpad, face, back, start;
    };

    Places places(Style style)
    {
        if (style == Style::PlayStation)
        {
            return {{-52, 28}, {52, 28}, {-108, -40}, {108, -40}, {-58, -68}, {58, -68}};
        }
        return {{-108, -40}, {52, 28}, {-55, 28}, {108, -40}, {-28, -40}, {28, -40}};
    }

    constexpr float kFaceSpread = 25.0f;
    constexpr float kFaceRadius = 12.5f;
    constexpr float kPadY = 14.0f;     // the pad's own center below the panel's

    ImVec2 anchor(Style style, uint32_t button)
    {
        const Places p = places(style);
        ImVec2 a;
        switch (button)
        {
        case Gamepad::LT: a = {-118, -152}; break;
        case Gamepad::RT: a = {118, -152}; break;
        case Gamepad::LB: a = {-150, -106}; break;
        case Gamepad::RB: a = {150, -106}; break;
        case Gamepad::Back: a = p.back; break;
        case Gamepad::Start: a = p.start; break;
        case Gamepad::L3: a = p.leftStick; break;
        case Gamepad::R3: a = p.rightStick; break;
        case Gamepad::Up: a = {p.dpad.x, p.dpad.y - 20}; break;
        case Gamepad::Down: a = {p.dpad.x, p.dpad.y + 20}; break;
        case Gamepad::Left: a = {p.dpad.x - 20, p.dpad.y}; break;
        case Gamepad::Right: a = {p.dpad.x + 20, p.dpad.y}; break;
        case Gamepad::Y: a = {p.face.x, p.face.y - kFaceSpread - kFaceRadius}; break;
        case Gamepad::A: a = {p.face.x, p.face.y + kFaceSpread + kFaceRadius}; break;
        case Gamepad::X: a = {p.face.x - kFaceSpread - kFaceRadius, p.face.y}; break;
        default: a = {p.face.x + kFaceSpread + kFaceRadius, p.face.y}; break;
        }
        return {a.x, a.y + kPadY};
    }

    // Our own outline of a gamepad: a body with two grips, shoulders and triggers above, and the controls.
    void drawPad(const View& view, Style style, uint32_t held)
    {
        View v = view;
        v.center = view.at(0.0f, kPadY);
        ImDrawList* list = v.list;
        const auto fill = [&](uint32_t b, ImU32 plain = kPart) { return (held & b) ? kLit : plain; };

        // Triggers and shoulders, behind the body.
        for (const float side : {-1.0f, 1.0f})
        {
            const uint32_t trigger = side < 0 ? Gamepad::LT : Gamepad::RT;
            const uint32_t shoulder = side < 0 ? Gamepad::LB : Gamepad::RB;
            v.box(side * 118 - 30, -152, side * 118 + 30, -122, 12.0f, fill(trigger), kGoldDim);
            v.text(shortName(style, trigger), side * 118, -137, 13.0f, (held & trigger) ? kInk : kText, 0.5f);
            v.box(side * 118 - 46, -118, side * 118 + 46, -88, 11.0f, fill(shoulder), kGoldDim);
            v.text(shortName(style, shoulder), side * 118, -106, 13.0f, (held & shoulder) ? kInk : kText, 0.5f);
        }

        // The body: the right half's curves, mirrored for the left.
        struct Curve
        {
            ImVec2 c1, c2, end;
        };
        constexpr ImVec2 kTop{0, -86};
        constexpr Curve kHalf[] = {
            {{40, -86}, {70, -100}, {112, -98}},        // top edge to the shoulder
            {{150, -96}, {170, -78}, {180, -48}},       // round the shoulder
            {{196, 0}, {214, 70}, {204, 108}},          // outer side of the grip
            {{196, 140}, {160, 140}, {140, 116}},       // end of the grip
            {{120, 92}, {104, 66}, {76, 62}},           // inner side
            {{50, 58}, {26, 58}, {0, 58}},              // bottom edge
        };
        const auto path = [&] {
            list->PathLineTo(v.at(kTop.x, kTop.y));
            for (const Curve& c : kHalf)
            {
                list->PathBezierCubicCurveTo(v.at(c.c1.x, c.c1.y), v.at(c.c2.x, c.c2.y), v.at(c.end.x, c.end.y), 20);
            }
            for (int i = static_cast<int>(std::size(kHalf)) - 1; i >= 0; --i)
            {
                const Curve& c = kHalf[i];
                const ImVec2 to = i ? kHalf[i - 1].end : kTop;
                list->PathBezierCubicCurveTo(v.at(-c.c2.x, c.c2.y), v.at(-c.c1.x, c.c1.y), v.at(-to.x, to.y), 20);
            }
            list->_Path.pop_back();     // the closing point is the first one again
        };
        path();
        list->PathFillConcave(kBody);
        path();
        list->PathStroke(kGold, ImDrawFlags_Closed, 2.0f * v.s);

        const Places p = places(style);
        if (style == Style::PlayStation)
        {
            v.box(-40, -80, 40, -34, 7.0f, kPart, kGoldDim);      // touch pad
        }
        for (const auto& [at, click] : {std::pair{p.leftStick, Gamepad::L3}, std::pair{p.rightStick, Gamepad::R3}})
        {
            v.circle(at.x, at.y, 27.0f, kInk, kGoldDim);
            v.circle(at.x, at.y, 18.0f, fill(click), kGold);
        }
        // D-pad: a cross, the held arm lit.
        v.box(p.dpad.x - 9, p.dpad.y - 27, p.dpad.x + 9, p.dpad.y + 27, 3.0f, kPart, kGoldDim);
        v.box(p.dpad.x - 27, p.dpad.y - 9, p.dpad.x + 27, p.dpad.y + 9, 3.0f, kPart, kGoldDim);
        list->AddRectFilled(v.at(p.dpad.x - 8, p.dpad.y - 8), v.at(p.dpad.x + 8, p.dpad.y + 8), kPart);
        for (const auto& [button, dx, dy] : {std::tuple{Gamepad::Up, 0.0f, -18.0f}, std::tuple{Gamepad::Down, 0.0f, 18.0f},
                 std::tuple{Gamepad::Left, -18.0f, 0.0f}, std::tuple{Gamepad::Right, 18.0f, 0.0f}})
        {
            if (held & button)
            {
                v.box(p.dpad.x + dx - 8, p.dpad.y + dy - 8, p.dpad.x + dx + 8, p.dpad.y + dy + 8, 2.0f, kLit, kLit);
            }
        }
        for (const auto& [button, dx, dy] : {std::tuple{Gamepad::Y, 0.0f, -1.0f}, std::tuple{Gamepad::A, 0.0f, 1.0f},
                 std::tuple{Gamepad::X, -1.0f, 0.0f}, std::tuple{Gamepad::B, 1.0f, 0.0f}})
        {
            const float x = p.face.x + dx * kFaceSpread, y = p.face.y + dy * kFaceSpread;
            v.circle(x, y, kFaceRadius, fill(button), kGold);
            faceMark(v, style, button, x, y, kFaceRadius, (held & button) ? kInk : kText);
        }
        for (const auto& [at, button] : {std::pair{p.back, Gamepad::Back}, std::pair{p.start, Gamepad::Start}})
        {
            v.box(at.x - 11, at.y - 7, at.x + 11, at.y + 7, 7.0f, fill(button), kGold);
        }
    }

    // ---- Callouts ----

    constexpr float kRowHeight = 58.0f;
    constexpr float kFirstRow = -214.0f;       // center of the top row
    constexpr float kInner = 268.0f;            // the columns' edge towards the pad
    constexpr float kOuter = 534.0f;
    constexpr float kChipWidth = 54.0f;
    constexpr float kTextSize = 15.0f;

    // `text` in at most two lines of `width`, broken at spaces.
    std::vector<std::string> wrap(const View& v, const std::string& text, float width)
    {
        std::vector<std::string> lines;
        std::string line;
        size_t at = 0;
        while (at < text.size())
        {
            const size_t space = text.find(' ', at);
            const std::string word = text.substr(at, space == std::string::npos ? space : space - at);
            at = space == std::string::npos ? text.size() : space + 1;
            const std::string longer = line.empty() ? word : line + " " + word;
            if (!line.empty() && v.textWidth(longer.c_str(), kTextSize) > width)
            {
                lines.push_back(line);
                line = word;
            }
            else
            {
                line = longer;
            }
        }
        if (!line.empty())
        {
            lines.push_back(line);
        }
        return lines;
    }

    // One callout: the chip and its lines in the left (side -1) or right column, and the line to the pad.
    void callout(const View& v, Style style, float side, int row, uint32_t button, const std::vector<Line>& content,
        const char* chipText, ImVec2 to, bool lit)
    {
        const float y = kFirstRow + row * kRowHeight;
        const float chipX = side * (kInner + kChipWidth * 0.5f + 2.0f);
        const float elbow = side * (kInner - 30.0f);
        const ImU32 color = lit ? kLit : kGoldDim;
        v.list->AddLine(v.at(side * (kInner - 2.0f), y), v.at(elbow, y), color, 1.5f * v.s);
        v.list->AddLine(v.at(elbow, y), v.at(to.x, to.y), color, 1.5f * v.s);
        v.list->AddCircleFilled(v.at(to.x, to.y), 3.0f * v.s, lit ? kLit : kGold);

        if (chipText)
        {
            v.circle(chipX, y, 15.0f, kPart, kGold);
            v.text(chipText, chipX, y, 13.0f, kText, 0.5f);
        }
        else
        {
            chip(v, style, button, chipX, y);
        }

        const float width = kOuter - kInner - kChipWidth - 8.0f;
        std::vector<Line> lines;
        for (const Line& line : content)
        {
            for (std::string& part : wrap(v, line.text, width))
            {
                lines.push_back({std::move(part), line.color});
            }
        }
        const float step = lines.size() > 2 ? 15.0f : 18.0f;
        float ty = y - step * (static_cast<float>(lines.size()) - 1.0f) * 0.5f;
        for (const Line& line : lines)
        {
            const float x = side < 0 ? -(kInner + kChipWidth + 4.0f) : kInner + kChipWidth + 4.0f;
            v.text(line.text.c_str(), x, ty, kTextSize, line.color, side < 0 ? 1.0f : 0.0f);
            ty += step;
        }
    }

    std::vector<uint32_t> modifiersOf(const BindingList& bindings)
    {
        std::vector<uint32_t> found;
        for (int bit = 0; bit < Gamepad::buttonCount; ++bit)
        {
            const uint32_t button = 1u << bit;
            if (std::any_of(bindings.begin(), bindings.end(),
                    [&](const Bindings::Binding& b) { return b.button && b.modifier == button; }))
            {
                // LT first: the layer the defaults use.
                found.insert(button == Gamepad::LT ? found.begin() : found.end(), button);
            }
        }
        return found;
    }

    bool g_standaloneRadial = false;

    bool drawStandalone()
    {
        BindingList bindings;
        for (int i = 0; i < Bindings::actionCount; ++i)
        {
            bindings[i] = Bindings::get(static_cast<Action>(i));
        }
        const bool keep = LayoutScreen::draw(bindings, g_standaloneRadial);
        if (!keep)
        {
            Overlay::setGamepadNavigation(true);
            LOG("Controller: layout overlay closed");
        }
        return keep;
    }
}

void LayoutScreen::reset()
{
    g_page = 0;
    g_first = true;
}

bool LayoutScreen::draw(const BindingList& bindings, bool radial)
{
    const Gamepad::State& pad = Gamepad::state();
    const Style style = pad.style;
    const uint32_t pressed = g_first ? 0 : Gamepad::pressed();
    g_first = false;

    for (const Bindings::Binding& b : bindings)
    {
        radial &= !(b.button == Gamepad::LT && !b.modifier);
    }
    const std::vector<uint32_t> modifiers = modifiersOf(bindings);
    const int pages = 1 + static_cast<int>(modifiers.size());
    if (pressed & (Gamepad::LB | Gamepad::RB))
    {
        g_page += (pressed & Gamepad::RB) ? 1 : pages - 1;
    }
    g_page %= pages;
    // Holding a modifier shows its layer for as long.
    int page = g_page;
    for (int i = 0; i < static_cast<int>(modifiers.size()); ++i)
    {
        if (pad.buttons & modifiers[i])
        {
            page = i + 1;
        }
    }
    const uint32_t modifier = page ? modifiers[page - 1] : 0;

    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(screen);
    ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("Controller layout##SacredBild", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();

    View v{ImGui::GetWindowDrawList(), ImVec2(std::floor(screen.x * 0.5f), std::floor(screen.y * 0.5f)),
        std::min(Overlay::scale(), screen.x / 1110.0f)};
    v.list->AddRectFilled(ImVec2(0, 0), screen, kShade);
    v.box(-548, -352, 548, 352, 8.0f, kPanel, kGoldDim);
    v.text("Controller layout", 0, -326, 26.0f, kGold, 0.5f);

    // The layers as tabs.
    std::vector<std::string> names{"Buttons"};
    for (uint32_t m : modifiers)
    {
        names.push_back(std::string("Holding ") + shortName(style, m));
    }
    float total = 0.0f;
    for (const std::string& name : names)
    {
        total += v.textWidth(name.c_str(), 16.0f) + 28.0f;
    }
    float x = -total * 0.5f;
    if (pages > 1)
    {
        chip(v, style, Gamepad::LB, x - 28.0f, -286);
        chip(v, style, Gamepad::RB, -x + 28.0f, -286);
    }
    for (int i = 0; i < pages; ++i)
    {
        const float width = v.textWidth(names[i].c_str(), 16.0f) + 28.0f;
        v.box(x + 2, -300, x + width - 2, -272, 3.0f, i == page ? kPart : kPanel, i == page ? kGold : kGoldDim);
        v.text(names[i].c_str(), x + width * 0.5f, -286, 16.0f, i == page ? kText : kTextDim, 0.5f);
        ImGui::SetCursorScreenPos(v.at(x + 2, -300));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("layer", ImVec2((width - 4) * v.s, 28 * v.s)))
        {
            g_page = i;
        }
        ImGui::PopID();
        x += width;
    }

    drawPad(v, style, pad.buttons);

    const bool ps = style == Style::PlayStation;
    const uint32_t left[] = {Gamepad::LT, Gamepad::LB, ps ? Gamepad::Back : Gamepad::L3,
        ps ? Gamepad::Up : Gamepad::Back, ps ? Gamepad::Left : Gamepad::Up, ps ? Gamepad::Right : Gamepad::Left,
        ps ? Gamepad::Down : Gamepad::Right, ps ? Gamepad::L3 : Gamepad::Down};
    const uint32_t right[] = {Gamepad::RT, Gamepad::RB, Gamepad::Start, Gamepad::Y, Gamepad::B, Gamepad::X, Gamepad::A,
        Gamepad::R3};
    for (const float side : {-1.0f, 1.0f})
    {
        const uint32_t* column = side < 0 ? left : right;
        for (int row = 0; row < 8; ++row)
        {
            const uint32_t button = column[row];
            std::vector<Line> content;
            const char* chipText = nullptr;
            if (button == Gamepad::L3 || button == Gamepad::R3)
            {
                // The stick's row: moving it, and its click.
                const bool l = button == Gamepad::L3;
                chipText = l ? "LS" : "RS";
                content.push_back({modifier ? (l ? "Move: walk" : "Move: aim")
                                            : (l ? "Move: walk" : "Move: aim, switch target")});
                Line click = describe(bindings, button, modifier, modifiers, radial);
                click.text = "Click: " + click.text;
                content.push_back(std::move(click));
            }
            else
            {
                content.push_back(describe(bindings, button, modifier, modifiers, radial));
            }
            callout(v, style, side, row, button, content, chipText, anchor(style, button), (pad.buttons & button) != 0);
        }
    }

    const std::string wheel = radial
        ? std::string("Radial menu: hold ") + shortName(style, Gamepad::LT) + ", pick with a stick, let go. " +
            shortName(style, Gamepad::LB) + " / " + shortName(style, Gamepad::RB) + " turn its pages."
        : std::string("The radial menu is off.");
    const std::string menus = std::string("In menus: left stick moves the cursor, D-pad jumps between buttons, ") +
        (style == Style::PlayStation ? std::string("Cross / Square click, Circle goes back.")
                                     : std::string(shortName(style, Gamepad::A)) + " / " + shortName(style, Gamepad::X) +
                                         " click, " + shortName(style, Gamepad::B) + " goes back.");
    v.text(wheel.c_str(), 0, 252, 14.0f, kTextDim, 0.5f);
    v.text(menus.c_str(), 0, 274, 14.0f, kTextDim, 0.5f);

    const char* hint = "close";
    const float hintWidth = 34.0f + v.textWidth(hint, 17.0f);
    chip(v, style, Gamepad::B, -hintWidth * 0.5f + 12.0f, 318);
    v.text(hint, -hintWidth * 0.5f + 34.0f, 318, 17.0f, kText);
    ImGui::SetCursorScreenPos(v.at(-hintWidth * 0.5f - 10.0f, 300));
    bool close = ImGui::InvisibleButton("close", ImVec2((hintWidth + 20.0f) * v.s, 36 * v.s));
    ImGui::End();

    close |= (pressed & (Gamepad::B | Gamepad::Start)) != 0 || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    return !close;
}

void LayoutScreen::open()
{
    if (!Overlay::available() || Overlay::isOpen())
    {
        return;
    }
    reset();
    g_standaloneRadial = Config::controller.radial;
    Overlay::open(&drawStandalone);
    Overlay::setGamepadNavigation(false);
    LOG("Controller: layout overlay opened");
}
