#include "pipeline.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <stdexcept>
#include <string>

#include "json_io.h"

namespace {

using Clock = std::chrono::steady_clock;

double secondsSince(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

// A number with the given digits after the point, for the warning texts.
std::string number(double value, int digits) {
    char text[64];
    std::snprintf(text, sizeof text, "%.*f", digits, value);
    return text;
}

// ---- steps 1 to 5 -----------------------------------------------------------------------------------------------

// Step 1: a scenario that validateScenario reports on is refused, with the first problems in the message.
void checkScenario(const Scenario& scenario) {
    const std::vector<std::string> problems = validateScenario(scenario);
    if (problems.empty()) return;
    std::string message = "invalid scenario:";
    for (size_t i = 0; i < problems.size() && i < 5; ++i) message += "\n  " + problems[i];
    if (problems.size() > 5) message += "\n  ... and " + std::to_string(problems.size() - 5) + " more";
    throw std::invalid_argument(message);
}

// Step 2: every crop forecast over the longest delivery window the plan can influence, H = T - 1 + the longest cycle.
std::vector<ForecastResult> forecastAll(const Scenario& scenario, ForecastMethod method) {
    int longest = 0;
    for (const Crop& crop : scenario.crops) longest = std::max(longest, crop.cycleWeeks);
    const int horizon = scenario.horizonWeeks - 1 + longest;
    std::vector<ForecastResult> forecasts;
    for (const Crop& crop : scenario.crops)
        forecasts.push_back(forecastSeries(scenario.orderHistory[crop.id], scenario.seasonLength, horizon, method));
    return forecasts;
}

// Step 4: lots, contract slots, demand and penalty per week of every crop.
std::vector<CropDemand> demandAll(const Scenario& scenario, const std::vector<ForecastResult>& forecasts) {
    std::vector<CropDemand> demand;
    for (const Crop& crop : scenario.crops) demand.push_back(buildCropDemand(scenario, crop.id, forecasts[crop.id].forecast));
    return demand;
}

// The colour classes of a conflict graph and how many each algorithm needs.
ColourCounts colourAll(const std::vector<std::vector<int>>& adjacency) {
    auto count = [](const std::vector<int>& colours) { return colours.empty() ? 0 : *std::max_element(colours.begin(), colours.end()) + 1; };
    ColourCounts counts;
    counts.welshPowell = count(colourWelshPowell(adjacency));
    counts.dsatur = count(colourDsatur(adjacency));
    const ExactColouring exact = colourExact(adjacency);
    counts.exact = exact.colours;
    counts.exactProven = exact.proven;
    counts.exactNodes = exact.nodes;
    return counts;
}

// Step 5: the chosen knapsack algorithm on the problem.
KnapsackResult solveSelection(const KnapsackProblem& problem, KnapsackAlgo algo, const PlanOptions& options) {
    if (algo == KnapsackAlgo::Greedy) return solveGreedy(problem);
    if (algo == KnapsackAlgo::Dp) return solveDp(problem, kFarmDpUnit, options.dpMaxStates);
    return solveBranchAndBound(problem, options.bnbNodeLimit, options.bnbTimeLimitSeconds);
}

// ---- steps 6 and 7 ----------------------------------------------------------------------------------------------

PackResult runPacker(PackAlgo algo, const std::vector<Tray>& trays, const Scenario& scenario, const ConstraintModel& constraints,
                     const CropValues& values, const GaParams& ga) {
    if (algo == PackAlgo::FirstFitDecreasing) return packFirstFitDecreasing(trays, scenario, constraints, values);
    if (algo == PackAlgo::BestFitDecreasing) return packBestFitDecreasing(trays, scenario, constraints, values);
    return packGenetic(trays, scenario, constraints, values, ga);
}

// Trays per crop in a layout.
std::vector<int> countPlaced(const PackState& layout, size_t crops) {
    std::vector<int> count(crops, 0);
    for (const Placement& p : layout.placements) ++count[p.cropId];
    return count;
}

// Step 7, refill: spend what is left of the budgets on further trays that verifiably fit. The copies are taken in the
// greedy's order, one scan; a crop whose next tray finds no place is full, because the layout only ever fills up. The new
// trays get ids from 1 000 000. Returns the number of trays added. Time O(N log N + N S (C + R)).
int refillLayout(PackState& layout, const KnapsackProblem& problem, const Scenario& scenario, const ConstraintModel& constraints,
                 FitPolicy policy) {
    const size_t crops = scenario.crops.size();
    std::vector<int> placed = countPlaced(layout, crops);
    std::array<double, kResources> remaining = problem.capacity;
    for (const KnapsackGroup& group : problem.groups)
        for (int r = 0; r < kResources; ++r) remaining[r] -= placed[group.cropId] * group.weight[r];

    std::vector<char> full(crops, 0);
    int nextId = 1000000, added = 0;
    for (const RankedCopy& copy : rankCopies(problem)) {
        const KnapsackGroup& group = problem.groups[copy.group];
        const int crop = group.cropId;
        if (full[crop] || copy.k != placed[crop] + 1) continue;
        bool fits = true;
        for (int r = 0; r < kResources; ++r)
            if (problem.active[r] && group.weight[r] > remaining[r] + EPS) fits = false;
        if (!fits) continue;
        if (placeOne(layout, {nextId, crop}, scenario, constraints, policy)) {
            ++nextId;
            ++placed[crop];
            ++added;
            for (int r = 0; r < kResources; ++r) remaining[r] -= group.weight[r];
        } else {
            full[crop] = 1;
        }
    }
    return added;
}

// ---- step 10 ----------------------------------------------------------------------------------------------------

// Every crop scheduled with as many slots as it has trays. A crop without lots gets an empty schedule, so its trays show as idle.
std::vector<CropSchedule> scheduleAll(const Scenario& scenario, const std::vector<CropDemand>& demand, const std::vector<int>& slots,
                                      SchedAlgo algo, int lookaheadWeeks) {
    std::vector<CropSchedule> schedules;
    for (const Crop& crop : scenario.crops) {
        CropSchedule s = scheduleCrop(demand[crop.id].lots, slots[crop.id], crop.cycleWeeks, scenario.horizonWeeks, algo, lookaheadWeeks);
        s.cropId = crop.id;
        for (Batch& batch : s.batches) batch.cropId = crop.id;
        schedules.push_back(std::move(s));
    }
    return schedules;
}

// The totals of plan 12.4 over a set of schedules.
struct ScheduleTotals {
    int hardTotal = 0, hardOnTime = 0, softTotal = 0, softServed = 0, idleSlotWeeks = 0;
    double revenue = 0, penalties = 0;
};
ScheduleTotals totalsOf(const std::vector<CropSchedule>& schedules) {
    ScheduleTotals t;
    for (const CropSchedule& s : schedules) {
        t.hardTotal += s.hardTotal;
        t.hardOnTime += s.hardOnTime;
        t.softTotal += s.softTotal;
        t.softServed += s.softServed;
        t.idleSlotWeeks += s.idleSlotWeeks;
        t.revenue += s.revenue;
        t.penalties += s.penalties;
    }
    return t;
}

// ---- warnings (plan 12.3) ---------------------------------------------------------------------------------------

// Why a crop has no compatible shelf: on how many shelves each check fails.
std::string failedChecks(const ConstraintModel& constraints, int crop, size_t shelves) {
    int clearance = 0, light = 0, humidity = 0, footprint = 0;
    for (size_t s = 0; s < shelves; ++s) {
        const unsigned char why = constraints.whyNot[crop][s];
        clearance += (why & Clearance) ? 1 : 0;
        light += (why & LightMismatch) ? 1 : 0;
        humidity += (why & HumidityMismatch) ? 1 : 0;
        footprint += (why & Footprint) ? 1 : 0;
    }
    std::string text;
    auto add = [&](int count, const char* check) {
        if (count == 0) return;
        text += (text.empty() ? "" : ", ") + std::string(check) + " fails on " + std::to_string(count) + " of " + std::to_string(shelves);
    };
    add(clearance, "clearance");
    add(light, "light");
    add(humidity, "humidity");
    add(footprint, "footprint");
    return text;
}

}  // namespace

const char* name(ForecastMethod method) {
    switch (method) {
        case ForecastMethod::Auto: return "automatic";
        case ForecastMethod::SeasonalNaive: return "seasonal naive";
        case ForecastMethod::MovingAverage: return "moving average";
        case ForecastMethod::Ses: return "simple exponential smoothing";
        case ForecastMethod::HoltWinters: return "Holt-Winters";
    }
    return "?";
}

const char* name(KnapsackAlgo algo) {
    switch (algo) {
        case KnapsackAlgo::Greedy: return "greedy";
        case KnapsackAlgo::Dp: return "dynamic programming";
        case KnapsackAlgo::BranchAndBound: return "branch and bound";
    }
    return "?";
}

const char* name(PackAlgo algo) {
    switch (algo) {
        case PackAlgo::FirstFitDecreasing: return "First-Fit Decreasing";
        case PackAlgo::BestFitDecreasing: return "Best-Fit Decreasing";
        case PackAlgo::Genetic: return "Genetic algorithm";
    }
    return "?";
}

const char* name(SchedAlgo algo) {
    switch (algo) {
        case SchedAlgo::Edf: return "EDF";
        case SchedAlgo::EdfLookahead: return "EDF with lookahead";
        case SchedAlgo::Exact: return "exact";
    }
    return "?";
}

PlanResult runPipeline(const Scenario& scenario, const PlanOptions& options) {
    const auto begin = Clock::now();
    PlanResult result;
    auto stage = [&](const char* label, Clock::time_point since) { result.stageSeconds.push_back({label, secondsSince(since)}); };

    checkScenario(scenario);                                                       // step 1
    const size_t crops = scenario.crops.size(), shelves = scenario.shelves.size();
    result.scenarioName = scenario.name;
    for (const Crop& crop : scenario.crops) result.cropNames.push_back(crop.name);
    result.options = options;

    auto since = Clock::now();
    result.forecast = forecastAll(scenario, options.forecast);                     // step 2
    stage("forecast", since);

    since = Clock::now();
    result.constraints = buildConstraints(scenario);                               // step 3
    result.colours = colourAll(result.constraints.adjacency);
    stage("constraints", since);

    since = Clock::now();
    result.demand = demandAll(scenario, result.forecast);                          // step 4
    stage("lots", since);

    since = Clock::now();                                                          // step 5
    result.problem = buildKnapsackProblem(scenario, result.demand, result.constraints, options.activeResource);
    result.knapsack = solveSelection(result.problem, options.knapsack, options);
    result.selected = countsByCrop(result.problem, result.knapsack.count, crops);
    stage("knapsack", since);

    since = Clock::now();                                                          // step 6
    const CropValues values = valuesByCrop(result.problem, crops);
    result.pack = runPacker(options.packer, traysForCounts(result.selected), scenario, result.constraints, values, options.ga);
    result.layout = result.pack.state;
    stage("packing", since);

    since = Clock::now();                                                          // step 7
    if (options.refill) {
        const FitPolicy policy = options.packer == PackAlgo::BestFitDecreasing ? FitPolicy::BestFit : FitPolicy::FirstFit;   // the genetic packer refills with First-Fit
        result.refilled = refillLayout(result.layout, result.problem, scenario, result.constraints, policy);
    }
    stage("refill", since);

    result.finalCount = countPlaced(result.layout, crops);                         // step 8
    const double planValue = packFitness(result.layout, scenario, values).placedValue;

    since = Clock::now();
    const std::vector<std::string> bugs = validatePacking(result.layout, scenario, result.constraints);   // step 9
    result.schedules = scheduleAll(scenario, result.demand, result.finalCount, options.scheduler, options.lookaheadWeeks);   // step 10
    stage("schedule", since);

    // Step 11: the weekly resource profile, from the batches that are running in each week.
    result.weeklyUse.assign(scenario.horizonWeeks, std::array<double, 4>{{0, 0, 0, 0}});
    for (const CropSchedule& s : result.schedules) {
        const Crop& crop = scenario.crops[s.cropId];
        const std::array<double, 4> rate = {crop.laborPerWeek, crop.waterPerWeek, crop.nutrientPerWeek, crop.energyPerWeek};
        for (const Batch& batch : s.batches)
            for (int t = batch.start; t < batch.end && t < scenario.horizonWeeks; ++t)
                for (int r = 0; r < 4; ++r) result.weeklyUse[t][r] += rate[r];
    }

    // The selection table and the headline numbers (plan 12.4).
    PlanMetrics& m = result.metrics;
    m.relaxedOptimum = result.knapsack.value;
    m.planValue = planValue;
    m.planShare = m.relaxedOptimum > 0 ? planValue / m.relaxedOptimum : 0.0;
    double bonus = 0;
    result.rows.assign(crops, CropPlan());
    for (const Crop& crop : scenario.crops) {
        CropPlan& row = result.rows[crop.id];
        const CropDemand& market = result.demand[crop.id];
        row.selected = result.selected[crop.id];
        row.trays = result.finalCount[crop.id];
        row.area = static_cast<long long>(row.trays) * crop.trayW * crop.trayD;
        row.weeklyKg = row.trays * crop.yieldKg / crop.cycleWeeks;
        row.demandKg = market.demand;
        for (int k = 0; k < row.trays && k < int(values[crop.id].size()); ++k) row.value += values[crop.id][k];
        row.use = {row.trays * crop.laborPerWeek, row.trays * crop.waterPerWeek, row.trays * crop.nutrientPerWeek,
                   row.trays * crop.energyPerWeek, static_cast<double>(row.area)};
        if (market.contractSlots > 0) bonus += std::min(row.trays, market.contractSlots) * market.penaltyPerWeek / market.contractSlots;
    }
    m.expectedWeeklyProfit = planValue - bonus;
    for (int r = 0; r < kResources; ++r) {
        double used = 0;
        for (const CropPlan& row : result.rows) used += row.use[r];
        m.budgetUse[r] = result.problem.capacity[r] > 0 ? used / result.problem.capacity[r] : 0.0;
    }
    std::vector<long long> shelfArea(shelves, 0);
    for (const Placement& p : result.layout.placements) {
        m.placedArea += static_cast<long long>(p.w) * p.d;
        shelfArea[p.shelfId] += static_cast<long long>(p.w) * p.d;
    }
    for (size_t s = 0; s < shelves; ++s) {
        const long long area = static_cast<long long>(scenario.shelves[s].width) * scenario.shelves[s].depth;
        m.totalShelfArea += area;
        if (shelfArea[s] > 0) m.usedShelfArea += area;
    }
    m.spaceUtilisation = m.totalShelfArea > 0 ? double(m.placedArea) / m.totalShelfArea : 0.0;
    m.spaceUtilisationOfUsed = m.usedShelfArea > 0 ? double(m.placedArea) / m.usedShelfArea : 0.0;
    const ScheduleTotals totals = totalsOf(result.schedules);
    m.hardTotal = totals.hardTotal;
    m.hardOnTime = totals.hardOnTime;
    m.softTotal = totals.softTotal;
    m.softServed = totals.softServed;
    m.idleSlotWeeks = totals.idleSlotWeeks;
    m.contractReliability = totals.hardTotal > 0 ? double(totals.hardOnTime) / totals.hardTotal : 1.0;
    m.spotService = totals.softTotal > 0 ? double(totals.softServed) / totals.softTotal : 1.0;
    m.revenue = totals.revenue;
    m.penalties = totals.penalties;
    m.net = totals.revenue - totals.penalties;

    // Warnings, in the order of the stages.
    std::vector<std::string>& warnings = result.warnings;
    for (const Crop& crop : scenario.crops)
        if (options.forecast != ForecastMethod::Auto && result.forecast[crop.id].chosen != options.forecast)
            warnings.push_back(std::string("the forced forecast method ") + name(options.forecast) + " was unavailable for crop " + crop.name + "; " +
                               name(result.forecast[crop.id].chosen) + " was used");
    for (const Crop& crop : scenario.crops) {
        const std::vector<char>& row = result.constraints.compat[crop.id];
        if (std::find(row.begin(), row.end(), char(1)) == row.end())
            warnings.push_back("crop " + crop.name + " has no compatible shelf: " + failedChecks(result.constraints, crop.id, shelves));
    }
    if (options.knapsack == KnapsackAlgo::BranchAndBound && !result.knapsack.provenOptimal) {
        const double bound = result.knapsack.upperBound;
        const double gap = bound > 0 ? (bound - result.knapsack.value) / bound : 0.0;
        warnings.push_back("branch and bound stopped at its limit; the plan is within " + number(100 * gap, 2) + "% of the bound " + number(bound, 1));
    }
    if (options.knapsack == KnapsackAlgo::Dp && !result.knapsack.note.empty())
        warnings.push_back("the DP grid was coarsened, so its result is approximate (" + result.knapsack.note + ")");
    for (const Crop& crop : scenario.crops) {
        const int dropped = result.selected[crop.id] - result.finalCount[crop.id];
        if (dropped > 0)
            warnings.push_back(std::to_string(dropped) + " tray" + (dropped == 1 ? "" : "s") + " of crop " + crop.name + " did not fit and " + (dropped == 1 ? "was" : "were") + " dropped");
    }
    for (const Crop& crop : scenario.crops) {
        const CropDemand& market = result.demand[crop.id];
        if (market.contractSlots > result.finalCount[crop.id])
            warnings.push_back("crop " + crop.name + " has a contract that needs " + std::to_string(market.contractSlots) + " slots but the plan gives it " +
                               std::to_string(result.finalCount[crop.id]));
    }
    {   // the selected crops need one shelf per colour class at least; if there are fewer shelves, trays are dropped
        std::vector<int> planted;
        for (const Crop& crop : scenario.crops)
            if (result.selected[crop.id] > 0) planted.push_back(crop.id);
        std::vector<int> position(crops, -1);
        for (size_t i = 0; i < planted.size(); ++i) position[planted[i]] = int(i);
        std::vector<std::vector<int>> induced(planted.size());
        for (size_t i = 0; i < planted.size(); ++i)
            for (int other : result.constraints.adjacency[planted[i]])
                if (position[other] >= 0) induced[i].push_back(position[other]);
        const ExactColouring need = colourExact(induced);
        if (need.colours > int(shelves))
            warnings.push_back("the selected crops need " + std::to_string(need.colours) + " colour groups but there are only " + std::to_string(shelves) + " shelves");
    }
    for (const CropSchedule& s : result.schedules)
        if (!s.note.empty()) warnings.push_back("the exact scheduler was skipped for crop " + scenario.crops[s.cropId].name + ": " + s.note);
    for (const std::string& bug : bugs) warnings.push_back("BUG in the packing, please report: " + bug);

    result.totalSeconds = secondsSince(begin);
    return result;
}

// ---- compareAll -------------------------------------------------------------------------------------------------

CompareTable compareAll(const Scenario& scenario, const PlanOptions& options, const CompareProgress& progress) {
    checkScenario(scenario);
    if (progress) progress(CompareTable(), "Sales forecast: every method on the order history");
    const size_t crops = scenario.crops.size();
    const std::vector<ForecastResult> forecasts = forecastAll(scenario, options.forecast);
    const ConstraintModel constraints = buildConstraints(scenario);
    const std::vector<CropDemand> demand = demandAll(scenario, forecasts);
    const KnapsackProblem problem = buildKnapsackProblem(scenario, demand, constraints, options.activeResource);
    const CropValues values = valuesByCrop(problem, crops);
    auto milliseconds = [](Clock::time_point since) { return 1000.0 * secondsSince(since); };
    CompareTable table;
    // Hands the table so far, with the stage still being filled, to progress.
    auto report = [&](const CompareStage& open, const std::string& runningNow) {
        if (!progress) return;
        CompareTable soFar = table;
        soFar.stages.push_back(open);
        progress(soFar, runningNow);
    };

    {   // forecast: hold-out errors per method, averaged over the crops where the method could be fitted
        CompareStage stage{"Forecast", {"crops scored", "MAE", "RMSE", "sMAPE %", "chosen for crops"}, {}};
        for (int m = 1; m <= 4; ++m) {
            double mae = 0, rmse = 0, smape = 0;
            int scored = 0, chosen = 0;
            for (const ForecastResult& f : forecasts) {
                const ForecastErrors& e = f.holdout[m - 1];
                if (e.available) { ++scored; mae += e.mae; rmse += e.rmse; smape += e.smape; }
                if (int(f.chosen) == m) ++chosen;
            }
            const double n = scored > 0 ? scored : 1;
            stage.rows.push_back({name(static_cast<ForecastMethod>(m)), {double(scored), mae / n, rmse / n, smape / n, double(chosen)}, ""});
            report(stage, "");
        }
        table.stages.push_back(stage);
    }
    {   // colouring of the conflict graph
        CompareStage stage{"Colouring", {"colour groups", "proven", "nodes", "ms"}, {}};
        report(stage, "Colouring: Welsh-Powell");
        auto since = Clock::now();
        const std::vector<int> wp = colourWelshPowell(constraints.adjacency);
        stage.rows.push_back({"Welsh-Powell", {double(*std::max_element(wp.begin(), wp.end()) + 1), 0, 0, milliseconds(since)}, "a heuristic"});
        report(stage, "Colouring: DSATUR");
        since = Clock::now();
        const std::vector<int> ds = colourDsatur(constraints.adjacency);
        stage.rows.push_back({"DSATUR", {double(*std::max_element(ds.begin(), ds.end()) + 1), 0, 0, milliseconds(since)}, "a heuristic"});
        report(stage, "Colouring: exact");
        since = Clock::now();
        const ExactColouring exact = colourExact(constraints.adjacency);
        stage.rows.push_back({"exact", {double(exact.colours), exact.proven ? 1.0 : 0.0, double(exact.nodes), milliseconds(since)}, exact.proven ? "" : "node limit reached"});
        report(stage, "");
        table.stages.push_back(stage);
    }
    KnapsackResult bnb;
    {   // crop selection
        CompareStage stage{"Crop selection", {"value", "% of best", "bound", "nodes", "states", "proven", "ms"}, {}};
        KnapsackResult results[3];
        double ms[3];
        const KnapsackAlgo algos[3] = {KnapsackAlgo::Greedy, KnapsackAlgo::Dp, KnapsackAlgo::BranchAndBound};
        auto row = [&](int i, double best) {
            return CompareRow{name(algos[i]), {results[i].value, best > 0 ? 100 * results[i].value / best : 0.0, results[i].upperBound, double(results[i].nodes),
                                               double(results[i].states), results[i].provenOptimal ? 1.0 : 0.0, ms[i]}, results[i].note};
        };
        double bestSoFar = 0;
        for (int i = 0; i < 3; ++i) {
            report(stage, std::string("Crop selection: ") + name(algos[i]));
            const auto since = Clock::now();
            results[i] = solveSelection(problem, algos[i], options);
            ms[i] = milliseconds(since);
            bestSoFar = std::max(bestSoFar, results[i].value);
            if (!progress) continue;
            CompareStage partial = stage;   // "% of best" counts only the algorithms done so far
            for (int j = 0; j <= i; ++j) partial.rows.push_back(row(j, bestSoFar));
            report(partial, "");
        }
        const double best = std::max({results[0].value, results[1].value, results[2].value});
        for (int i = 0; i < 3; ++i) stage.rows.push_back(row(i, best));
        bnb = results[2];
        table.stages.push_back(stage);
    }
    const std::vector<int> selected = countsByCrop(problem, bnb.count, crops);
    const std::vector<Tray> trays = traysForCounts(selected);
    PackResult ffd;
    {   // packing, on the branch-and-bound selection, before any refill
        CompareStage stage{"Packing", {"trays", "placed", "value", "shelves used", "utilisation %", "ms"}, {}};
        const PackAlgo algos[3] = {PackAlgo::FirstFitDecreasing, PackAlgo::BestFitDecreasing, PackAlgo::Genetic};
        for (int i = 0; i < 3; ++i) {
            report(stage, std::string("Packing: ") + name(algos[i]));
            const auto since = Clock::now();
            PackResult r = runPacker(algos[i], trays, scenario, constraints, values, options.ga);
            const double ms = milliseconds(since);
            stage.rows.push_back({name(algos[i]), {double(trays.size()), double(r.state.placements.size()), r.placedValue, double(r.shelvesUsed),
                                                   r.totalShelfArea > 0 ? 100.0 * r.placedArea / r.totalShelfArea : 0.0, ms}, ""});
            report(stage, "");
            if (i == 0) ffd = std::move(r);
        }
        table.stages.push_back(stage);
    }
    {   // scheduling, on the First-Fit Decreasing plan of that selection after the refill
        PackState layout = ffd.state;
        if (options.refill) refillLayout(layout, problem, scenario, constraints, FitPolicy::FirstFit);
        const std::vector<int> finalCount = countPlaced(layout, crops);
        CompareStage stage{"Scheduling", {"hard on time", "hard lots", "soft served", "soft lots", "idle slot-weeks", "revenue", "penalties", "net", "ms"}, {}};
        const SchedAlgo algos[3] = {SchedAlgo::Edf, SchedAlgo::EdfLookahead, SchedAlgo::Exact};
        for (SchedAlgo algo : algos) {
            report(stage, std::string("Scheduling: ") + name(algo));
            const auto since = Clock::now();
            const std::vector<CropSchedule> schedules = scheduleAll(scenario, demand, finalCount, algo, options.lookaheadWeeks);
            const double ms = milliseconds(since);
            const ScheduleTotals t = totalsOf(schedules);
            int fallbacks = 0;
            for (const CropSchedule& s : schedules) fallbacks += s.note.empty() ? 0 : 1;
            stage.rows.push_back({name(algo), {double(t.hardOnTime), double(t.hardTotal), double(t.softServed), double(t.softTotal), double(t.idleSlotWeeks),
                                               t.revenue, t.penalties, t.revenue - t.penalties, ms},
                                  fallbacks > 0 ? std::to_string(fallbacks) + " crop(s) showed the lookahead schedule instead" : ""});
            report(stage, "");
        }
        table.stages.push_back(stage);
    }
    return table;
}

// ---- checkFarm ----------------------------------------------------------------------------------------------------

double trayWeekCost(const Crop& c, const Resources& cost) {
    return c.trayCost / c.cycleWeeks + c.laborPerWeek * cost.labor + c.waterPerWeek * cost.water + c.nutrientPerWeek * cost.nutrient +
           c.energyPerWeek * cost.energy;
}

namespace {

// 1234567.8 as "1,234,568"; small values keep decimals ("0.25").
std::string amount(double v) {
    char buffer[64];
    const double a = std::fabs(v);
    if (a < 10) {
        std::snprintf(buffer, sizeof buffer, "%.2f", v);
        return buffer;
    }
    std::snprintf(buffer, sizeof buffer, "%.0f", a);
    std::string digits = buffer, out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return (v < 0 ? "-" : "") + out;
}

// One field and the value beyond which it is far outside what a farm uses (about a hundred times the sample farm).
struct Limit { const char* what; const char* unit; double value, high; };

void tooHigh(std::vector<std::string>& warnings, const std::string& who, const Limit& l) {
    if (std::isfinite(l.value) && l.value <= l.high) return;
    warnings.push_back(who + l.what + " is very high (" + amount(l.value) + " " + l.unit + "; a farm uses up to about " + amount(l.high) + "). Check it.");
}

}  // namespace

FarmCheck checkFarm(const Scenario& s, const PlanResult& r) {
    FarmCheck check;
    std::vector<std::string>& w = check.warnings;
    const Resources& u = s.unitCost;

    // Values far beyond a real farm: usually a typing slip, and they make every other number meaningless.
    for (const Limit& l : {Limit{"the cost of an hour of work", "PKR", u.labor, 10000}, Limit{"the cost of a litre of water", "PKR", u.water, 50},
                           Limit{"the cost of a litre of plant food", "PKR", u.nutrient, 20000}, Limit{"the cost of a kWh of electricity", "PKR", u.energy, 1000},
                           Limit{"the weekly work limit", "hours", s.budget.labor, 5000}, Limit{"the weekly water limit", "L", s.budget.water, 1e6},
                           Limit{"the weekly plant food limit", "L", s.budget.nutrient, 1e5}, Limit{"the weekly electricity limit", "kWh", s.budget.energy, 1e6},
                           Limit{"the gap to the lamp", "cm", double(s.lightGapCm), 200}, Limit{"the height ratio limit", "times", s.heightRatioLimit, 50}})
        tooHigh(w, "The farm: ", l);
    const size_t history = s.orderHistory.empty() ? 0 : s.orderHistory[0].size();
    if (size_t(s.seasonLength) * 2 > history)
        w.push_back("The farm: the season length (" + std::to_string(s.seasonLength) + " weeks) is more than half the sales history (" + std::to_string(history) +
                    " weeks), so the forecast cannot learn the yearly pattern.");

    for (const Crop& c : s.crops) {
        const std::string who = c.name + ": ";
        double sales = 0;
        if (size_t(c.id) < s.orderHistory.size() && !s.orderHistory[size_t(c.id)].empty()) {
            for (double v : s.orderHistory[size_t(c.id)]) sales += v;
            sales /= double(s.orderHistory[size_t(c.id)].size());
        }
        for (const Limit& l : {Limit{"the tray width", "cm", double(c.trayW), 200}, Limit{"the tray depth", "cm", double(c.trayD), 200},
                               Limit{"the plant height", "cm", double(c.height), 250}, Limit{"the weeks to grow", "weeks", double(c.cycleWeeks), 52},
                               Limit{"the harvest window", "weeks", double(c.harvestWindowWeeks), 26}, Limit{"the work per tray", "hours a week", c.laborPerWeek, 10},
                               Limit{"the water per tray", "L a week", c.waterPerWeek, 500}, Limit{"the plant food per tray", "L a week", c.nutrientPerWeek, 10},
                               Limit{"the electricity per tray", "kWh a week", c.energyPerWeek, 200}, Limit{"the harvest per tray", "kg", c.yieldKg, 100},
                               Limit{"the price", "PKR a kg", c.pricePerKg, 100000}, Limit{"the tray cost", "PKR", c.trayCost, 20000},
                               Limit{"the seeds per tray", "seeds", double(c.seedsPerTray), 100000}, Limit{"the usual sales", "kg a week", sales, 5000},
                               Limit{"the highest humidity", "%", c.humidityMax, 100}})
            tooHigh(w, who, l);

        // Money: what a tray costs to run against the most it can sell for.
        const double income = c.yieldKg * c.pricePerKg / c.cycleWeeks, cost = trayWeekCost(c, u);
        if (cost >= income) {
            const std::pair<const char*, double> parts[5] = {{"work", c.laborPerWeek * u.labor}, {"water", c.waterPerWeek * u.water},
                                                             {"plant food", c.nutrientPerWeek * u.nutrient}, {"electricity", c.energyPerWeek * u.energy},
                                                             {"the tray itself", c.trayCost / c.cycleWeeks}};
            const auto biggest = *std::max_element(std::begin(parts), std::end(parts), [](const auto& a, const auto& b) { return a.second < b.second; });
            w.push_back(who + "every tray loses money. It costs " + amount(cost) + " PKR a week to grow (most of it " + biggest.first + ": " +
                        amount(biggest.second) + " PKR) but sells for at most " + amount(income) + " PKR a week.");
        }

        // Limits: a single tray that needs more than the whole week allows.
        const std::pair<const char*, std::pair<double, double>> needs[4] = {{"hours of work", {c.laborPerWeek, s.budget.labor}}, {"L of water", {c.waterPerWeek, s.budget.water}},
                                                                            {"L of plant food", {c.nutrientPerWeek, s.budget.nutrient}}, {"kWh of electricity", {c.energyPerWeek, s.budget.energy}}};
        for (int i = 0; i < 4; ++i) {
            const auto& [unit, pair] = needs[i];
            if (r.options.activeResource[size_t(i)] && pair.first > pair.second)
                w.push_back(who + "one tray needs " + amount(pair.first) + " " + unit + " a week, more than the whole weekly limit (" + amount(pair.second) + "), so it cannot be grown.");
        }

        // Space: no shelf can hold it, and why.
        if (size_t(c.id) < r.constraints.maxTraysByArea.size() && r.constraints.maxTraysByArea[size_t(c.id)] == 0) {
            unsigned failed = 0;
            for (unsigned char why : r.constraints.whyNot[size_t(c.id)]) failed |= why;
            std::string because;
            auto add = [&](const char* text) { because += (because.empty() ? "" : ", ") + std::string(text); };
            if (failed & Clearance) add("too tall for the headroom");
            if (failed & Footprint) add("the tray is bigger than the shelves");
            if (failed & LightMismatch) add("the light is wrong");
            if (failed & HumidityMismatch) add("the humidity is wrong");
            w.push_back(who + "no shelf can hold it (" + because + ").");
        }
    }

    for (const Shelf& sh : s.shelves)
        for (const Limit& l : {Limit{"the width", "cm", double(sh.width), 1000}, Limit{"the depth", "cm", double(sh.depth), 1000},
                               Limit{"the headroom", "cm", double(sh.clearance), 500}, Limit{"the humidity", "%", sh.humidity, 100}})
            tooHigh(w, "Shelf " + sh.name + ": ", l);

    for (const Contract& k : s.contracts) {
        const std::string who = "Contract with " + k.customer + ": ";
        tooHigh(w, who, {"the kilos every week", "kg", k.kgPerWeek, 1000});
        tooHigh(w, who, {"the penalty", "PKR a kg", k.penaltyPerKg, 100000});
        if (k.cropId >= 0 && size_t(k.cropId) < r.finalCount.size() && r.finalCount[size_t(k.cropId)] == 0 && k.kgPerWeek > 0)
            w.push_back(who + s.crops[size_t(k.cropId)].name + " is not grown, so every promised kilo is missed and costs " + amount(k.penaltyPerKg) + " PKR.");
    }

    // The verdict.
    const PlanMetrics& m = r.metrics;
    const double earned = m.expectedWeeklyProfit * s.horizonWeeks;
    if (r.layout.placements.empty())
        check.reasons.push_back("Nothing can be grown: no crop both pays and fits the shelves and the weekly limits.");
    else if (m.expectedWeeklyProfit <= 0)
        check.reasons.push_back("The best plan loses " + amount(-m.expectedWeeklyProfit) + " PKR every week after running costs.");
    else if (earned - m.penalties <= 0)
        check.reasons.push_back("Missed contract deliveries cost " + amount(m.penalties) + " PKR, more than the " + amount(earned) + " PKR the farm earns over the " +
                                std::to_string(s.horizonWeeks) + " weeks.");
    check.workable = check.reasons.empty();
    return check;
}
