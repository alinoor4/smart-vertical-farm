// The tabs that are tables and charts: Overview, Forecast, Compare and Data (plan 14.4).
#include "ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "implot.h"
#include "json_io.h"

namespace {

// A row of equal tiles across the space left.
float tileWidth(int perRow) { return (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * float(perRow - 1)) / float(perRow); }

}  // namespace

void drawOverview(AppState& s) {
    if (needResult(s)) return;
    const PlanResult& r = s.result;
    const PlanMetrics& m = r.metrics;
    const Theme& t = theme();
    const int crops = int(r.cropNames.size());

    // The headline numbers of plan 12.4, in two rows of four.
    float w = tileWidth(4);
    statTile("best", w, "Best possible profit", thousands(m.relaxedOptimum, 0),
             std::string("PKR a week if every chosen tray fit") + (r.knapsack.provenOptimal ? " (proven)" : " (not proven)"));
    ImGui::SameLine();
    statTile("value", w, "This plan's value", thousands(m.planValue, 0), format("PKR a week: %.1f%% of the best possible", 100 * m.planShare));
    ImGui::SameLine();
    statTile("profit", w, "Profit per week", thousands(m.expectedWeeklyProfit, 0), "PKR a week after running costs");
    ImGui::SameLine();
    statTile("space", w, "Shelf space used", format("%.0f%%", 100 * m.spaceUtilisation), format("%.0f%% of the shelves in use", 100 * m.spaceUtilisationOfUsed));
    statTile("contracts", w, "Contracts on time", format("%d of %d", m.hardOnTime, m.hardTotal), format("%.0f%% of the contract deliveries", 100 * m.contractReliability));
    ImGui::SameLine();
    statTile("market", w, "Market orders filled", format("%d of %d", m.softServed, m.softTotal), format("%.0f%% of the expected market sales", 100 * m.spotService));
    ImGui::SameLine();
    statTile("idle", w, "Empty tray-weeks", format("%d", m.idleSlotWeeks), "weeks a tray stands empty");
    ImGui::SameLine();
    statTile("net", w, "Sales after penalties", thousands(m.net, 0), format("PKR over the %d weeks", s.planned.horizonWeeks));

    // What is grown, and how much of each weekly limit it takes.
    const float leftW = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.62f);
    beginCard("growing", leftW, "What you're growing", "Harvest a week against what the market and contracts take, and the profit each crop brings.");
    std::vector<int> order;
    std::string notGrown;
    for (int c = 0; c < crops; ++c) {
        if (r.rows[size_t(c)].trays > 0) order.push_back(c);
        else notGrown += (notGrown.empty() ? "" : ", ") + r.cropNames[size_t(c)];
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) { return r.rows[size_t(a)].value > r.rows[size_t(b)].value; });
    if (ImGui::BeginTable("growing", 4, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Crop", ImGuiTableColumnFlags_WidthFixed, 150.0f * s.scale);
        ImGui::TableSetupColumn("Trays", ImGuiTableColumnFlags_WidthFixed, 50.0f * s.scale);
        ImGui::TableSetupColumn("Harvest a week against demand", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("PKR a week", ImGuiTableColumnFlags_WidthFixed, 90.0f * s.scale);
        ImGui::TableHeadersRow();
        for (int c : order) {
            const CropPlan& row = r.rows[size_t(c)];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            cropLabel(c, r.cropNames[size_t(c)], false);
            ImGui::TableNextColumn();
            rightText(format("%d", row.trays));
            ImGui::TableNextColumn();
            const std::string kg = format("%.1f of %.1f kg", row.weeklyKg, row.demandKg);
            const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("000.0 of 000.0 kg").x - 10;
            meter(row.demandKg > 0 ? float(row.weeklyKg / row.demandKg) : 1.0f, std::max(room, 20.0f));
            ImGui::SameLine();
            ImGui::TextDisabled("%s", kg.c_str());
            ImGui::TableNextColumn();
            rightText(thousands(row.value, 0));
        }
        ImGui::EndTable();
    }
    if (!notGrown.empty()) dimWrapped("Not grown this time: " + notGrown + ".");
    endCard();
    ImGui::SameLine();
    beginCard("limits", 0, "Weekly limits used", "How much of each weekly limit the plan needs.");
    const char* const resource[kResources] = {"Work hours", "Water", "Plant food", "Electricity", "Shelf space"};
    for (int k = 0; k < kResources; ++k) {
        const double use = m.budgetUse[size_t(k)];
        const bool over = use > 1.0 + EPS;
        ImGui::TextUnformatted(resource[k]);
        ImGui::SameLine(110.0f * s.scale);
        meter(float(std::min(use, 1.0)), ImGui::GetContentRegionAvail().x - 80.0f * s.scale, over ? t.critical : t.accent);
        ImGui::SameLine();
        if (over) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.critical), "%.0f%% over", 100 * use);
        else rightText(format("%.0f%%", 100 * use));
    }
    endCard();
    if (!s.details) return;
    sectionTitle("Every crop in the plan");

    // The selection table: what the plan holds of each crop.
    const char* const headers[] = {"Crop", "Selected", "Trays", "Area m2", "kg/week", "Demand kg/week", "Value PKR/week", "Labour h", "Water L", "Nutrient L", "Energy kWh"};
    if (ImGui::BeginTable("selection", 11, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(headers[0], ImGuiTableColumnFlags_WidthFixed, 150.0f * s.scale);
        for (int c = 1; c < 11; ++c) ImGui::TableSetupColumn(headers[c]);
        ImGui::TableHeadersRow();
        CropPlan total;
        for (int c = 0; c < crops; ++c) {
            const CropPlan& row = r.rows[size_t(c)];
            const bool unused = row.trays == 0 && row.selected == 0;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            cropLabel(c, r.cropNames[size_t(c)], unused);
            const std::string cells[10] = {format("%d", row.selected), format("%d", row.trays), format("%.2f", row.area / 10000.0), format("%.2f", row.weeklyKg),
                                           format("%.2f", row.demandKg), thousands(row.value, 1), format("%.2f", row.use[0]), format("%.0f", row.use[1]),
                                           format("%.2f", row.use[2]), format("%.1f", row.use[3])};
            for (const std::string& cell : cells) {
                ImGui::TableNextColumn();
                rightText(cell);
            }
            total.selected += row.selected;
            total.trays += row.trays;
            total.area += row.area;
            total.weeklyKg += row.weeklyKg;
            total.demandKg += row.demandKg;
            total.value += row.value;
            for (int k = 0; k < 4; ++k) total.use[size_t(k)] += row.use[size_t(k)];
        }
        ImGui::TableNextRow();
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImGuiCol_TableHeaderBg));
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("All crops");
        const std::string cells[10] = {format("%d", total.selected), format("%d", total.trays), format("%.2f", total.area / 10000.0), format("%.2f", total.weeklyKg),
                                       format("%.2f", total.demandKg), thousands(total.value, 1), format("%.2f", total.use[0]), format("%.0f", total.use[1]),
                                       format("%.2f", total.use[2]), format("%.1f", total.use[3])};
        for (const std::string& cell : cells) {
            ImGui::TableNextColumn();
            rightText(cell);
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();

    // Trays per crop: the relaxed selection beside what the plan keeps.
    std::vector<double> values(2 * size_t(crops));
    std::vector<double> ticks(size_t(crops), 0.0);
    std::vector<const char*> names;
    for (int c = 0; c < crops; ++c) {
        values[size_t(c)] = r.rows[size_t(c)].selected;
        values[size_t(crops + c)] = r.rows[size_t(c)].trays;
        ticks[size_t(c)] = c;
        names.push_back(r.cropNames[size_t(c)].c_str());
    }
    const char* const series[2] = {"relaxed selection", "final plan"};
    const float room = ImGui::GetContentRegionAvail().y;
    if (ImPlot::BeginPlot("Trays per crop", ImVec2(-1, chartHeight(s, std::max(room, 260.0f * s.scale))))) {
        ImPlot::SetupAxes("trays", nullptr, ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_Invert);   // inverted, so that the first crop is at the top
        ImPlot::SetupAxisTicks(ImAxis_Y1, ticks.data(), crops, names.data());
        ImPlot::SetupLegend(ImPlotLocation_North, ImPlotLegendFlags_Outside | ImPlotLegendFlags_Horizontal);
        ImPlot::PlotBarGroups(series, values.data(), 2, crops, 0.8, 0, {ImPlotProp_Flags, ImPlotBarGroupsFlags_Horizontal});
        ImPlot::EndPlot();
    }
}

// ---- Forecast ---------------------------------------------------------------------------------------------------------

namespace {

// The farmer's view: one sentence, the last 12 weeks against the forecast as columns, and the profit of planning with each method.
void drawForecastSimple(AppState& s, const std::vector<double>& history, double contractLevel) {
    const PlanResult& r = s.result;
    const Scenario& sc = s.planned;
    const ForecastResult& f = r.forecast[size_t(s.forecastCrop)];
    const std::string& cropName = sc.crops[size_t(s.forecastCrop)].name;
    double expect = 0;
    for (double v : f.forecast) expect += v;
    if (!f.forecast.empty()) expect /= double(f.forecast.size());
    const ForecastErrors& e = f.holdout[size_t(int(f.chosen) - 1)];

    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    pushBold(ImGui::GetStyle().FontSizeBase * 1.15f);
    ImGui::Text("%s: expect about %.1f kg of market orders a week", cropName.c_str(), expect);
    popBold();
    std::string how = format("Method: %s (%s).", friendly(f.chosen), name(f.chosen));
    if (e.available) how += format(" On the last %d weeks it was off by %.1f kg a week on average.", f.holdoutLength, e.mae);
    if (contractLevel > 0) how += format(" Contracts take another %.1f kg a week.", contractLevel);
    dimWrapped(how);

    // The last 12 weeks in grey, the forecast in blue.
    const int past = std::min(int(history.size()), 12);
    std::vector<double> values;
    std::vector<std::string> labels;
    for (int i = int(history.size()) - past; i < int(history.size()); ++i) {
        values.push_back(history[size_t(i)]);
        const int offset = i - int(history.size()) + 1;
        labels.push_back(offset == 0 ? "now" : format("%d", offset));
    }
    for (size_t j = 0; j < f.forecast.size(); ++j) {
        values.push_back(f.forecast[j]);
        labels.push_back(format("+%zu", j + 1));
    }
    beginCard("columns", 0, "Market orders, kg a week", "Grey: the last 12 weeks. Blue: the forecast for the weeks ahead. Hover a column for its number.");
    columnChart("orders", values, past, labels, contractLevel, format("contracts: %.1f kg a week", contractLevel), 230.0f * s.scale, "kg");
    endCard();

    // Profit of the plan made with each method.
    beginCard("profits", 0, "Profit per week if you plan with each forecast",
              "Each bar is the profit a week (PKR) of the whole plan made with that forecast, if that forecast comes true. Blue: the method in use.");
    if (!s.hasProfits) {
        ImGui::BeginDisabled(s.profiting || s.running || s.optimizing);
        if (ImGui::Button(s.profiting ? "Working it out..." : "Work it out")) startForecastProfits(s);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("Plans the farm once with each method; takes a few seconds.");
    } else {
        std::vector<ForecastProfit> rows = s.profits;
        std::sort(rows.begin(), rows.end(), [](const ForecastProfit& a, const ForecastProfit& b) { return a.weeklyProfit > b.weeklyProfit; });
        std::vector<BarItem> items;
        for (const ForecastProfit& p : rows) {
            // the method's average error over the crops, from this plan's hold-out scores (the automatic one: each crop's chosen method)
            double mae = 0;
            int scored = 0;
            for (const ForecastResult& fr : r.forecast) {
                const int m = p.method == ForecastMethod::Auto ? int(fr.chosen) : int(p.method);
                if (fr.holdout[size_t(m - 1)].available) {
                    mae += fr.holdout[size_t(m - 1)].mae;
                    ++scored;
                }
            }
            BarItem item;
            item.label = friendly(p.method);
            item.sub = std::string(name(p.method)) + (scored > 0 ? format(" \xC2\xB7 off by %.1f kg a week", mae / scored) : "") +
                       (p.fellBack > 0 ? format(" \xC2\xB7 %d crops fell back to automatic", p.fellBack) : "");
            item.value = thousands(p.weeklyProfit, 0) + " PKR";
            item.amount = std::max(p.weeklyProfit, 0.0);
            item.emphasis = p.method == r.options.forecast;
            item.tooltip = format("%s: %s PKR a week", friendly(p.method), thousands(p.weeklyProfit, 0).c_str());
            items.push_back(item);
        }
        barList("profitbars", items, 330.0f * s.scale);
        chip(std::string("In use: ") + friendly(r.options.forecast), theme().accent);
        ImGui::SameLine();
        chip(std::string("Most profit: ") + friendly(rows.front().method), theme().good);
    }
    endCard();
}

}  // namespace

void drawForecast(AppState& s) {
    if (needResult(s)) return;
    const PlanResult& r = s.result;
    const Scenario& sc = s.planned;
    const int crops = int(sc.crops.size());
    s.forecastCrop = std::clamp(s.forecastCrop, 0, crops - 1);
    const size_t crop = size_t(s.forecastCrop);

    ImGui::SetNextItemWidth(220.0f * s.scale);
    if (ImGui::BeginCombo(s.showSidebar ? "##crop" : "Crop", sc.crops[crop].name.c_str())) {
        for (int c = 0; c < crops; ++c)
            if (ImGui::Selectable(sc.crops[size_t(c)].name.c_str(), c == s.forecastCrop)) s.forecastCrop = c;
        ImGui::EndCombo();
    }
    const ForecastResult& f = r.forecast[crop];
    const std::vector<double>& history = sc.orderHistory[crop];
    const int n = int(history.size()), shown = std::min(n, 104);

    // Weeks are counted from now: the last week of the history is 0, the first forecast week is 1.
    std::vector<double> historyX(size_t(shown), 0.0), historyY(size_t(shown), 0.0);
    for (int i = 0; i < shown; ++i) {
        historyX[size_t(i)] = double(i - (shown - 1));
        historyY[size_t(i)] = history[size_t(n - shown + i)];
    }
    std::vector<double> forecastX(f.forecast.size(), 0.0);
    for (size_t j = 0; j < forecastX.size(); ++j) forecastX[j] = double(j + 1);
    double contractLevel = 0;
    for (const Contract& k : sc.contracts)
        if (k.cropId == s.forecastCrop) contractLevel += k.kgPerWeek;

    if (s.showSidebar) drawForecastSimple(s, historyY, contractLevel);
    if (s.showSidebar && !s.details) return;
    if (s.showSidebar) sectionTitle("Details: every method on the past weeks");

    const float tableRoom = 215.0f * s.scale;
    if (ImPlot::BeginPlot("Weekly spot demand", ImVec2(-1, chartHeight(s, std::max(ImGui::GetContentRegionAvail().y - tableRoom, 220.0f * s.scale))))) {
        ImPlot::SetupAxes("weeks from now (0 is the last week of the history)", "kg per week", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
        ImPlot::SetupLegend(ImPlotLocation_East, ImPlotLegendFlags_Outside);
        ImPlot::PlotLine("order history", historyX.data(), historyY.data(), shown, {ImPlotProp_LineWeight, 1.5f});
        for (int m = 0; m < 4; ++m) {   // what each method predicted for the weeks that were held out
            const std::vector<double>& predicted = f.holdoutPrediction[size_t(m)];
            if (predicted.empty()) continue;
            std::vector<double> x(predicted.size(), 0.0);
            for (size_t k = 0; k < x.size(); ++k) x[k] = double(int(k) - int(predicted.size()) + 1);
            ImPlot::PlotLine(format("%s (hold-out)", name(static_cast<ForecastMethod>(m + 1))).c_str(), x.data(), predicted.data(), int(predicted.size()));
        }
        ImPlot::PlotLine(format("forecast: %s", name(f.chosen)).c_str(), forecastX.data(), f.forecast.data(), int(f.forecast.size()), {ImPlotProp_LineWeight, 3.0f});
        if (contractLevel > 0) {   // a segment rather than an infinite line, so that the fit includes it
            const double x[2] = {historyX.front(), forecastX.empty() ? 0.0 : forecastX.back()}, y[2] = {contractLevel, contractLevel};
            ImPlot::PlotLine(format("contract level, %.1f kg/week", contractLevel).c_str(), x, y, 2, {ImPlotProp_LineWeight, 2.0f});
        }
        ImPlot::EndPlot();
    }

    if (f.holdoutLength > 0) ImGui::Text("The last %d weeks of the history were held out to score the methods. The chosen method is the one with the lowest MAE.", f.holdoutLength);
    else ImGui::TextDisabled("The history is too short to hold anything out, so no method was scored.");
    if (ImGui::BeginTable("methods", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Method", ImGuiTableColumnFlags_WidthFixed, 230.0f * s.scale);
        for (const char* column : {"MAE kg", "RMSE kg", "sMAPE %"}) ImGui::TableSetupColumn(column, ImGuiTableColumnFlags_WidthFixed, 110.0f * s.scale);
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        for (int m = 0; m < 4; ++m) {
            const ForecastErrors& e = f.holdout[size_t(m)];
            const ForecastMethod method = static_cast<ForecastMethod>(m + 1);
            ImGui::TableNextRow();
            if (method == f.chosen) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(60, 130, 80, 110));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(name(method));
            for (double value : {e.mae, e.rmse, e.smape}) {
                ImGui::TableNextColumn();
                rightText(e.available ? format("%.2f", value) : "not available");
            }
            ImGui::TableNextColumn();
            if (method == f.chosen) ImGui::Text("chosen%s%s", f.parameters.empty() ? "" : ": ", f.parameters.c_str());
        }
        ImGui::EndTable();
    }
}

// ---- Compare ----------------------------------------------------------------------------------------------------------

namespace {

// Decimals of a column of the comparison tables: the times in milliseconds have three, whole numbers none, the rest two.
int decimalsOf(const CompareStage& stage, size_t column) {
    if (stage.columns[column] == "ms") return 3;
    for (const CompareRow& row : stage.rows)
        if (std::fabs(row.values[column] - std::round(row.values[column])) > 1e-9) return 2;
    return 0;
}

// The Scaling part (plan 14.4): for one benchmark suite, the time of every algorithm against the size of its instances on log-log
// axes, the measured exponent in the legend, beside the quality of its answers. A suite whose instances all have one size is drawn
// against its parameter instead, on a linear axis. Both charts show the medians over the seeds that farm_cli bench wrote.
void drawScaling(AppState& s, bool figure) {
    if (s.bench.empty()) {
        ImGui::TextDisabled("%s", s.benchStatus.c_str());
        return;
    }
    s.benchSuite = std::clamp(s.benchSuite, 0, int(s.bench.size()) - 1);
    const BenchSuiteView& view = s.bench[size_t(s.benchSuite)];
    const BenchSuiteInfo& info = benchSuiteInfo(view.suite);
    bool labelled = false;   // the parameter is in the labels only when a suite has both several sizes and several parameter values
    for (const BenchSeries& series : view.series) labelled = labelled || series.label != series.algo;
    const std::string description = info.what + format(" n counts %s.", info.nName.c_str()) + (labelled ? format(" The number after an algorithm's name is %s.", info.paramName.c_str()) : "");
    if (figure) {
        ImGui::TextUnformatted(view.suite.c_str());
    } else {
        ImGui::SetNextItemWidth(220.0f * s.scale);
        if (ImGui::BeginCombo("Suite", view.suite.c_str())) {
            for (int i = 0; i < int(s.bench.size()); ++i)
                if (ImGui::Selectable(s.bench[size_t(i)].suite.c_str(), i == s.benchSuite)) s.benchSuite = i;
            ImGui::EndCombo();
        }
    }
    dimWrapped(description);

    const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
    const float height = chartHeight(s, figure ? std::max(ImGui::GetContentRegionAvail().y, 300.0f * s.scale) : 320.0f * s.scale);
    const std::string xName = view.xIsN ? info.nName : info.paramName;
    const std::string qualityAxis = info.qualityName.substr(0, info.qualityName.find(" ("));   // the long explanations stay out of the axis

    // The limits of the log axes are worked out here, because ImPlot's fit pads in data units, which on a log axis reaches below zero.
    double xLow = 1e300, xHigh = 0, timeLow = 1e300, timeHigh = 0;
    for (const BenchSeries& series : view.series)
        for (const BenchPoint& p : series.points) {
            const double x = view.xIsN ? p.n : p.param, time = std::max(p.timeMs, 1e-4);   // a log axis has no zero
            xLow = std::min(xLow, x);
            xHigh = std::max(xHigh, x);
            timeLow = std::min(timeLow, time);
            timeHigh = std::max(timeHigh, time);
        }
    if (view.series.empty()) return;
    // A tick at every size (or parameter value) that was measured, so that the points can be read off the axis.
    std::vector<double> ticks;
    for (const BenchSeries& series : view.series)
        for (const BenchPoint& p : series.points) ticks.push_back(view.xIsN ? p.n : p.param);
    std::sort(ticks.begin(), ticks.end());
    ticks.erase(std::unique(ticks.begin(), ticks.end()), ticks.end());
    std::vector<std::string> tickText;
    for (double tick : ticks) tickText.push_back(format("%.0f", tick));
    std::vector<const char*> tickLabels;
    for (const std::string& text : tickText) tickLabels.push_back(text.c_str());

    for (int chart = 0; chart < 2; ++chart) {
        const bool time = chart == 0;
        if (!time) ImGui::SameLine();
        // The suite is in the plot's id, so that each suite keeps its own axes.
        const std::string title = format("%s against %s###%s_%s", time ? "Time" : "Quality", xName.c_str(), time ? "time" : "quality", view.suite.c_str());
        if (!ImPlot::BeginPlot(title.c_str(), ImVec2(width, height))) continue;
        ImPlot::SetupAxes(xName.c_str(), time ? "time in ms (median of the seeds)" : qualityAxis.c_str(), view.xIsN ? ImPlotAxisFlags_None : ImPlotAxisFlags_AutoFit,
                          time ? ImPlotAxisFlags_None : ImPlotAxisFlags_AutoFit);
        if (view.xIsN) {
            ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
            ImPlot::SetupAxisLimits(ImAxis_X1, xLow / 1.3, xHigh * 1.3, ImPlotCond_Once);
        }
        if (time) {
            ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
            ImPlot::SetupAxisLimits(ImAxis_Y1, timeLow / 2, timeHigh * 2, ImPlotCond_Once);
        }
        ImPlot::SetupAxisTicks(ImAxis_X1, ticks.data(), int(ticks.size()), tickLabels.data());
        ImPlot::SetupLegend(ImPlotLocation_East, ImPlotLegendFlags_Outside);   // outside, so that it never hides a point
        for (size_t i = 0; i < view.series.size(); ++i) {
            const BenchSeries& series = view.series[i];
            std::vector<double> x, y;
            for (const BenchPoint& p : series.points) {
                x.push_back(view.xIsN ? p.n : p.param);
                y.push_back(time ? std::max(p.timeMs, 1e-4) : p.quality);
            }
            const std::string label = time && series.hasExponent ? format("%s  n^%.2f", series.label.c_str(), series.exponent) : series.label;
            // One colour per series, the same in both charts, whatever the legend text.
            ImPlot::PlotLine(label.c_str(), x.data(), y.data(), int(x.size()),
                             {ImPlotProp_LineColor, ImPlot::GetColormapColor(int(i)), ImPlotProp_Marker, ImPlotMarker_Circle, ImPlotProp_LineWeight, 2.0f});
        }
        ImPlot::EndPlot();
    }
}

// ---- Optimize ----

// What a row of compareAll means for a farmer, and how full its meter is (-1: no meter).
std::pair<std::string, float> describeRow(const CompareStage& stage, const CompareRow& row) {
    const std::vector<double>& v = row.values;
    if (stage.name == "Forecast")
        return {format("off by %.2f kg a week on average \xC2\xB7 most accurate for %.0f crops", v[1], v[4]), -1.0f};
    if (stage.name == "Colouring") return {format("%.0f shelf groups needed%s", v[0], v[1] != 0 ? ", proven" : ""), -1.0f};
    if (stage.name == "Crop selection")
        return {format("%s PKR a week%s", thousands(v[0], 0).c_str(), v[5] != 0 ? " \xC2\xB7 proven best" : ""), float(v[1] / 100)};
    if (stage.name == "Packing") return {format("%.0f of %.0f trays placed \xC2\xB7 %.0f%% shelf space", v[1], v[0], v[4]), float(v[4] / 100)};
    if (stage.name == "Scheduling")
        return {format("%.0f of %.0f contract deliveries \xC2\xB7 %s PKR after penalties", v[0], v[1], thousands(v[7], 0).c_str()),
                v[1] > 0 ? float(v[0] / v[1]) : 1.0f};
    return {row.note, -1.0f};
}

double rowMs(const CompareStage& stage, const CompareRow& row) {
    for (size_t c = 0; c < stage.columns.size(); ++c)
        if (stage.columns[c] == "ms") return row.values[c];
    return -1;
}

// Every method of every stage so far: its time, what it achieved, and which is best so far.
void methodRows(AppState& s, const CompareTable& table, bool live) {
    const Theme& t = theme();
    for (const CompareStage& stage : table.stages) {
        pushBold();
        ImGui::TextUnformatted(friendlyStage(stage.name));
        popBold();
        if (stage.name == "Colouring") {
            ImGui::SameLine();
            ImGui::TextDisabled("(information: how many groups of crops the shelves must be split into)");
        }
        if (stage.rows.empty()) {
            ImGui::TextDisabled("starting...");
            continue;
        }
        const int best = bestRow(stage);
        if (!ImGui::BeginTable(stage.name.c_str(), 5, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) continue;
        ImGui::TableSetupColumn("method", ImGuiTableColumnFlags_WidthFixed, 300.0f * s.scale);
        ImGui::TableSetupColumn("time", ImGuiTableColumnFlags_WidthFixed, 80.0f * s.scale);
        ImGui::TableSetupColumn("result", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("meter", ImGuiTableColumnFlags_WidthFixed, 120.0f * s.scale);
        ImGui::TableSetupColumn("best", ImGuiTableColumnFlags_WidthFixed, 120.0f * s.scale);
        for (int i = 0; i < int(stage.rows.size()); ++i) {
            const CompareRow& row = stage.rows[size_t(i)];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(friendlyMethod(row.name, stage.name));
            ImGui::SameLine();
            ImGui::TextDisabled("%s", row.name.c_str());
            ImGui::TableNextColumn();
            const double ms = rowMs(stage, row);
            ImGui::TextDisabled("%s", ms < 0 ? "" : msText(ms).c_str());
            ImGui::TableNextColumn();
            const auto [text, fraction] = describeRow(stage, row);
            ImGui::TextUnformatted(text.c_str());
            ImGui::TableNextColumn();
            if (fraction >= 0) meter(fraction, ImGui::GetContentRegionAvail().x);
            ImGui::TableNextColumn();
            if (i == best) chip(stage.name == "Colouring" ? "fewest groups" : live ? "best so far" : "best", t.good);
        }
        ImGui::EndTable();
    }
}

// One tile of Before -> After. higherBetter: which way is better; the chip names it in words.
void beforeAfter(const char* id, float width, const char* label, double before, double after, bool higherBetter, const std::string& afterText,
                 const std::string& beforeText, const std::string& unit) {
    const double change = after - before;
    const bool same = std::fabs(change) <= 1e-9 * std::max(1.0, std::fabs(before));
    const bool better = !same && (change > 0) == higherBetter;
    const std::string delta = same ? "same" : format("%s by %s%s", better ? "better" : "worse", thousands(std::fabs(change), std::fabs(change) < 1 ? 2 : std::fabs(change) < 10 ? 1 : 0).c_str(),
                                                     unit.c_str());
    statTile(id, width, label, afterText, "before: " + beforeText, same ? 0 : better ? 1 : -1, delta);
}

void drawOptimize(AppState& s) {
    const Theme& t = theme();
    beginCard("optimize", 0, "Optimize your farm",
              "One click tries every method for every step on your farm, keeps the best one for each step, and plans again with them. "
              "You see the plan before and after.");
    ImGui::BeginDisabled(s.running || s.optimizing);
    ImGui::PushStyleColor(ImGuiCol_Button, t.accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, darker(t.accent, 0.9f));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_WHITE);
    if (ImGui::Button(s.optimizing ? "Optimizing..." : s.hasOptimize ? "Optimize again" : "Optimize now")) startOptimize(s);
    ImGui::PopStyleColor(3);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Usually 5,000 to 15,000 ms: the Full table method is slow on purpose, it checks every combination.");

    if (s.optimizing && s.optimizeProgress) {
        int phase;
        CompareTable table;
        std::string runningNow;
        double runningFor;
        {
            std::lock_guard<std::mutex> hold(s.optimizeProgress->lock);
            phase = s.optimizeProgress->phase;
            table = s.optimizeProgress->table;
            runningNow = s.optimizeProgress->runningNow;
            runningFor = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.optimizeProgress->since).count();
        }
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.optimizeStart).count();
        int rows = 0;
        for (const CompareStage& stage : table.stages) rows += int(stage.rows.size());
        const int done = phase == 0 ? 0 : phase == 1 ? 1 + rows : 17, total = 18;

        ImGui::Spacing();
        pushBold(ImGui::GetStyle().FontSizeBase * 1.3f);
        ImGui::Text("Optimizing your farm... %s", msText(1000 * elapsed).c_str());
        popBold();
        const char* const steps[7] = {"Your plan now", "Sales forecast", "Farm rules check", "Choosing crops", "Placing trays", "Planting calendar", "Plan with the best methods"};
        const int current = phase == 0 ? 0 : phase == 2 ? 6 : 1 + std::max(0, int(table.stages.size()) - 1);
        for (int i = 0; i < 7; ++i) {
            if (i > 0) ImGui::SameLine();
            chip(i < current ? std::string(steps[i]) + ": done" : steps[i], i < current ? t.good : i == current ? t.accent : t.grey);
        }
        ImGui::ProgressBar(float(done) / float(total), ImVec2(-FLT_MIN, 0), format("%d of %d steps", done, total).c_str());
        std::string now = phase == 0 ? "Planning with your methods, to have the before." : phase == 2 ? "Planning again with the best methods." : "";
        if (!runningNow.empty()) {
            const size_t colon = runningNow.find(": ");
            const std::string stage = runningNow.substr(0, colon), method = colon == std::string::npos ? "" : runningNow.substr(colon + 2);
            now = format("Now: %s, %s (%s) for %s", friendlyStage(stage), friendlyMethod(method, stage), method.c_str(), msText(1000 * runningFor).c_str());
        }
        ImGui::TextDisabled("%s", now.c_str());
        ImGui::Spacing();
        methodRows(s, table, true);
    } else if (s.hasOptimize) {
        const OptimizeResult& o = s.optimized;
        const PlanMetrics &b = o.before.metrics, &a = o.after.metrics;
        const PlanOptions &was = o.before.options, &best = o.best;
        ImGui::Spacing();
        if (was.forecast == best.forecast && was.knapsack == best.knapsack && was.packer == best.packer && was.scheduler == best.scheduler)
            chip("Your methods were already the best.", t.good);
        else if (s.applyOptimize)
            chip("The best methods are now in use (see Methods on the left).", t.good);

        // Before -> After
        pushBold(ImGui::GetStyle().FontSizeBase * 1.12f);
        ImGui::TextUnformatted("Before \xE2\x86\x92 After");
        popBold();
        float w = tileWidth(4);
        beforeAfter("ba1", w, "Profit per week", b.expectedWeeklyProfit, a.expectedWeeklyProfit, true, thousands(a.expectedWeeklyProfit, 0) + " PKR",
                    thousands(b.expectedWeeklyProfit, 0) + " PKR", " PKR");
        ImGui::SameLine();
        const double trayB = double(o.before.layout.placements.size()), trayA = double(o.after.layout.placements.size());
        beforeAfter("ba2", w, "Trays on the shelves", trayB, trayA, true, format("%.0f", trayA), format("%.0f", trayB), "");
        ImGui::SameLine();
        beforeAfter("ba3", w, "Shelf space used", 100 * b.spaceUtilisation, 100 * a.spaceUtilisation, true, format("%.1f%%", 100 * a.spaceUtilisation),
                    format("%.1f%%", 100 * b.spaceUtilisation), " points");
        ImGui::SameLine();
        beforeAfter("ba4", w, "Contracts on time", b.hardOnTime, a.hardOnTime, true, format("%d of %d", a.hardOnTime, a.hardTotal), format("%d of %d", b.hardOnTime, b.hardTotal), "");
        beforeAfter("ba5", w, "Market orders filled", b.softServed, a.softServed, true, format("%d of %d", a.softServed, a.softTotal), format("%d of %d", b.softServed, b.softTotal), "");
        ImGui::SameLine();
        beforeAfter("ba6", w, "Empty tray-weeks", b.idleSlotWeeks, a.idleSlotWeeks, false, format("%d", a.idleSlotWeeks), format("%d", b.idleSlotWeeks), "");
        ImGui::SameLine();
        beforeAfter("ba7", w, "Sales after penalties", b.net, a.net, true, thousands(a.net, 0) + " PKR", thousands(b.net, 0) + " PKR", " PKR");
        ImGui::SameLine();
        beforeAfter("ba8", w, "Planning time", 1000 * o.before.totalSeconds, 1000 * o.after.totalSeconds, false, msText(1000 * o.after.totalSeconds),
                    msText(1000 * o.before.totalSeconds), " ms");

        // The winners
        ImGui::Spacing();
        pushBold(ImGui::GetStyle().FontSizeBase * 1.12f);
        ImGui::TextUnformatted("Best methods for your farm");
        popBold();
        if (ImGui::BeginTable("winners", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("Step", ImGuiTableColumnFlags_WidthFixed, 150.0f * s.scale);
            ImGui::TableSetupColumn("Best method", ImGuiTableColumnFlags_WidthFixed, 330.0f * s.scale);
            ImGui::TableSetupColumn("Why", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            const std::string steps[4] = {"Sales forecast", "Choosing crops", "Placing trays", "Planting calendar"};
            const std::string friendlyName[4] = {friendly(best.forecast), friendly(best.knapsack), friendly(best.packer), friendly(best.scheduler)};
            const std::string technical[4] = {name(best.forecast), name(best.knapsack), name(best.packer), name(best.scheduler)};
            for (int i = 0; i < 4; ++i) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(steps[i].c_str());
                ImGui::TableNextColumn();
                pushBold();
                ImGui::TextUnformatted(friendlyName[i].c_str());
                popBold();
                ImGui::SameLine();
                ImGui::TextDisabled("%s", technical[i].c_str());
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", i < int(o.why.size()) ? o.why[size_t(i)].c_str() : "");
            }
            ImGui::EndTable();
        }
        ImGui::Spacing();
        if (ImGui::TreeNodeEx("How every method did", ImGuiTreeNodeFlags_SpanAvailWidth)) {
            methodRows(s, o.compare, false);
            ImGui::TreePop();
        }
    }
    endCard();
}

}  // namespace

void drawCompare(AppState& s) {
    const bool chartOnly = !s.showSidebar && s.convergenceOnly;   // the figure of the genetic algorithm's progress
    const bool scalingOnly = !s.showSidebar && s.scalingOnly;     // the figure of one benchmark suite
    if (s.showSidebar) {
        drawOptimize(s);
        if (!s.details) return;
        ImGui::Spacing();
        sectionTitle("Details: every algorithm's own numbers");
    }
    if (!chartOnly && !scalingOnly) {
        if (s.showSidebar) {
            ImGui::BeginDisabled(s.comparing);
            if (ImGui::Button(s.comparing ? "Comparing..." : "Run comparison")) startCompare(s);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextDisabled("Every algorithm of every stage on this scenario, with the options in the sidebar. The dynamic programme takes a few seconds.");
        }
        if (!s.hasCompare) ImGui::TextDisabled("Press Run comparison.");
        for (const CompareStage& stage : s.compare.stages) {
            sectionTitle(stage.name.c_str());
            if (!ImGui::BeginTable(stage.name.c_str(), int(stage.columns.size()) + 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) continue;
            ImGui::TableSetupColumn("Algorithm", ImGuiTableColumnFlags_WidthFixed, 220.0f * s.scale);
            for (const std::string& column : stage.columns) ImGui::TableSetupColumn(column.c_str());
            ImGui::TableSetupColumn("Note", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableHeadersRow();
            for (const CompareRow& row : stage.rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.name.c_str());
                for (size_t c = 0; c < stage.columns.size(); ++c) {
                    ImGui::TableNextColumn();
                    rightText(stage.columns[c] == "proven" ? (row.values[c] != 0 ? "yes" : "no") : thousands(row.values[c], decimalsOf(stage, c)));
                }
                ImGui::TableNextColumn();
                dimWrapped(row.note);
            }
            ImGui::EndTable();
        }
    }
    if (!s.showSidebar && !s.convergenceOnly && !s.scalingOnly) return;   // fig_compare: the tables alone

    if (!chartOnly) {
        if (!scalingOnly) sectionTitle("Scaling: how the time and the quality of each algorithm grow with the size");
        drawScaling(s, scalingOnly);
    }
    if (scalingOnly) return;

    // How the genetic packer improved, from the last run.
    sectionTitle("Genetic algorithm: best layout by generation");
    if (!s.hasResult) {
        ImGui::TextDisabled("Make a plan first.");
    } else if (s.result.pack.convergence.empty()) {
        ImGui::TextDisabled("The last run did not use the genetic packer.");
    } else {
        const std::vector<double>& best = s.result.pack.convergence;
        std::vector<double> generation(best.size(), 0.0);
        for (size_t g = 0; g < generation.size(); ++g) generation[g] = double(g);
        ImGui::Text("%d generations, from %s to %s PKR/week.", s.result.pack.generationsRun, thousands(best.front(), 1).c_str(), thousands(best.back(), 1).c_str());
        if (ImPlot::BeginPlot("##convergence", ImVec2(-1, chartHeight(s, chartOnly ? std::max(ImGui::GetContentRegionAvail().y, 260.0f * s.scale) : 280.0f * s.scale)))) {
            ImPlot::SetupAxes("generation", "value of the best layout, PKR per week", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
            ImPlot::SetupLegend(ImPlotLocation_SouthEast);
            ImPlot::PlotLine("best layout", generation.data(), best.data(), int(best.size()), {ImPlotProp_LineWeight, 2.5f});
            ImPlot::EndPlot();
        }
    }
}

// ---- Data -------------------------------------------------------------------------------------------------------------

// The Farm data tab edits the live scenario: one section at a time, a short list on the left and the selected item's form on the
// right. A typed value counts when the person leaves the field; a choice counts at once. A change that makes the farm invalid is
// undone and the reason shown, so the planner only ever sees a farm that passed validateScenario.
namespace {

Scenario lastGood;        // the scenario before the edit in progress
int editingFrame = -10;   // the last frame in which a field of this tab was being typed in
bool pending = false;     // a typed edit has not been checked yet (the person left the tab while typing)

void commit(AppState& s) {
    pending = false;
    const std::vector<std::string> problems = validateScenario(s.scenario);
    if (problems.empty()) {
        lastGood = s.scenario;
        s.dirty = true;
        if (s.statusIsError) setStatus(s, "", false);   // the last refusal no longer applies
        return;
    }
    s.scenario = lastGood;
    setStatus(s, "Not changed: " + problems[0], true);
}

// After a field the person types in.
void typed(AppState& s) {
    if (ImGui::IsItemActive()) editingFrame = ImGui::GetFrameCount();
    if (ImGui::IsItemEdited()) pending = true;
    if (ImGui::IsItemDeactivatedAfterEdit()) commit(s);
}

// ---- a form: label, field, label, field per row; every label and field explains itself on hover ----

bool beginForm(const char* id, float scale) {
    if (!ImGui::BeginTable(id, 4, ImGuiTableFlags_SizingFixedFit)) return false;
    for (int i = 0; i < 2; ++i) {
        ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, 190.0f * scale);
        ImGui::TableSetupColumn("field", ImGuiTableColumnFlags_WidthFixed, 170.0f * scale);
    }
    return true;
}

// The label of the next field, in the next free cell pair; leaves the cursor in the field's cell.
void label(const char* text, const char* tip) {
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", text);
    ImGui::SetItemTooltip("%s", tip);
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
}

void intField(AppState& s, const char* text, const char* tip, int* value) {
    label(text, tip);
    ImGui::PushID(text);
    ImGui::InputInt("##f", value, 0, 0);
    ImGui::SetItemTooltip("%s", tip);
    typed(s);
    ImGui::PopID();
}

void doubleField(AppState& s, const char* text, const char* tip, double* value, const char* fmt = "%.2f") {
    label(text, tip);
    ImGui::PushID(text);
    ImGui::InputDouble("##f", value, 0.0, 0.0, fmt);
    ImGui::SetItemTooltip("%s", tip);
    typed(s);
    ImGui::PopID();
}

void textField(AppState& s, const char* text, const char* tip, std::string* value) {
    label(text, tip);
    ImGui::PushID(text);
    char buffer[128];
    std::snprintf(buffer, sizeof buffer, "%s", value->c_str());
    if (ImGui::InputText("##f", buffer, sizeof buffer)) *value = buffer;
    ImGui::SetItemTooltip("%s", tip);
    typed(s);
    ImGui::PopID();
}

void boolField(AppState& s, const char* text, const char* tip, bool* value) {
    label(text, tip);
    ImGui::PushID(text);
    if (ImGui::Checkbox("##f", value)) commit(s);
    ImGui::SetItemTooltip("%s", tip);
    ImGui::PopID();
}

void lightField(AppState& s, const char* text, const char* tip, Light* value) {
    static const char* const names[3] = {"Low", "Medium", "High"};
    label(text, tip);
    ImGui::PushID(text);
    int index = std::clamp(int(*value), 0, 2);
    if (ImGui::Combo("##f", &index, names, 3)) {
        *value = Light(index);
        commit(s);
    }
    ImGui::SetItemTooltip("%s", tip);
    ImGui::PopID();
}

void cropField(AppState& s, const char* text, const char* tip, int* cropId) {
    label(text, tip);
    ImGui::PushID(text);
    const std::vector<Crop>& crops = s.scenario.crops;
    const bool known = *cropId >= 0 && *cropId < int(crops.size());
    if (ImGui::BeginCombo("##f", known ? crops[size_t(*cropId)].name.c_str() : "?")) {
        for (int c = 0; c < int(crops.size()); ++c)
            if (ImGui::Selectable(crops[size_t(c)].name.c_str(), c == *cropId)) {
                *cropId = c;
                commit(s);
                break;   // commit may have replaced the scenario
            }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", tip);
    ImGui::PopID();
}

// The crop's usual sales: a typed value is held until the person leaves the field, because scaling the history at every keystroke
// would flatten it on the way through "0".
void salesField(AppState& s, int crop) {
    static int heldCrop = -1;
    static double held = 0;
    const char* tip = "How many kilos the market usually buys in a week, on average over the sales history. Changing it scales the "
                      "whole history, so the forecast keeps the crop's ups and downs.";
    label("Usual sales a week (kg)", tip);
    double kg = heldCrop == crop ? held : usualSales(s.scenario, crop);
    ImGui::InputDouble("##sales", &kg, 0.0, 0.0, "%.2f");
    ImGui::SetItemTooltip("%s", tip);
    if (ImGui::IsItemActive()) heldCrop = crop, held = kg;
    if (ImGui::IsItemDeactivated()) {
        heldCrop = -1;
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            setUsualSales(s.scenario, crop, kg);
            commit(s);
        }
    }
}

void group(const char* title) { sectionTitle(title); }

// ---- a list: a header with explanations, one selectable row per item ----

struct Column { const char* name; const char* tip; float width; };

bool beginList(const char* id, const std::vector<Column>& columns, float scale) {
    if (!ImGui::BeginTable(id, int(columns.size()), ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX)) return false;
    for (const Column& c : columns) ImGui::TableSetupColumn(c.name, ImGuiTableColumnFlags_WidthFixed, c.width * scale);
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    for (int i = 0; i < int(columns.size()); ++i) {
        ImGui::TableSetColumnIndex(i);
        ImGui::TableHeader(columns[size_t(i)].name);
        ImGui::SetItemTooltip("%s", columns[size_t(i)].tip);
    }
    return true;
}

// Starts row i of a list; the whole row selects it.
void listRow(int i, int* selected) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::PushID(i);
    if (ImGui::Selectable("##row", i == *selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) *selected = i;
    ImGui::PopID();
    ImGui::SameLine();
}

void rightCell(const std::string& text) {
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", text.c_str());
}

enum Action { None, Add, Copy, Remove };

// The list card and the form card side by side. list draws the rows; form draws the fields of the selected item. Returns the button
// pressed, for the caller to apply after both cards are drawn.
template <class List, class Form>
Action listAndForm(AppState& s, const char* noun, int count, int* selected, const char* addLabel, List list, Form form) {
    Action action = None;
    *selected = std::clamp(*selected, 0, std::max(0, count - 1));
    beginCard("list", 440.0f * s.scale);
    if (ImGui::Button(addLabel)) action = Add;
    ImGui::Spacing();
    list();
    endCard();
    ImGui::SameLine();
    beginCard("form", 0);
    if (count == 0) {
        ImGui::TextDisabled("No %s yet. Press \"%s\".", noun, addLabel);
    } else {
        if (ImGui::Button("Copy")) action = Copy;
        ImGui::SetItemTooltip("Add a copy of this %s at the end of the list.", noun);
        ImGui::SameLine();
        if (ImGui::Button("Remove")) action = Remove;
        form();
    }
    endCard();
    return action;
}

// ---- the sections ----

void cropsSection(AppState& s) {
    Scenario& sc = s.scenario;
    int& sel = s.dataRow[0];
    const Action action = listAndForm(s, "crop", int(sc.crops.size()), &sel, "+ Add a crop",
        [&] {
            if (!beginList("crops", {{"Crop", "The crop's name; click a row to edit it.", 150},
                                     {"Weeks", "Weeks from planting to harvest.", 60},
                                     {"PKR/kg", "The price a kilo sells for.", 70},
                                     {"kg/wk", "Usual sales: how many kilos the market buys in a week.", 70}}, s.scale))
                return;
            for (int i = 0; i < int(sc.crops.size()); ++i) {
                const Crop& c = sc.crops[size_t(i)];
                listRow(i, &sel);
                cropLabel(c.id, c.name, false);
                rightCell(format("%d", c.cycleWeeks));
                rightCell(thousands(c.pricePerKg, 0));
                rightCell(format("%.1f", usualSales(sc, i)));
            }
            ImGui::EndTable();
        },
        [&] {
            Crop& c = sc.crops[size_t(sel)];
            ImGui::SameLine();
            ImGui::TextDisabled("Removing a crop also removes its contracts and rules.");
            if (!beginForm("cropform", s.scale)) return;
            textField(s, "Name", "The crop's name. Every crop needs its own name.", &c.name);
            textField(s, "Kind", "A group for the crop, such as leafy, herb, microgreen or fruiting. For information only.", &c.category);
            ImGui::EndTable();

            group("Tray and size");
            if (!beginForm("size", s.scale)) return;
            intField(s, "Tray width (cm)", "The width of one tray of this crop.", &c.trayW);
            intField(s, "Tray depth (cm)", "The depth of one tray, front to back.", &c.trayD);
            intField(s, "Plant height (cm)", "How tall the grown plants stand, tray included. The shelf needs this much headroom plus the gap to the lamp.", &c.height);
            boolField(s, "Tray may be turned", "Whether the tray may be turned 90 degrees to fit a shelf better.", &c.canRotate);
            intField(s, "Seeds per tray", "Seeds or seedlings sown in one tray. Shown on My farm; the plan does not use it.", &c.seedsPerTray);
            ImGui::EndTable();

            group("Growing");
            if (!beginForm("grow", s.scale)) return;
            intField(s, "Weeks to grow", "Weeks from planting to harvest (1 to 104).", &c.cycleWeeks);
            intField(s, "Harvest window (weeks)", "A harvest may happen up to this many weeks before it is delivered; 0 means it must be picked in the week it is sold.", &c.harvestWindowWeeks);
            lightField(s, "Light at least", "The weakest light the crop accepts. It only goes on shelves with at least this much light.", &c.lightMin);
            lightField(s, "Light at most", "The strongest light the crop accepts.", &c.lightMax);
            doubleField(s, "Humidity from (%)", "The lowest air humidity the crop accepts. The shelf's humidity must lie in the crop's range.", &c.humidityMin, "%.0f");
            doubleField(s, "Humidity to (%)", "The highest air humidity the crop accepts.", &c.humidityMax, "%.0f");
            ImGui::EndTable();

            group("Each week, for one tray");
            if (!beginForm("week", s.scale)) return;
            doubleField(s, "Work (hours)", "Hours of work one tray needs each week. Counts against the weekly work limit.", &c.laborPerWeek);
            doubleField(s, "Water (L)", "Litres of water one tray uses each week.", &c.waterPerWeek, "%.1f");
            doubleField(s, "Plant food (L)", "Litres of nutrient solution one tray uses each week.", &c.nutrientPerWeek, "%.3f");
            doubleField(s, "Electricity (kWh)", "Electricity one tray's lamps and pumps use each week.", &c.energyPerWeek, "%.1f");
            ImGui::EndTable();

            group("Harvest and selling");
            if (!beginForm("sell", s.scale)) return;
            doubleField(s, "Harvest per tray (kg)", "Kilos one tray gives at each harvest.", &c.yieldKg);
            doubleField(s, "Price (PKR per kg)", "What a kilo sells for.", &c.pricePerKg, "%.0f");
            doubleField(s, "Tray cost (PKR)", "Seeds and growing medium for one tray, paid at every planting.", &c.trayCost, "%.0f");
            doubleField(s, "Leftover share (0 to 1)", "The part of the price a kilo still fetches when the market wants no more (0.2 = 20%).", &c.salvageFraction);
            salesField(s, sel);
            ImGui::EndTable();
        });
    if (action == Add) { addCrop(sc); sel = int(sc.crops.size()) - 1; commit(s); }
    if (action == Copy) { copyCrop(sc, sel); sel = int(sc.crops.size()) - 1; commit(s); }
    if (action == Remove) { removeCrop(sc, sel); commit(s); }
}

void shelvesSection(AppState& s) {
    Scenario& sc = s.scenario;
    int& sel = s.dataRow[1];
    const Action action = listAndForm(s, "shelf", int(sc.shelves.size()), &sel, "+ Add a shelf",
        [&] {
            if (!beginList("shelves", {{"Shelf", "The shelf's name; click a row to edit it.", 150},
                                       {"Rack", "The rack the shelf belongs to.", 50},
                                       {"Level", "Its level in the rack; 0 is the bottom.", 50},
                                       {"Size cm", "Width x depth.", 90}}, s.scale))
                return;
            for (int i = 0; i < int(sc.shelves.size()); ++i) {
                const Shelf& sh = sc.shelves[size_t(i)];
                listRow(i, &sel);
                ImGui::TextUnformatted(sh.name.c_str());
                rightCell(format("%d", sh.rack + 1));
                rightCell(format("%d", sh.level));
                rightCell(format("%d x %d", sh.width, sh.depth));
            }
            ImGui::EndTable();
        },
        [&] {
            Shelf& sh = sc.shelves[size_t(sel)];
            if (!beginForm("shelfform", s.scale)) return;
            textField(s, "Name", "The shelf's name, such as R1-L2 (rack 1, level 2). Every shelf needs its own name.", &sh.name);
            int rack = sh.rack + 1;   // shown from 1, as everywhere else in the app
            intField(s, "Rack (1 to 100)", "The rack the shelf stands in. Shelves with the same rack number are drawn as one rack.", &rack);
            sh.rack = rack - 1;
            intField(s, "Level", "The shelf's level in its rack: 0 is the bottom shelf.", &sh.level);
            ImGui::EndTable();
            group("Space");
            if (!beginForm("space", s.scale)) return;
            intField(s, "Width (cm)", "The shelf's usable width.", &sh.width);
            intField(s, "Depth (cm)", "The shelf's usable depth, front to back.", &sh.depth);
            intField(s, "Headroom (cm)", "Free height above the shelf, up to the lamp. A crop fits when its height plus the lamp gap is no more than this.", &sh.clearance);
            ImGui::EndTable();
            group("Conditions");
            if (!beginForm("cond", s.scale)) return;
            lightField(s, "Light", "How strong the shelf's lamps are.", &sh.light);
            doubleField(s, "Humidity (%)", "The air humidity at this shelf.", &sh.humidity, "%.0f");
            ImGui::EndTable();
        });
    if (action == Add) { addShelf(sc); sel = int(sc.shelves.size()) - 1; commit(s); }
    if (action == Copy) { copyShelf(sc, sel); sel = int(sc.shelves.size()) - 1; commit(s); }
    if (action == Remove) { removeShelf(sc, sel); commit(s); }
}

void contractsSection(AppState& s) {
    Scenario& sc = s.scenario;
    int& sel = s.dataRow[2];
    const Action action = listAndForm(s, "contract", int(sc.contracts.size()), &sel, "+ Add a contract",
        [&] {
            if (!beginList("contracts", {{"Customer", "Who the contract is with; click a row to edit it.", 170},
                                         {"Crop", "The crop the customer buys.", 120},
                                         {"kg/wk", "Kilos promised every week.", 60}}, s.scale))
                return;
            for (int i = 0; i < int(sc.contracts.size()); ++i) {
                const Contract& k = sc.contracts[size_t(i)];
                listRow(i, &sel);
                ImGui::TextUnformatted(k.customer.c_str());
                rightCell(k.cropId >= 0 && k.cropId < int(sc.crops.size()) ? sc.crops[size_t(k.cropId)].name : "?");
                rightCell(format("%.1f", k.kgPerWeek));
            }
            ImGui::EndTable();
        },
        [&] {
            Contract& k = sc.contracts[size_t(sel)];
            if (!beginForm("contractform", s.scale)) return;
            textField(s, "Customer", "Who the contract is with.", &k.customer);
            cropField(s, "Crop", "The crop the customer buys.", &k.cropId);
            doubleField(s, "Kilos every week", "How many kilos must be delivered every week of the contract.", &k.kgPerWeek);
            doubleField(s, "Penalty (PKR per kg)", "What each kilo that is not delivered costs.", &k.penaltyPerKg, "%.0f");
            intField(s, "From week", "The first week of deliveries (week 0 is the first week of the plan).", &k.startWeek);
            intField(s, "To week", "The last week of deliveries, included. 9999 means the contract does not end.", &k.endWeek);
            ImGui::EndTable();
        });
    auto nextId = [&] { int id = 0; for (const Contract& k : sc.contracts) id = std::max(id, k.id + 1); return id; };
    if (action == Add) {
        Contract k;
        k.id = nextId();
        k.customer = "New customer";
        k.kgPerWeek = 1;
        sc.contracts.push_back(k);
        sel = int(sc.contracts.size()) - 1;
        commit(s);
    }
    if (action == Copy) {
        Contract k = sc.contracts[size_t(sel)];
        k.id = nextId();
        sc.contracts.push_back(k);
        sel = int(sc.contracts.size()) - 1;
        commit(s);
    }
    if (action == Remove) { sc.contracts.erase(sc.contracts.begin() + sel); commit(s); }
}

void rulesSection(AppState& s) {
    Scenario& sc = s.scenario;
    int& sel = s.dataRow[3];
    const Action action = listAndForm(s, "rule", int(sc.conflicts.size()), &sel, "+ Add a rule",
        [&] {
            if (!beginList("rules", {{"Crop", "One crop of the pair; click a row to edit it.", 150},
                                     {"may not share with", "The other crop: the two never go on the same shelf.", 160}}, s.scale))
                return;
            auto cropName = [&](int id) { return id >= 0 && id < int(sc.crops.size()) ? sc.crops[size_t(id)].name : std::string("?"); };
            for (int i = 0; i < int(sc.conflicts.size()); ++i) {
                const ConflictPair& p = sc.conflicts[size_t(i)];
                listRow(i, &sel);
                ImGui::TextUnformatted(cropName(p.a).c_str());
                rightCell(cropName(p.b));
            }
            ImGui::EndTable();
        },
        [&] {
            ConflictPair& p = sc.conflicts[size_t(sel)];
            if (!beginForm("ruleform", s.scale)) return;
            cropField(s, "Crop", "One crop of the pair.", &p.a);
            cropField(s, "May not share a shelf with", "The other crop. Rules set here come on top of the ones the planner finds itself (light, humidity, very different heights).", &p.b);
            textField(s, "Why", "The reason, for your notes.", &p.reason);
            ImGui::EndTable();
        });
    if (action == Add && sc.crops.size() >= 2) { sc.conflicts.push_back({0, 1, "set by hand"}); sel = int(sc.conflicts.size()) - 1; commit(s); }
    if (action == Add && sc.crops.size() < 2) setStatus(s, "A rule needs at least two crops.", true);
    if (action == Copy) { sc.conflicts.push_back(sc.conflicts[size_t(sel)]); sel = int(sc.conflicts.size()) - 1; commit(s); }
    if (action == Remove) { sc.conflicts.erase(sc.conflicts.begin() + sel); commit(s); }
}

void settingsSection(AppState& s) {
    Scenario& sc = s.scenario;
    beginCard("settings", 0);
    ImGui::TextDisabled("The weekly limits and the weeks to plan are in the left panel.");
    if (beginForm("farm", s.scale)) {
        textField(s, "Farm name", "A name for this farm, shown in the left panel.", &sc.name);
        ImGui::EndTable();
    }
    group("Running costs");
    if (beginForm("costs", s.scale)) {
        doubleField(s, "Work (PKR per hour)", "What an hour of work costs. Turns a tray's weekly work into rupees.", &sc.unitCost.labor);
        doubleField(s, "Water (PKR per litre)", "What a litre of water costs.", &sc.unitCost.water);
        doubleField(s, "Plant food (PKR per litre)", "What a litre of nutrient solution costs.", &sc.unitCost.nutrient);
        doubleField(s, "Electricity (PKR per kWh)", "What a kWh of electricity costs.", &sc.unitCost.energy);
        ImGui::EndTable();
    }
    group("Planning rules");
    if (beginForm("rules", s.scale)) {
        intField(s, "Gap to the lamp (cm)", "Free space a shelf needs between the top of the plants and the lamp.", &sc.lightGapCm);
        doubleField(s, "Height ratio limit", "Two crops may not share a shelf when the taller is at least this many times the shorter (more than 1).", &sc.heightRatioLimit);
        intField(s, "Season length (weeks)", "The length of the yearly sales pattern the forecast looks for; 52 is a year.", &sc.seasonLength);
        ImGui::EndTable();
    }
    endCard();
}

}  // namespace

void drawData(AppState& s) {
    const int frame = ImGui::GetFrameCount();
    const bool editing = editingFrame >= frame - 1;
    if (pending && !editing) commit(s);   // the person left the tab while typing: check that edit now
    if (!editing) lastGood = s.scenario;
    const Scenario& sc = s.scenario;
    const std::string names[5] = {format("Crops (%zu)", sc.crops.size()), format("Shelves (%zu)", sc.shelves.size()),
                                  format("Contracts (%zu)", sc.contracts.size()), format("Crop rules (%zu)", sc.conflicts.size()), "Farm settings"};
    const char* const labels[5] = {names[0].c_str(), names[1].c_str(), names[2].c_str(), names[3].c_str(), names[4].c_str()};
    ImGui::BeginDisabled(s.optimizing);   // Optimize plans a copy and applies its result when done
    const int clicked = pillNav(labels, 5, s.dataSection);
    if (clicked >= 0) s.dataSection = clicked;
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Change a value and leave the field: the farm is planned again. Hover a name to see what it means.");
    ImGui::Spacing();
    switch (s.dataSection) {
        case 0: cropsSection(s); break;
        case 1: shelvesSection(s); break;
        case 2: contractsSection(s); break;
        case 3: rulesSection(s); break;
        default: settingsSection(s); break;
    }
    ImGui::EndDisabled();
}
