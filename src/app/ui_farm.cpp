// My farm: the plan as a farmer would walk through it. The floor with its racks, a card per rack (crops, seeds, water, food,
// electricity), the front of one rack with its plants growing week by week, and the money made so far. Everything comes from the
// plan's result: tray k of a crop, in layout order, is the crop's calendar slot k (both count the crop's trays).
#include "ui.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "implot.h"

std::vector<FarmWeek> farmWeeks(const Scenario& sc, const PlanResult& r) {
    int longestCycle = 1;
    for (const Crop& c : sc.crops) longestCycle = std::max(longestCycle, c.cycleWeeks);
    const int weeks = sc.horizonWeeks + longestCycle;
    std::vector<FarmWeek> out(static_cast<size_t>(weeks));
    auto at = [&](int week) -> FarmWeek& { return out[size_t(std::clamp(week, 0, weeks - 1))]; };
    for (const CropSchedule& cs : r.schedules) {
        const Crop& c = sc.crops[size_t(cs.cropId)];
        for (size_t i = 0; i < cs.lots.size(); ++i) {
            const Lot& lot = cs.lots[i];
            if (cs.scheduled[i]) at(lot.dueWeek).income += lot.value;
            else if (lot.hard) at(lot.dueWeek).penalty += lot.penalty;
        }
        const double cost = trayWeekCost(c, sc.unitCost);
        for (const Batch& b : cs.batches) {
            for (int w = b.start; w < b.end; ++w) at(w).cost += cost;
            at(b.start).seedsSown += c.seedsPerTray;
            at(b.end).harvestKg += cs.lots[size_t(b.lotId)].kg;
        }
    }
    return out;
}

namespace {

struct Rack {
    int id = 0, widest = 0, deepest = 0, trays = 0;
    std::vector<int> shelves;                    // top level first
    long long area = 0, filled = 0;
};

// The batch growing on a crop's slot in a week, or nullptr.
const Batch* batchAt(const CropSchedule& cs, int slot, int week) {
    for (const Batch& b : cs.batches)
        if (b.slot == slot && b.start <= week && week < b.end) return &b;
    return nullptr;
}

// Plants in a tray: a row of stems with two leaves, as tall as the batch has grown; an empty tray is just its soil.
void drawTray(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 colour, float growth, bool ready) {
    const Theme& t = theme();
    const float soil = 7.0f;
    dl->AddRectFilled(ImVec2(a.x, b.y - soil), b, t.light ? IM_COL32(150, 112, 82, 255) : IM_COL32(112, 82, 60, 255), 3, ImDrawFlags_RoundCornersBottom);
    dl->AddRect(ImVec2(a.x, b.y - soil - 3), b, t.border, 3, 0, 1.0f);
    if (growth <= 0) return;
    const float width = b.x - a.x, room = b.y - soil - a.y - 4;
    const int plants = std::max(1, int(width / 13.0f));
    for (int i = 0; i < plants; ++i) {
        const float x = a.x + (float(i) + 0.5f) * width / float(plants);
        const float top = b.y - soil - std::max(3.0f, room * growth);
        dl->AddLine(ImVec2(x, b.y - soil), ImVec2(x, top), darker(colour, 0.7f), 1.5f);
        const float leaf = 2.0f + 4.5f * growth;
        dl->AddEllipseFilled(ImVec2(x - leaf * 0.7f, top + leaf * 0.4f), ImVec2(leaf, leaf * 0.5f), colour, 0.5f);
        dl->AddEllipseFilled(ImVec2(x + leaf * 0.7f, top + leaf * 0.4f), ImVec2(leaf, leaf * 0.5f), colour, -0.5f);
        if (ready) dl->AddCircleFilled(ImVec2(x, top - 1), leaf * 0.45f, t.good);
    }
}

}  // namespace

void drawFarm(AppState& s) {
    if (needResult(s)) return;
    const PlanResult& r = s.result;
    const Scenario& sc = s.planned;
    const Theme& t = theme();
    const float line = ImGui::GetTextLineHeight();
    const ImGuiStyle& style = ImGui::GetStyle();

    const std::vector<FarmWeek> weekly = farmWeeks(sc, r);
    const int weeks = int(weekly.size());
    s.farmWeek = std::clamp(s.farmWeek, 0, weeks - 1);
    if (s.farmPlaying && ImGui::GetTime() >= s.farmNextStep) {   // playback: a week every 0.8 s, stopping at the end
        if (s.farmWeek < weeks - 1) ++s.farmWeek;
        else s.farmPlaying = false;
        s.farmNextStep = ImGui::GetTime() + 0.8;
    }
    const int week = s.farmWeek;

    // The racks, from the shelves; the trays of each crop numbered in layout order, which is their calendar slot.
    std::map<int, Rack> racks;
    for (const Shelf& sh : sc.shelves) {
        Rack& rack = racks[sh.rack];
        rack.id = sh.rack;
        rack.widest = std::max(rack.widest, sh.width);
        rack.deepest = std::max(rack.deepest, sh.depth);
        rack.shelves.push_back(sh.id);
        rack.area += static_cast<long long>(sh.width) * sh.depth;
    }
    for (auto& [id, rack] : racks)
        std::sort(rack.shelves.begin(), rack.shelves.end(), [&](int a, int b) { return sc.shelves[size_t(a)].level > sc.shelves[size_t(b)].level; });
    std::vector<int> slotOf(r.layout.placements.size(), 0), traysOfCrop(sc.crops.size(), 0);
    std::vector<std::map<int, int>> cropsOnRack(racks.empty() ? 0 : size_t(racks.rbegin()->first + 1));
    for (size_t i = 0; i < r.layout.placements.size(); ++i) {
        const Placement& p = r.layout.placements[i];
        slotOf[i] = traysOfCrop[size_t(p.cropId)]++;
        Rack& rack = racks[sc.shelves[size_t(p.shelfId)].rack];
        ++rack.trays;
        rack.filled += static_cast<long long>(p.w) * p.d;
        ++cropsOnRack[size_t(rack.id)][p.cropId];
    }
    if (!racks.count(s.farmRack)) s.farmRack = racks.empty() ? 0 : racks.begin()->first;

    // ---- the week: controls and the numbers of the week ----
    double profitSoFar = 0;
    long long seedsSoFar = 0;
    for (int w = 0; w <= week; ++w) {
        profitSoFar += weekly[size_t(w)].income - weekly[size_t(w)].cost - weekly[size_t(w)].penalty;
        seedsSoFar += weekly[size_t(w)].seedsSown;
    }
    const FarmWeek& now = weekly[size_t(week)];
    beginCard("week", 0);
    pushBold(style.FontSizeBase * 1.3f);
    ImGui::Text("Week %d", week);
    popBold();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("of 0 to %d  (planting runs to week %d; the last harvests come after)", weeks - 1, sc.horizonWeeks - 1);
    if (ImGui::Button(s.farmPlaying ? "Pause" : "Play", ImVec2(80.0f * s.scale, 0))) {
        if (!s.farmPlaying && week >= weeks - 1) s.farmWeek = 0;   // play again from the start
        s.farmPlaying = !s.farmPlaying;
        s.farmNextStep = ImGui::GetTime() + 0.8;
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("back", ImGuiDir_Left) && s.farmWeek > 0) --s.farmWeek;
    ImGui::SameLine();
    if (ImGui::ArrowButton("on", ImGuiDir_Right) && s.farmWeek < weeks - 1) ++s.farmWeek;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::SliderInt("##week", &s.farmWeek, 0, weeks - 1, "jump to week %d")) s.farmPlaying = false;
    endCard();

    {
        const int tiles = 6;
        const float w = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * (tiles - 1)) / tiles;
        statTile("in", w, "Money in this week", thousands(now.income, 0), "PKR from the harvests delivered");
        ImGui::SameLine();
        statTile("cost", w, "Running costs this week", thousands(now.cost, 0), "PKR: trays, work, water, food, power");
        ImGui::SameLine();
        statTile("pen", w, "Penalties this week", thousands(now.penalty, 0), now.penalty > 0 ? "PKR for a missed contract" : "no contract missed");
        ImGui::SameLine();
        statTile("sofar", w, "Profit so far", thousands(profitSoFar, 0), format("PKR from week 0 to week %d", week), profitSoFar >= 0 ? 1 : -1,
                 profitSoFar >= 0 ? "in profit" : "still paying back");
        ImGui::SameLine();
        statTile("seeds", w, "Seeds sown so far", thousands(double(seedsSoFar), 0), format("%s this week", thousands(double(now.seedsSown), 0).c_str()));
        ImGui::SameLine();
        statTile("kg", w, "Harvest this week", format("%.1f kg", now.harvestKg), "picked and packed");
    }

    // ---- the floor from above, and the front of the selected rack ----
    const float leftW = std::floor((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) * 0.42f);
    beginCard("floor", leftW, "Your farm from above", "Click a rack to look at it from the front.");
    {
        const float walk = 100;   // cm of walkway around and between racks
        float floorW = walk, floorD = 0;
        long long footprint = 0, growing = 0;
        for (const auto& [id, rack] : racks) {
            floorW += float(rack.widest) + walk;
            floorD = std::max(floorD, float(rack.deepest));
            footprint += static_cast<long long>(rack.widest) * rack.deepest;
            growing += rack.area;
        }
        const float deepest = floorD;
        floorD += 2 * walk;
        const float avail = ImGui::GetContentRegionAvail().x;
        const float k = std::min(avail / floorW, 220.0f * s.scale / floorD);
        const ImVec2 o = ImGui::GetCursorScreenPos();
        // The names of all racks on one line under the deepest rack; the floor grows if the walkway is too narrow to hold them.
        const float labelY = o.y + (walk + deepest) * k + 4, floorH = std::max(floorD * k, labelY + 2 * line + 6 - o.y);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(o, ImVec2(o.x + floorW * k, o.y + floorH), t.raised, 8);
        dl->AddRect(o, ImVec2(o.x + floorW * k, o.y + floorH), t.border, 8);
        float x = o.x + walk * k;
        for (const auto& [id, rack] : racks) {
            // front edges on one line, so the crop strips and the names line up; a shallower rack has more walkway behind it
            const ImVec2 a(x, o.y + (walk + deepest - float(rack.deepest)) * k), b(x + float(rack.widest) * k, o.y + (walk + deepest) * k);
            const bool on = id == s.farmRack;
            dl->AddRectFilled(a, b, t.card, 4);
            // a strip of the crops on the rack, in proportion to their trays
            float sx = a.x + 3;
            const float stripW = b.x - a.x - 6;
            for (const auto& [crop, n] : cropsOnRack[size_t(id)]) {
                const float wpx = rack.trays > 0 ? stripW * float(n) / float(rack.trays) : 0;
                dl->AddRectFilled(ImVec2(sx, b.y - 9), ImVec2(sx + wpx, b.y - 3), cropColour(crop));
                sx += wpx;
            }
            dl->AddRect(a, b, on ? t.accent : t.border, 4, 0, on ? 2.5f : 1.0f);
            // the name and size in the walkway below the rack
            const std::string name = format("Rack %d", id + 1), sub = format("%d trays", rack.trays);
            const float room = float(rack.widest) * k + walk * k - 6;
            dl->AddText(ImVec2(a.x, labelY), on ? t.accent : t.text, name.c_str());
            if (ImGui::CalcTextSize(sub.c_str()).x < room) dl->AddText(ImVec2(a.x, labelY + line), t.text2, sub.c_str());
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(id);
            if (ImGui::InvisibleButton("rack", ImVec2(std::max(b.x - a.x, 1.0f), std::max(b.y - a.y, 1.0f)))) s.farmRack = id;
            ImGui::SetItemTooltip("Rack %d: %zu levels, %d trays, %.0f%% of its shelf space used", id + 1, rack.shelves.size(), rack.trays,
                                  rack.area > 0 ? 100.0 * double(rack.filled) / double(rack.area) : 0.0);
            ImGui::PopID();
            x = b.x + walk * k;
        }
        ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + floorH + 8));
        ImGui::TextDisabled("Drawn to scale with 1 m walkways, for illustration.");
        const float tileW = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * 2) / 3;
        statTile("floorm2", tileW, "Floor", format("%.0f m\xC2\xB2", floorW * floorD / 10000.0), "with the walkways");
        ImGui::SameLine();
        statTile("growm2", tileW, "Growing space", format("%.1f m\xC2\xB2", double(growing) / 10000.0), format("on %zu shelves", sc.shelves.size()));
        ImGui::SameLine();
        statTile("stack", tileW, "Stacking gives", format("\xC3\x97%.1f", footprint > 0 ? double(growing) / double(footprint) : 0.0), "the space the racks stand on");
    }
    endCard();
    ImGui::SameLine();

    beginCard("front", 0, format("Rack %d from the front, week %d", s.farmRack + 1, week).c_str(),
              "Each tray is drawn as wide as its share of the shelf. Plants grow from planting to harvest; a green dot means ready to pick.");
    {
        const Rack& rack = racks[s.farmRack];
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float avail = ImGui::GetContentRegionAvail().x;
        const float levelH = 58.0f * s.scale;
        const Placement* hovered = nullptr;
        int hoveredIndex = -1;
        for (int id : rack.shelves) {
            const Shelf& sh = sc.shelves[size_t(id)];
            const ImVec2 o = ImGui::GetCursorScreenPos();
            const float labelW = 70.0f * s.scale;
            const float shelfW = (avail - labelW) * float(sh.width) / float(rack.widest);
            dl->AddText(ImVec2(o.x, o.y + levelH / 2 - line), t.text, sh.name.c_str());
            dl->AddText(ImVec2(o.x, o.y + levelH / 2), t.text2, format("level %d", sh.level).c_str());
            const float x0 = o.x + labelW, base = o.y + levelH;
            dl->AddRectFilled(ImVec2(x0, base), ImVec2(x0 + shelfW, base + 4), t.grey, 2);   // the shelf board
            dl->AddLine(ImVec2(x0, o.y), ImVec2(x0, base + 4), t.grey, 2);
            dl->AddLine(ImVec2(x0 + shelfW, o.y), ImVec2(x0 + shelfW, base + 4), t.grey, 2);
            // the trays of this shelf, left to right, each as wide as its share of the shelf's area
            std::vector<int> on;
            for (size_t i = 0; i < r.layout.placements.size(); ++i)
                if (r.layout.placements[i].shelfId == id) on.push_back(int(i));
            std::sort(on.begin(), on.end(), [&](int a, int b) {
                const Placement &p = r.layout.placements[size_t(a)], &q = r.layout.placements[size_t(b)];
                return p.x != q.x ? p.x < q.x : p.y < q.y;
            });
            const double shelfArea = double(sh.width) * sh.depth;
            float x = x0 + 3;
            for (int i : on) {
                const Placement& p = r.layout.placements[size_t(i)];
                const float wpx = float(double(p.w) * p.d / shelfArea) * (shelfW - 6);
                const ImVec2 a(x + 1, o.y + 4), b(x + wpx - 1, base);
                const CropSchedule& cs = r.schedules[size_t(p.cropId)];
                const Batch* batch = batchAt(cs, slotOf[size_t(i)], week);
                const float growth = batch ? float(week - batch->start + 1) / float(std::max(batch->end - batch->start, 1)) : 0.0f;
                drawTray(dl, a, b, cropColour(p.cropId), growth, batch && week == batch->end - 1);
                if (ImGui::IsMouseHoveringRect(a, b) && ImGui::IsWindowHovered()) {
                    hovered = &p;
                    hoveredIndex = i;
                }
                x += wpx;
            }
            ImGui::Dummy(ImVec2(avail, levelH + 12));
        }
        if (hovered) {
            const Crop& c = sc.crops[size_t(hovered->cropId)];
            const CropSchedule& cs = r.schedules[size_t(hovered->cropId)];
            const Batch* batch = batchAt(cs, slotOf[size_t(hoveredIndex)], week);
            if (batch) {
                const Lot& lot = cs.lots[size_t(batch->lotId)];
                ImGui::SetTooltip("%s, tray %d\nplanted in week %d with %d seeds\n%.0f%% grown; harvest in week %d\n%.2f kg worth %s PKR%s", c.name.c_str(),
                                  slotOf[size_t(hoveredIndex)] + 1, batch->start, c.seedsPerTray,
                                  100.0 * double(week - batch->start + 1) / double(std::max(batch->end - batch->start, 1)), batch->end, lot.kg,
                                  thousands(lot.value, 0).c_str(), lot.hard ? " (contract)" : "");
            } else {
                int next = -1;
                for (const Batch& b : cs.batches)
                    if (b.slot == slotOf[size_t(hoveredIndex)] && b.start > week && (next < 0 || b.start < next)) next = b.start;
                ImGui::SetTooltip("%s, tray %d\nempty this week%s", c.name.c_str(), slotOf[size_t(hoveredIndex)] + 1,
                                  next >= 0 ? format("; next planting in week %d", next).c_str() : "; nothing more is planted here");
            }
        }
    }
    endCard();

    // ---- a card per rack ----
    {
        const int n = int(racks.size());
        const float w = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * float(n - 1)) / float(std::max(n, 1));
        int i = 0;
        for (const auto& [id, rack] : racks) {
            if (i++ > 0) ImGui::SameLine();
            beginCard(format("rack%d", id).c_str(), w, format("Rack %d", id + 1).c_str());
            const double fill = rack.area > 0 ? double(rack.filled) / double(rack.area) : 0.0;
            ImGui::TextDisabled("%zu levels \xC2\xB7 %d trays \xC2\xB7 %.0f%% full", rack.shelves.size(), rack.trays, 100 * fill);
            meter(float(fill), ImGui::GetContentRegionAvail().x);
            long long seeds = 0;
            double water = 0, food = 0, power = 0;
            for (const auto& [crop, count] : cropsOnRack[size_t(id)]) {
                const Crop& c = sc.crops[size_t(crop)];
                seeds += static_cast<long long>(count) * c.seedsPerTray;
                water += count * c.waterPerWeek;
                food += count * c.nutrientPerWeek;
                power += count * c.energyPerWeek;
                cropLabel(crop, format("%s \xC3\x97 %d", c.name.c_str(), count), false);
            }
            if (cropsOnRack[size_t(id)].empty()) ImGui::TextDisabled("Nothing planted here.");
            ImGui::Separator();
            ImGui::Text("Seeds per planting: %s", thousands(double(seeds), 0).c_str());
            dimWrapped(format("Each week: %.0f L water \xC2\xB7 %.1f L plant food \xC2\xB7 %.0f kWh", water, food, power));
            ImGui::BeginDisabled(id == s.farmRack);
            if (ImGui::SmallButton(id == s.farmRack ? "On show above" : "Look at this rack")) s.farmRack = id;
            ImGui::EndDisabled();
            endCard();
        }
    }

    // ---- profit so far, and what happens this week ----
    const float chartW = std::floor((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) * 0.62f);
    beginCard("profit", chartW, "Profit so far, week by week", "Money in from harvests, minus running costs and penalties, added up from week 0.");
    {
        std::vector<double> x(static_cast<size_t>(weeks)), y(static_cast<size_t>(weeks));
        double total = 0;
        for (int w = 0; w < weeks; ++w) {
            total += weekly[size_t(w)].income - weekly[size_t(w)].cost - weekly[size_t(w)].penalty;
            x[size_t(w)] = w;
            y[size_t(w)] = total;
        }
        if (ImPlot::BeginPlot("##profit", ImVec2(-1, 230.0f * s.scale), ImPlotFlags_NoLegend | ImPlotFlags_NoMenus)) {
            ImPlot::SetupAxes("week", "PKR", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
            ImPlot::PlotShaded("profit so far", x.data(), y.data(), weeks, 0.0, {ImPlotProp_FillColor, ImGui::ColorConvertU32ToFloat4(t.accent), ImPlotProp_FillAlpha, 0.12f});
            ImPlot::PlotLine("profit so far", x.data(), y.data(), weeks, {ImPlotProp_LineColor, ImGui::ColorConvertU32ToFloat4(t.accent), ImPlotProp_LineWeight, 2.0f});
            const double marker = week;
            ImPlot::PlotInfLines("this week", &marker, 1, {ImPlotProp_LineColor, ImGui::ColorConvertU32ToFloat4(t.text2), ImPlotProp_LineWeight, 1.0f});
            ImPlot::Annotation(week, y[size_t(week)], ImGui::ColorConvertU32ToFloat4(t.card), ImVec2(8, -8), true, "%s PKR", thousands(y[size_t(week)], 0).c_str());
            ImPlot::EndPlot();
        }
    }
    endCard();
    ImGui::SameLine();
    beginCard("events", 0, format("This week on the farm (week %d)", week).c_str());
    {
        std::map<int, int> planted, harvested;
        int onTime = 0, missed = 0;
        double missedCost = 0;
        for (const CropSchedule& cs : r.schedules) {
            for (const Batch& b : cs.batches) {
                if (b.start == week) ++planted[cs.cropId];
                if (b.end == week) ++harvested[cs.cropId];
            }
            for (size_t i = 0; i < cs.lots.size(); ++i) {
                const Lot& lot = cs.lots[i];
                if (!lot.hard || lot.dueWeek != week) continue;
                if (cs.scheduled[i]) ++onTime;
                else {
                    ++missed;
                    missedCost += lot.penalty;
                }
            }
        }
        bool any = false;
        const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        auto flow = [&](const std::string& text, ImU32 dot) {   // chips side by side, wrapping at the card's edge
            const float w = ImGui::CalcTextSize(text.c_str()).x + 20 + line * 0.64f + 6;
            if (any && ImGui::GetItemRectMax().x + style.ItemSpacing.x + w < right) ImGui::SameLine();
            chip(text, dot);
            any = true;
        };
        for (const auto& [crop, n] : planted) flow(format("Planted %d %s of %s", n, n == 1 ? "tray" : "trays", sc.crops[size_t(crop)].name.c_str()), cropColour(crop));
        for (const auto& [crop, n] : harvested) flow(format("Harvested %d %s of %s", n, n == 1 ? "tray" : "trays", sc.crops[size_t(crop)].name.c_str()), cropColour(crop));
        if (onTime > 0) flow(format("Contract delivered on time (%d)", onTime), t.good);
        if (missed > 0) flow(format("Contract missed (%d): -%s PKR", missed, thousands(missedCost, 0).c_str()), t.critical);
        if (!any) ImGui::TextDisabled("A quiet week: the plants are growing.");
    }
    endCard();
}
