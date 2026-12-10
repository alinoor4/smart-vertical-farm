// The app's look: colours, fonts and the small widgets the tabs are built from (cards, tiles, chips, meters, bar lists, a column
// chart, the pill navigation). The data colours follow the dataviz rules: one accent hue for the thing that matters, grey for the
// rest, values printed beside the marks, status colours always with a word.
#include "ui.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <unordered_map>
#include <vector>

#include "implot.h"

namespace {

constexpr ImU32 hex(unsigned rgb, int alpha = 255) { return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, alpha); }
ImVec4 vec(ImU32 colour) { return ImGui::ColorConvertU32ToFloat4(colour); }
ImU32 withAlpha(ImU32 colour, int alpha) { return (colour & ~IM_COL32_A_MASK) | (ImU32(alpha) << IM_COL32_A_SHIFT); }

Theme current;
ImFont* bold = nullptr;

}  // namespace

const Theme& theme() { return current; }

void applyTheme(bool light, float scale) {
    Theme& t = current;
    t.light = light;
    if (light) {
        t.page = hex(0xF3F6F7); t.card = hex(0xFFFFFF); t.border = hex(0xE1E8EB); t.raised = hex(0xF6F9FA); t.track = hex(0xEEF3F5);
        t.text = hex(0x13212A); t.text2 = hex(0x5D6E76); t.accent = hex(0x1C8FCB); t.grey = hex(0x9AABB3); t.goodText = hex(0x006C10);
    } else {
        t.page = hex(0x0B1418); t.card = hex(0x15232A); t.border = hex(0x22343C); t.raised = hex(0x1B2B33); t.track = hex(0x1D2C34);
        t.text = hex(0xE6EEF1); t.text2 = hex(0x8EA3AC); t.accent = hex(0x2FA6DD); t.grey = hex(0x5E7884); t.goodText = hex(0x53C556);
    }
    t.good = hex(0x0AAC23); t.warning = hex(0xFBB315); t.serious = hex(0xF18A59); t.critical = hex(0xDC3C3D);

    ImGuiStyle& style = ImGui::GetStyle();
    if (light) ImGui::StyleColorsLight(); else ImGui::StyleColorsDark();
    ImVec4* c = style.Colors;
    const ImU32 hover = light ? hex(0xE8F1F6) : hex(0x223640), active = light ? hex(0xD6E8F2) : hex(0x29414D);
    c[ImGuiCol_Text] = vec(t.text);
    c[ImGuiCol_TextDisabled] = vec(t.text2);
    c[ImGuiCol_WindowBg] = vec(t.page);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = vec(t.card);
    c[ImGuiCol_Border] = vec(t.border);
    c[ImGuiCol_FrameBg] = vec(t.raised);
    c[ImGuiCol_FrameBgHovered] = vec(hover);
    c[ImGuiCol_FrameBgActive] = vec(active);
    c[ImGuiCol_Button] = vec(t.raised);
    c[ImGuiCol_ButtonHovered] = vec(hover);
    c[ImGuiCol_ButtonActive] = vec(active);
    c[ImGuiCol_Header] = vec(t.raised);
    c[ImGuiCol_HeaderHovered] = vec(hover);
    c[ImGuiCol_HeaderActive] = vec(active);
    c[ImGuiCol_CheckMark] = vec(t.accent);
    c[ImGuiCol_SliderGrab] = vec(t.accent);
    c[ImGuiCol_SliderGrabActive] = vec(t.accent);
    c[ImGuiCol_PlotHistogram] = vec(t.accent);
    c[ImGuiCol_Separator] = vec(t.border);
    c[ImGuiCol_TableHeaderBg] = vec(t.raised);
    c[ImGuiCol_TableBorderStrong] = vec(t.border);
    c[ImGuiCol_TableBorderLight] = vec(t.border);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = vec(withAlpha(t.raised, 160));
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TitleBgActive] = vec(t.card);

    style.WindowPadding = ImVec2(16, 14);
    style.ChildRounding = 14;
    style.FrameRounding = 9;
    style.PopupRounding = 12;
    style.WindowRounding = 12;   // every popup and modal; drawApp keeps the full-screen window square
    style.GrabRounding = 9;
    style.TabRounding = 16;
    style.ScrollbarRounding = 9;
    style.WindowBorderSize = 0;
    style.ChildBorderSize = 1;
    style.FrameBorderSize = 1;
    style.FramePadding = ImVec2(12, 7);
    style.ItemSpacing = ImVec2(10, 8);
    style.CellPadding = ImVec2(10, 6);
    style.ScaleAllSizes(scale);

    // The expert charts: no plot background, a hairline grid, and the dataviz categorical colours in their fixed order.
    if (light) ImPlot::StyleColorsLight(); else ImPlot::StyleColorsDark();
    ImPlotStyle& plot = ImPlot::GetStyle();
    plot.Colors[ImPlotCol_PlotBg] = ImVec4(0, 0, 0, 0);
    plot.Colors[ImPlotCol_FrameBg] = ImVec4(0, 0, 0, 0);
    plot.Colors[ImPlotCol_PlotBorder] = vec(t.border);
    plot.Colors[ImPlotCol_LegendBg] = vec(t.card);
    plot.Colors[ImPlotCol_LegendBorder] = vec(t.border);
    plot.Colors[ImPlotCol_AxisGrid] = vec(withAlpha(t.text2, 50));
    const ImU32 lightSlots[8] = {hex(0x257DE0), hex(0xF47230), hex(0x00B894), hex(0xF2A600), hex(0xEE7FAC), hex(0x008A17), hex(0x6A4CE2), hex(0xEC4647)};
    const ImU32 darkSlots[8] = {hex(0x338CED), hex(0xE76624), hex(0x00A888), hex(0xD28E05), hex(0xE24D8B), hex(0x0AAC23), hex(0x9887EF), hex(0xEB6263)};
    const char* mapName = light ? "farm light" : "farm dark";
    ImPlotColormap map = ImPlot::GetColormapIndex(mapName);
    if (map < 0) map = ImPlot::AddColormap(mapName, light ? lightSlots : darkSlots, 8);
    plot.Colormap = map;
}

void loadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    const char* regular = "C:\\Windows\\Fonts\\segoeui.ttf";
    const char* semibold = "C:\\Windows\\Fonts\\seguisb.ttf";
    std::error_code ec;
    if (std::filesystem::exists(regular, ec) && io.Fonts->AddFontFromFileTTF(regular)) ImGui::GetStyle().FontSizeBase = 17.0f;
    if (std::filesystem::exists(semibold, ec)) bold = io.Fonts->AddFontFromFileTTF(semibold);
}

void pushBold(float size) { ImGui::PushFont(bold, size); }
void popBold() { ImGui::PopFont(); }

// ---- widgets ----------------------------------------------------------------------------------------------------------

// One gap between the sections of a tab: a card or a heading on a new line, below something, gets it on top of the item spacing.
// Beside another card (SameLine puts the cursor level with the last item) or at the top of the page it gets none.
static void sectionGap() {
    const bool top = ImGui::GetCursorPos().y <= ImGui::GetCursorStartPos().y + 0.5f;
    const bool newLine = ImGui::GetCursorScreenPos().y > ImGui::GetItemRectMin().y + 0.5f;
    if (!top && newLine) ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
}

void sectionTitle(const char* text) {
    sectionGap();
    ImGui::SeparatorText(text);
}

// Cards side by side on one row are drawn as tall as the tallest of them. A card's height is only known once it is drawn, so each
// frame measures every card's content and the next frame sizes the row by it; a card alone on its row keeps sizing itself.
namespace {
struct CardRow { float height = 0; int cards = 0; };
std::unordered_map<ImGuiID, CardRow> lastRows, rows;   // the row heights measured last frame, and this frame's so far
int rowsFrame = -1;
struct OpenCard { ImGuiID row; bool visible; };
std::vector<OpenCard> openCards;                        // cards inside cards nest
}  // namespace

bool beginCard(const char* id, float width, const char* title, const char* subtitle) {
    sectionGap();
    if (rowsFrame != ImGui::GetFrameCount()) {
        rowsFrame = ImGui::GetFrameCount();
        lastRows.swap(rows);
        rows.clear();
    }
    ImGui::PushID(int(std::lround(ImGui::GetCursorPosY())));   // window-local, so scrolling keeps the key
    const ImGuiID row = ImGui::GetID("##cardrow");
    ImGui::PopID();
    ++rows[row].cards;
    const auto last = lastRows.find(row);
    const float height = last != lastRows.end() && last->second.cards > 1 ? last->second.height : 0;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme().card);
    ImGui::PushStyleColor(ImGuiCol_Border, theme().border);
    const bool open = ImGui::BeginChild(id, ImVec2(width, height),
                                        ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding | (height > 0 ? 0 : ImGuiChildFlags_AutoResizeY),
                                        ImGuiWindowFlags_NoScrollbar);
    openCards.push_back({row, open});
    ImGui::PopStyleColor(2);
    if (title) {
        pushBold(ImGui::GetStyle().FontSizeBase * 1.12f);
        ImGui::TextUnformatted(title);
        popBold();
    }
    if (subtitle) dimWrapped(subtitle);
    if (title || subtitle) ImGui::Spacing();
    return open;
}

void endCard() {
    const OpenCard card = openCards.back();
    openCards.pop_back();
    CardRow& row = rows[card.row];
    if (card.visible) {   // the content's own height, whatever height the card was given
        const ImGuiStyle& style = ImGui::GetStyle();
        row.height = std::max(row.height, ImGui::GetCursorPosY() - style.ItemSpacing.y + style.WindowPadding.y);
    } else if (const auto last = lastRows.find(card.row); last != lastRows.end()) {   // clipped: nothing was laid out, keep last frame's
        row.height = std::max(row.height, last->second.height);
    }
    ImGui::EndChild();
}

void chip(const std::string& text, ImU32 dot, ImU32 fill) {
    const Theme& t = theme();
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    const float h = ImGui::GetTextLineHeight() + 6, padX = 10, dotW = dot ? h * 0.32f * 2 + 6 : 0;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + size.x + 2 * padX + dotW, at.y + h), fill ? fill : t.raised, h / 2);
    dl->AddRect(at, ImVec2(at.x + size.x + 2 * padX + dotW, at.y + h), t.border, h / 2);
    if (dot) dl->AddCircleFilled(ImVec2(at.x + padX + h * 0.32f, at.y + h / 2), h * 0.22f, dot);
    dl->AddText(ImVec2(at.x + padX + dotW, at.y + 3), t.text, text.c_str());
    ImGui::Dummy(ImVec2(size.x + 2 * padX + dotW, h));
}

void meter(float fraction, float width, ImU32 colour, float height) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float y = at.y + (ImGui::GetTextLineHeight() - height) / 2;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(at.x, y), ImVec2(at.x + width, y + height), theme().track, height / 2);
    const float filled = width * std::clamp(fraction, 0.0f, 1.0f);
    if (filled > 0.5f) dl->AddRectFilled(ImVec2(at.x, y), ImVec2(at.x + std::max(filled, height), y + height), colour ? colour : theme().accent, height / 2);
    ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeight()));
}

void statTile(const char* id, float width, const char* label, const std::string& value, const std::string& detail, int delta, const std::string& deltaText) {
    const Theme& t = theme();
    beginCard(id, width);
    ImGui::TextDisabled("%s", label);
    pushBold(ImGui::GetStyle().FontSizeBase * 1.6f);
    ImGui::TextUnformatted(value.c_str());
    popBold();
    if (!deltaText.empty()) {
        const ImU32 colour = delta > 0 ? t.good : delta < 0 ? t.critical : t.grey;
        chip(deltaText, colour);
    }
    if (!detail.empty()) dimWrapped(detail);
    endCard();
}

void barList(const char* id, const std::vector<BarItem>& items, float labelWidth) {
    const Theme& t = theme();
    double top = 0;
    for (const BarItem& item : items) top = std::max(top, item.amount);
    ImGui::PushID(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float line = ImGui::GetTextLineHeight();
    const float barH = std::min(24.0f, line * 1.3f);
    for (size_t i = 0; i < items.size(); ++i) {
        const BarItem& item = items[i];
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float full = ImGui::GetContentRegionAvail().x;
        const float rowHeight = item.sub.empty() ? barH : std::max(barH, 2 * line + 2);
        // the name (and its grey line) on the left
        dl->AddText(ImVec2(at.x, at.y), t.text, item.label.c_str());
        if (!item.sub.empty()) dl->AddText(ImVec2(at.x, at.y + line + 1), t.text2, item.sub.c_str());
        // the bar: square at the baseline, rounded at the value end, value printed at the tip
        const float valueW = ImGui::CalcTextSize(item.value.c_str()).x + 12;
        const float x0 = at.x + labelWidth, room = std::max(full - labelWidth - valueW, 20.0f);
        const float len = top > 0 ? float(item.amount / top) * room : 0;
        const float y0 = at.y + (rowHeight - barH) / 2;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + room, y0 + barH), t.track, 4, ImDrawFlags_RoundCornersRight);
        if (len > 0.5f) dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + std::max(len, 4.0f), y0 + barH), item.emphasis ? t.accent : t.grey, 4, ImDrawFlags_RoundCornersRight);
        dl->AddText(ImVec2(x0 + std::max(len, 4.0f) + 6, y0 + (barH - line) / 2), t.text, item.value.c_str());
        ImGui::PushID(int(i));
        ImGui::InvisibleButton("row", ImVec2(std::max(full, 1.0f), rowHeight));
        if (!item.tooltip.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", item.tooltip.c_str());
        ImGui::PopID();
        ImGui::Dummy(ImVec2(1, 2));   // the 2 px gap between bars
    }
    ImGui::PopID();
}

void columnChart(const char* id, const std::vector<double>& values, int firstFuture, const std::vector<std::string>& xLabels, double refValue,
                 const std::string& refLabel, float height, const char* unit) {
    const Theme& t = theme();
    const int n = int(values.size());
    if (n == 0) return;
    double top = refValue;
    for (double v : values) top = std::max(top, v);
    if (top <= 0) top = 1;
    // a round top for the axis: 1, 2 or 5 times a power of ten
    const double rough = top / 4, power = std::pow(10.0, std::floor(std::log10(rough)));
    const double step = rough / power <= 1 ? power : rough / power <= 2 ? 2 * power : rough / power <= 5 ? 5 * power : 10 * power;
    top = step * std::ceil(top / step);

    ImGui::PushID(id);
    const float line = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float axisW = ImGui::CalcTextSize(format("%.0f", top).c_str()).x + 10, plotH = height - line - 8;
    const float left = at.x + axisW, right = at.x + width, bottom = at.y + plotH;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (double v = 0; v <= top + step / 2; v += step) {   // a hairline grid with its labels
        const float y = bottom - float(v / top) * plotH;
        dl->AddLine(ImVec2(left, y), ImVec2(right, y), withAlpha(t.text2, 40));
        const std::string label = format("%.0f", v);
        dl->AddText(ImVec2(left - 6 - ImGui::CalcTextSize(label.c_str()).x, y - line / 2), t.text2, label.c_str());
    }
    const float slot = (right - left) / float(n), barW = std::min(24.0f, slot * 0.62f);
    float widest = 0;
    for (const std::string& label : xLabels) widest = std::max(widest, ImGui::CalcTextSize(label.c_str()).x);
    const int every = std::max(1, int(std::ceil((widest + 8) / slot)));   // labels at a step that keeps them apart, counted from the first future column
    int hovered = -1;
    for (int i = 0; i < n; ++i) {
        const float cx = left + slot * (float(i) + 0.5f);
        const float h = float(values[size_t(i)] / top) * plotH;
        dl->AddRectFilled(ImVec2(cx - barW / 2, bottom - plotH), ImVec2(cx + barW / 2, bottom), t.track, 4, ImDrawFlags_RoundCornersTop);
        if (h > 0.5f) dl->AddRectFilled(ImVec2(cx - barW / 2, bottom - std::max(h, 4.0f)), ImVec2(cx + barW / 2, bottom), i >= firstFuture ? t.accent : t.grey, 4,
                                        ImDrawFlags_RoundCornersTop);
        if (i < int(xLabels.size()) && ((i - firstFuture) % every + every) % every == 0) {
            const ImVec2 size = ImGui::CalcTextSize(xLabels[size_t(i)].c_str());
            dl->AddText(ImVec2(cx - size.x / 2, bottom + 4), t.text2, xLabels[size_t(i)].c_str());
        }
        if (ImGui::IsMouseHoveringRect(ImVec2(cx - slot / 2, bottom - plotH), ImVec2(cx + slot / 2, bottom))) hovered = i;
    }
    if (firstFuture > 0 && firstFuture < n) {   // where the past ends
        const float x = left + slot * float(firstFuture);
        dl->AddLine(ImVec2(x, bottom - plotH), ImVec2(x, bottom), t.text2, 1);
    }
    if (refValue > 0) {   // a dashed line, labelled at its right end
        const float y = bottom - float(refValue / top) * plotH;
        for (float x = left; x < right; x += 10) dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + 6, right), y), t.serious, 2);
        const ImVec2 size = ImGui::CalcTextSize(refLabel.c_str());
        dl->AddRectFilled(ImVec2(right - size.x - 10, y - line - 4), ImVec2(right, y - 2), withAlpha(t.card, 230), 4);
        dl->AddText(ImVec2(right - size.x - 5, y - line - 3), t.text, refLabel.c_str());
    }
    ImGui::InvisibleButton("chart", ImVec2(width, height));
    if (hovered >= 0 && ImGui::IsItemHovered())
        ImGui::SetTooltip("Week %s\n%.1f %s", hovered < int(xLabels.size()) ? xLabels[size_t(hovered)].c_str() : "", values[size_t(hovered)], unit);
    ImGui::PopID();
}

int pillNav(const char* const* names, int count, int selected) {
    const Theme& t = theme();
    int clicked = -1;
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 999.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14, 6));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 6));
    for (int i = 0; i < count; ++i) {
        const bool on = i == selected;
        ImGui::PushStyleColor(ImGuiCol_Button, on ? t.accent : t.card);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? t.accent : t.raised);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? IM_COL32_WHITE : t.text);
        if (i > 0) {
            const float w = ImGui::CalcTextSize(names[i]).x + 28;
            if (ImGui::GetItemRectMax().x + 6 + w < ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) ImGui::SameLine();
        }
        if (ImGui::Button(names[i])) clicked = i;
        ImGui::PopStyleColor(3);
    }
    ImGui::PopStyleVar(3);
    return clicked;
}

bool toggle(const char* label, bool* value) {
    const Theme& t = theme();
    const float h = ImGui::GetTextLineHeight(), w = h * 1.8f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    const bool pressed = ImGui::InvisibleButton("switch", ImVec2(w + 8 + ImGui::CalcTextSize(label).x, h));
    ImGui::PopID();
    if (pressed) *value = !*value;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + w, at.y + h), *value ? t.accent : t.track, h / 2);
    dl->AddRect(at, ImVec2(at.x + w, at.y + h), t.border, h / 2);
    const float knob = *value ? at.x + w - h / 2 : at.x + h / 2;
    dl->AddCircleFilled(ImVec2(knob, at.y + h / 2), h / 2 - 3, IM_COL32_WHITE);
    dl->AddText(ImVec2(at.x + w + 8, at.y), t.text, label);
    return pressed;
}

float chartHeight(const AppState& s, float figureHeight) {
    if (!s.showSidebar) return figureHeight;   // the report's figures keep their sizes
    return std::max(figureHeight, 0.55f * ImGui::GetMainViewport()->Size.y);
}
