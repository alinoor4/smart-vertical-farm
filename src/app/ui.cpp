// The app's state, its worker threads (plan 14.2), the window with its sidebar (plan 14.3) and the helpers the tabs share.
#include "ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <filesystem>
#include <stdexcept>
#include <utility>

#include "json_io.h"
#include "knapsack.h"
#include "packing.h"

namespace fs = std::filesystem;

const char* const kTabNames[TabCount] = {"Overview", "My farm", "Layout", "Schedule", "Forecast", "Farm rules", "Compare & optimize", "Farm data"};

// ---- helpers ----------------------------------------------------------------------------------------------------------

ImU32 cropColour(int cropId) {
    static const ImU32 palette[12] = {
        IM_COL32(0x4E, 0x79, 0xA7, 255), IM_COL32(0xF2, 0x8E, 0x2B, 255), IM_COL32(0xE1, 0x57, 0x59, 255), IM_COL32(0x76, 0xB7, 0xB2, 255),
        IM_COL32(0x59, 0xA1, 0x4F, 255), IM_COL32(0xED, 0xC9, 0x48, 255), IM_COL32(0xB0, 0x7A, 0xA1, 255), IM_COL32(0xFF, 0x9D, 0xA7, 255),
        IM_COL32(0x9C, 0x75, 0x5F, 255), IM_COL32(0xBA, 0xB0, 0xAC, 255), IM_COL32(0xA0, 0xCB, 0xE8, 255), IM_COL32(0xD3, 0x72, 0x95, 255)};
    return palette[((cropId % 12) + 12) % 12];
}

ImU32 textColourOn(ImU32 fill) {
    const float r = ((fill >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f, g = ((fill >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f, b = ((fill >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f;
    const float luminance = 0.2126f * r + 0.7152f * g + 0.0722f * b;   // no gamma correction: good enough to choose between black and white
    return luminance > 0.55f ? IM_COL32(0, 0, 0, 255) : IM_COL32(255, 255, 255, 255);
}

ImU32 darker(ImU32 colour, float factor) {
    auto part = [&](int shift) { return int(((colour >> shift) & 0xFF) * factor); };
    return IM_COL32(part(IM_COL32_R_SHIFT), part(IM_COL32_G_SHIFT), part(IM_COL32_B_SHIFT), 255);
}

std::string format(const char* fmt, ...) {
    va_list args, again;
    va_start(args, fmt);
    va_copy(again, args);
    const int length = std::vsnprintf(nullptr, 0, fmt, args);
    va_end(args);
    std::string text(length > 0 ? size_t(length) : 0, '\0');
    if (length > 0) std::vsnprintf(text.data(), size_t(length) + 1, fmt, again);
    va_end(again);
    return text;
}

// 1234567.5 as "1,234,567.5".
std::string msText(double ms) { return thousands(ms, ms < 10 ? 2 : ms < 100 ? 1 : 0) + " ms"; }

std::string thousands(double value, int decimals) {
    std::string text = format("%.*f", decimals, std::fabs(value));
    const size_t end = text.find('.') == std::string::npos ? text.size() : text.find('.');
    for (int i = int(end) - 3; i > 0; i -= 3) text.insert(size_t(i), ",");
    return (value < 0 ? "-" : "") + text;
}

void rightText(const std::string& text) {
    const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(text.c_str()).x;
    if (room > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room);
    ImGui::TextUnformatted(text.c_str());
}

void dimWrapped(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

// A small filled square in the crop's colour, then its name.
void cropLabel(int cropId, const std::string& name, bool dim) {
    const float side = ImGui::GetTextLineHeight() * 0.8f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + 2), ImVec2(at.x + side, at.y + 2 + side), cropColour(cropId), 2.0f);
    ImGui::Dummy(ImVec2(side, side));
    ImGui::SameLine();
    if (dim) ImGui::TextDisabled("%s", name.c_str());
    else ImGui::TextUnformatted(name.c_str());
}

bool needResult(const AppState& s) {
    if (s.hasResult) return false;
    ImGui::TextDisabled("%s", s.running ? "Working out your plan..." : "Press Re-plan with my methods to see this page.");
    return true;
}

void setStatus(AppState& s, const std::string& text, bool isError) {
    s.status = text;
    s.statusIsError = isError;
}

const char* friendly(ForecastMethod method) {
    switch (method) {
        case ForecastMethod::Auto: return "Automatic (most accurate per crop)";
        case ForecastMethod::SeasonalNaive: return "Same as last year";
        case ForecastMethod::MovingAverage: return "Recent average";
        case ForecastMethod::Ses: return "Smoothed average";
        case ForecastMethod::HoltWinters: return "Trend + season";
    }
    return "?";
}

const char* friendly(KnapsackAlgo algo) {
    switch (algo) {
        case KnapsackAlgo::Greedy: return "Quick pick";
        case KnapsackAlgo::Dp: return "Full table";
        case KnapsackAlgo::BranchAndBound: return "Smart search";
    }
    return "?";
}

const char* friendly(PackAlgo algo) {
    switch (algo) {
        case PackAlgo::FirstFitDecreasing: return "First fit";
        case PackAlgo::BestFitDecreasing: return "Best fit";
        case PackAlgo::Genetic: return "Evolution search";
    }
    return "?";
}

const char* friendly(SchedAlgo algo) {
    switch (algo) {
        case SchedAlgo::Edf: return "Earliest due first";
        case SchedAlgo::EdfLookahead: return "Earliest due, protect contracts";
        case SchedAlgo::Exact: return "Try every option";
    }
    return "?";
}

const char* friendlyMethod(const std::string& coreName, const std::string& stage) {
    for (ForecastMethod m : {ForecastMethod::Auto, ForecastMethod::SeasonalNaive, ForecastMethod::MovingAverage, ForecastMethod::Ses, ForecastMethod::HoltWinters})
        if (coreName == name(m)) return friendly(m);
    for (KnapsackAlgo a : {KnapsackAlgo::Greedy, KnapsackAlgo::Dp, KnapsackAlgo::BranchAndBound})
        if (coreName == name(a)) return friendly(a);
    for (PackAlgo a : {PackAlgo::FirstFitDecreasing, PackAlgo::BestFitDecreasing, PackAlgo::Genetic})
        if (coreName == name(a)) return friendly(a);
    for (SchedAlgo a : {SchedAlgo::Edf, SchedAlgo::EdfLookahead, SchedAlgo::Exact})   // "exact" is a colouring name too
        if (coreName == name(a) && (a != SchedAlgo::Exact || stage == "Scheduling")) return friendly(a);
    if (coreName == "Welsh-Powell") return "Busiest crop first";
    if (coreName == "DSATUR") return "Most limited crop first";
    if (coreName == "exact") return "Check every way";
    return coreName.c_str();
}

const char* friendlyStage(const std::string& stage) {
    if (stage == "Forecast") return "Sales forecast";
    if (stage == "Colouring") return "Farm rules check";
    if (stage == "Crop selection") return "Choosing crops";
    if (stage == "Packing") return "Placing trays";
    if (stage == "Scheduling") return "Planting calendar";
    return stage.c_str();
}

// ---- state ------------------------------------------------------------------------------------------------------------

PlanOptions startingOptions() {
    PlanOptions options;
    options.packer = PackAlgo::Genetic;   // PlanOptions itself keeps First-Fit Decreasing so that tests need no seed
    return options;
}

// The first of ./data, <exe>/data and <exe>/../data that holds the default scenario.
static std::string findDataDir(const std::string& exeDir) {
    const fs::path candidates[] = {fs::path("data"), fs::path(exeDir) / "data", fs::path(exeDir) / ".." / "data"};
    for (const fs::path& dir : candidates) {
        std::error_code ec;
        if (fs::exists(dir / "default_scenario.json", ec)) return fs::absolute(dir, ec).lexically_normal().string();
    }
    return "";
}

// The first of ./bench/results, <exe>/bench/results and <exe>/../bench/results that holds the CSV file of some benchmark suite.
static std::string findBenchDir(const std::string& exeDir) {
    const fs::path candidates[] = {fs::path("bench") / "results", fs::path(exeDir) / "bench" / "results", fs::path(exeDir) / ".." / "bench" / "results"};
    for (const fs::path& dir : candidates)
        for (const std::string& suite : benchSuiteNames()) {
            std::error_code ec;
            if (fs::exists(dir / (suite + ".csv"), ec)) return fs::absolute(dir, ec).lexically_normal().string();
        }
    return "";
}

// Reads the benchmark tables for the Scaling part of the Compare tab. Missing or unreadable tables are not an error for the rest of
// the app: the part says why it has nothing to show.
static void loadBench(AppState& s, const std::string& exeDir) {
    s.bench.clear();
    s.benchDir = findBenchDir(exeDir);
    s.benchStatus = "No benchmark tables found. Run: farm_cli bench (it writes them to bench/results).";
    if (s.benchDir.empty()) return;
    try {
        s.bench = loadBenchResults(s.benchDir);
    } catch (const std::exception& e) {
        s.bench.clear();
        s.benchStatus = std::string("Cannot read the benchmark tables: ") + e.what();
    }
}

static void refreshFiles(AppState& s) {
    s.files.clear();
    std::error_code ec;
    if (!s.dataDir.empty())
        for (const fs::directory_entry& entry : fs::directory_iterator(s.dataDir, ec))
            if (entry.is_regular_file() && entry.path().extension() == ".json") s.files.push_back(entry.path().filename().string());
    std::sort(s.files.begin(), s.files.end());
    s.fileIndex = std::clamp(s.fileIndex, 0, std::max(0, int(s.files.size()) - 1));
}

// Takes a scenario that passed validateScenario as the one to plan.
static void useScenario(AppState& s, Scenario scenario, const std::string& path) {
    s.scenario = std::move(scenario);
    s.scenarioPath = path;
    s.forecastCrop = 0;
    s.dirty = true;
    if (!path.empty()) {
        const std::string name = fs::path(path).filename().string();
        const auto found = std::find(s.files.begin(), s.files.end(), name);
        if (found != s.files.end()) s.fileIndex = int(found - s.files.begin());
    }
}

static bool loadFile(AppState& s, const std::string& path) {
    try {
        Scenario loaded = loadScenario(path);
        const std::vector<std::string> problems = validateScenario(loaded);
        if (!problems.empty()) {
            setStatus(s, "Cannot use " + path + ": " + problems[0] + (problems.size() > 1 ? format(" (and %zu more)", problems.size() - 1) : ""), true);
            return false;
        }
        useScenario(s, std::move(loaded), path);
        setStatus(s, "Loaded " + fs::path(path).filename().string(), false);
        return true;
    } catch (const std::exception& e) {
        setStatus(s, "Cannot load " + path + ": " + e.what(), true);
        return false;
    }
}

bool initState(AppState& s, const std::string& exeDir, const std::string& scenarioFile) {
    s.options = startingOptions();
    s.dataDir = findDataDir(exeDir);
    loadBench(s, exeDir);
    refreshFiles(s);
    if (!scenarioFile.empty() && loadFile(s, scenarioFile)) return true;
    const std::string failure = s.status;
    if (!s.dataDir.empty() && loadFile(s, (fs::path(s.dataDir) / "default_scenario.json").string())) {
        if (!scenarioFile.empty()) setStatus(s, failure + " The default scenario is shown instead.", true);
        return scenarioFile.empty();
    }
    useScenario(s, generateScenario(GeneratorParams()), "");
    setStatus(s, scenarioFile.empty() ? "The data folder was not found; the built-in sample farm is shown." : failure, !scenarioFile.empty());
    return scenarioFile.empty();
}

// The three packers on the plan's selection, as the Layout tab's table shows them.
static std::vector<PackerRow> comparePackers(const Scenario& scenario, const PlanResult& result) {
    const CropValues values = valuesByCrop(result.problem, scenario.crops.size());
    const std::vector<Tray> trays = traysForCounts(result.selected);
    const PackResult packs[3] = {packFirstFitDecreasing(trays, scenario, result.constraints, values),
                                 packBestFitDecreasing(trays, scenario, result.constraints, values),
                                 packGenetic(trays, scenario, result.constraints, values, result.options.ga)};
    std::vector<PackerRow> rows;
    for (const PackResult& p : packs) {
        PackerRow row;
        row.name = p.algorithm;
        row.trays = int(trays.size());
        row.placed = int(p.state.placements.size());
        row.value = p.placedValue;
        row.shelves = p.shelvesUsed;
        row.utilisationPercent = p.totalShelfArea > 0 ? 100.0 * double(p.placedArea) / double(p.totalShelfArea) : 0.0;
        row.ms = 1000.0 * p.seconds;
        rows.push_back(row);
    }
    return rows;
}

static void startRun(AppState& s) {
    s.hasOptimize = false;   // their numbers belong to the plan before this run
    s.hasProfits = false;
    s.dirty = false;
    s.requestRun = false;
    s.running = true;
    s.pendingScenario = s.scenario;
    s.pending = std::async(std::launch::async, [scenario = s.scenario, options = s.options] { return runPipeline(scenario, options); });
}

void startCompare(AppState& s) {
    if (s.comparing) return;
    s.comparing = true;
    s.pendingCompare = std::async(std::launch::async, [scenario = s.scenario, options = s.options] { return compareAll(scenario, options); });
}

void startPackers(AppState& s) {
    if (s.packing || !s.hasResult) return;
    s.packing = true;
    s.pendingPackers = std::async(std::launch::async, [scenario = s.planned, result = s.result] { return comparePackers(scenario, result); });
}

// ---- Optimize ---------------------------------------------------------------------------------------------------------

namespace {

// What makes a row better in its stage, most important first: a column and +1 when higher is better, -1 when lower is.
std::vector<std::pair<size_t, int>> rankingOf(const std::string& stage) {
    if (stage == "Forecast") return {{1, -1}};                       // lowest average error
    if (stage == "Colouring") return {{0, -1}, {1, +1}, {3, -1}};    // fewest groups, proven, faster
    if (stage == "Crop selection") return {{0, +1}, {5, +1}, {6, -1}};   // highest value, proven, faster
    if (stage == "Packing") return {{2, +1}, {3, -1}, {5, -1}};      // highest value, fewer shelves, faster
    if (stage == "Scheduling") return {{7, +1}, {0, +1}, {8, -1}};   // highest net, more contract lots on time, faster
    return {};
}

}  // namespace

int bestRow(const CompareStage& stage) {
    const auto ranking = rankingOf(stage.name);
    int best = -1;
    for (int i = 0; i < int(stage.rows.size()); ++i) {
        const std::vector<double>& v = stage.rows[size_t(i)].values;
        if (stage.name == "Forecast" && v[0] <= 0) continue;   // no crop could be scored
        if (best < 0) {
            best = i;
            continue;
        }
        const std::vector<double>& b = stage.rows[size_t(best)].values;
        for (const auto& [column, sign] : ranking) {
            const double gain = sign * (v[column] - b[column]);
            if (gain > EPS) best = i;
            if (std::fabs(gain) > EPS) break;
        }
    }
    return best;
}

OptimizeResult optimizeNow(const Scenario& scenario, const PlanOptions& options, OptimizeProgress* progress) {
    auto phase = [&](int p) {
        if (!progress) return;
        std::lock_guard<std::mutex> hold(progress->lock);
        progress->phase = p;
        progress->runningNow.clear();
        progress->since = std::chrono::steady_clock::now();
    };
    OptimizeResult out;
    out.scenario = scenario;
    phase(0);
    out.before = runPipeline(scenario, options);
    phase(1);
    CompareProgress report;
    if (progress)
        report = [progress](const CompareTable& soFar, const std::string& runningNow) {
            std::lock_guard<std::mutex> hold(progress->lock);
            progress->table = soFar;
            if (!runningNow.empty()) progress->since = std::chrono::steady_clock::now();
            progress->runningNow = runningNow;
        };
    out.compare = compareAll(scenario, options, report);

    // The best of each stage; rows come in the order of the enums, as compareAll writes them.
    out.best = options;
    out.best.forecast = ForecastMethod::Auto;   // each crop gets the method with the lowest hold-out error
    const CompareStage* forecast = nullptr;
    for (const CompareStage& stage : out.compare.stages) {
        const int i = bestRow(stage);
        if (stage.name == "Forecast") forecast = &stage;
        if (i < 0) continue;
        const std::vector<double>& v = stage.rows[size_t(i)].values;
        if (stage.name == "Crop selection") {
            out.best.knapsack = static_cast<KnapsackAlgo>(i);
            out.why.push_back(format("%s PKR a week, %s, %s ms", thousands(v[0], 0).c_str(), v[5] != 0 ? "proven best" : "not proven", thousands(v[6], 1).c_str()));
        } else if (stage.name == "Packing") {
            out.best.packer = static_cast<PackAlgo>(i);
            out.why.push_back(format("%.0f of %.0f trays placed on %.0f shelves, %.0f%% of the shelf space used", v[1], v[0], v[3], v[4]));
        } else if (stage.name == "Scheduling") {
            out.best.scheduler = static_cast<SchedAlgo>(i);
            out.why.push_back(format("%.0f of %.0f contract deliveries on time, %s PKR of sales after penalties", v[0], v[1], thousands(v[7], 0).c_str()));
        }
    }
    const int closest = forecast ? bestRow(*forecast) : -1;
    out.why.insert(out.why.begin(), closest < 0 ? std::string("each crop gets its most accurate method")
                                                : format("each crop gets its most accurate method; on average %s was closest",
                                                         friendlyMethod(forecast->rows[size_t(closest)].name)));
    phase(2);
    out.after = runPipeline(scenario, out.best);
    return out;
}

void startOptimize(AppState& s) {
    if (s.optimizing || s.running) return;
    s.optimizing = true;
    s.hasOptimize = false;
    s.optimizeStart = std::chrono::steady_clock::now();
    s.optimizeProgress = std::make_shared<OptimizeProgress>();
    s.pendingOptimize = std::async(std::launch::async, [scenario = s.scenario, options = s.options, progress = s.optimizeProgress] {
        return optimizeNow(scenario, options, progress.get());
    });
}

std::vector<ForecastProfit> forecastProfits(const Scenario& scenario, const PlanOptions& options) {
    std::vector<ForecastProfit> out;
    for (ForecastMethod m : {ForecastMethod::Auto, ForecastMethod::SeasonalNaive, ForecastMethod::MovingAverage, ForecastMethod::Ses, ForecastMethod::HoltWinters}) {
        PlanOptions forced = options;
        forced.forecast = m;
        const PlanResult r = runPipeline(scenario, forced);
        ForecastProfit row;
        row.method = m;
        row.weeklyProfit = r.metrics.expectedWeeklyProfit;
        if (m != ForecastMethod::Auto)
            for (const ForecastResult& f : r.forecast) row.fellBack += f.chosen != m ? 1 : 0;
        out.push_back(row);
    }
    return out;
}

void startForecastProfits(AppState& s) {
    if (s.profiting || !s.hasResult) return;
    s.profiting = true;
    s.pendingProfits = std::async(std::launch::async, [scenario = s.planned, options = s.result.options] { return forecastProfits(scenario, options); });
}

// Puts the plan with the best methods in place of the current one.
// Decides whether the new plan is worth showing. The popup opens when the plan stops paying, not again on every run after.
static void judge(AppState& s) {
    const bool wasWorkable = s.check.workable;
    s.check = checkFarm(s.planned, s.result);
    if (wasWorkable && !s.check.workable) s.showVerdict = true;
}

// The planner itself gave up (numbers so large it would run out of memory): the same verdict, with its reason.
static void cannotPlan(AppState& s, const std::string& why) {
    s.hasResult = false;
    s.check = FarmCheck();
    s.check.workable = false;
    s.check.reasons.push_back("The planner could not finish: " + why + ".");
    s.showVerdict = true;
}

static void applyOptimized(AppState& s) {
    s.options = s.optimized.best;
    s.result = s.optimized.after;
    s.planned = s.optimized.scenario;
    s.hasResult = true;
    s.compare = s.optimized.compare;
    s.hasCompare = true;
    s.hasPackers = false;   // they were for the plan before
    s.hasProfits = false;
    s.dirty = false;
    judge(s);
}

// A worker is done when its future is ready; get() hands over the value, or rethrows what the worker threw.
template <class T> static bool collect(std::future<T>& future, bool& flag, T& into, AppState& s, const char* what) {
    if (!flag || future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    flag = false;
    try {
        into = future.get();
        return true;
    } catch (const std::exception& e) {
        setStatus(s, std::string(what) + " failed: " + e.what(), true);
        if (std::string(what) == "The plan" || std::string(what) == "Optimize") cannotPlan(s, e.what());
        return false;
    }
}

void updateState(AppState& s) {
    if (s.running && s.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        PlanResult result;
        const bool ok = collect(s.pending, s.running, result, s, "The plan");
        if (ok) {
            s.result = std::move(result);
            s.planned = std::move(s.pendingScenario);
            s.hasResult = true;
            judge(s);
            setStatus(s, s.check.workable ? "Plan ready in " + msText(1000 * s.result.totalSeconds) + "." : "This plan does not pay. See Farm data.", !s.check.workable);
        }
        ++s.runsFinished;
    }
    if (collect(s.pendingCompare, s.comparing, s.compare, s, "The comparison")) {
        s.hasCompare = true;
        setStatus(s, "Comparison ready.", false);
    }
    if (collect(s.pendingPackers, s.packing, s.packers, s, "The packer comparison")) s.hasPackers = true;
    if (collect(s.pendingProfits, s.profiting, s.profits, s, "Working out the profit of each forecast")) s.hasProfits = true;
    if (collect(s.pendingOptimize, s.optimizing, s.optimized, s, "Optimize")) {
        s.hasOptimize = true;
        if (s.applyOptimize) applyOptimized(s);
        setStatus(s, "Optimized in " + msText(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s.optimizeStart).count()) + ".", false);
    }
    if (!s.running && !s.optimizing && (s.requestRun || (s.dirty && s.autoRun))) startRun(s);
}

void runSync(AppState& s) {
    // Optimize's first two steps are the plan and the comparison with the options as they are, so they serve as both.
    s.optimized = optimizeNow(s.scenario, s.options);
    s.hasOptimize = true;
    s.result = s.optimized.before;
    s.planned = s.scenario;
    s.hasResult = true;
    judge(s);
    s.dirty = false;
    s.compare = s.optimized.compare;
    s.hasCompare = true;
    s.packers = comparePackers(s.planned, s.result);
    s.hasPackers = true;
    s.profits = forecastProfits(s.planned, s.options);
    s.hasProfits = true;
}

// ---- the sidebar (plan 14.3) ------------------------------------------------------------------------------------------

// Inputs that take a typed value apply it when the person leaves the field, so that "120" does not start runs for "1" and "12".
static bool inputDouble(const char* label, double* value, double lo, double hi, const char* fmt = "%.2f") {
    ImGui::InputDouble(label, value, 0.0, 0.0, fmt);
    if (!ImGui::IsItemDeactivatedAfterEdit()) return false;
    *value = std::isfinite(*value) ? std::clamp(*value, lo, hi) : lo;
    return true;
}

static bool sliderInt(const char* label, int* value, int lo, int hi) {
    ImGui::SliderInt(label, value, lo, hi, "%d", ImGuiSliderFlags_AlwaysClamp);
    return ImGui::IsItemDeactivatedAfterEdit();
}

// A method picker: the label above, the farmer's word in the box, the technical name in grey beside each choice.
template <class E> static bool enumCombo(const char* label, E* value, std::initializer_list<E> choices) {
    bool changed = false;
    ImGui::TextDisabled("%s", label);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##method", friendly(*value))) {
        for (E choice : choices) {
            if (ImGui::Selectable(friendly(choice), choice == *value)) {
                *value = choice;
                changed = true;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", name(choice));
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", name(*value));
    ImGui::PopID();
    return changed;
}

static void sidebarFarm(AppState& s) {
    ImGui::TextWrapped("%s", s.scenario.name.c_str());
    ImGui::TextDisabled("%zu crops \xC2\xB7 %zu shelves \xC2\xB7 %zu contracts", s.scenario.crops.size(), s.scenario.shelves.size(), s.scenario.contracts.size());
    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
    if (ImGui::Button("Edit farm data", ImVec2(half, 0))) s.requestTab = TabData;
    ImGui::SetItemTooltip("Change crops, shelves, contracts and costs by hand.");
    ImGui::SameLine();
    if (ImGui::Button("Start a new farm", ImVec2(half, 0))) ImGui::OpenPopup("Start a new farm");
    ImGui::SetItemTooltip("One crop and one shelf to build on, with the sample farm's costs and limits.");
    if (ImGui::BeginPopupModal("Start a new farm", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Replace this farm with a new one that has one crop and one shelf?");
        ImGui::TextDisabled("Changes you have not saved under Files are lost.");
        if (ImGui::Button("Start a new farm")) {
            useScenario(s, newFarm(), "");
            s.dataSection = 0;
            s.requestTab = TabData;
            setStatus(s, "New farm: add crops and shelves in Farm data.", false);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static void sidebarFiles(AppState& s) {
    if (s.files.empty()) {
        ImGui::TextDisabled("No farm files found.");
    } else {
        ImGui::SetNextItemWidth(-62.0f * s.scale);
        if (ImGui::BeginCombo("##file", s.files[size_t(s.fileIndex)].c_str())) {
            for (int i = 0; i < int(s.files.size()); ++i)
                if (ImGui::Selectable(s.files[size_t(i)].c_str(), i == s.fileIndex)) s.fileIndex = i;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Load")) loadFile(s, (fs::path(s.dataDir) / s.files[size_t(s.fileIndex)]).string());
    }
    if (ImGui::Button("Make a sample farm...")) ImGui::OpenPopup("Make a sample farm");
    if (ImGui::BeginPopupModal("Make a sample farm", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        GeneratorParams& g = s.generator;
        int seed = int(std::min<unsigned long long>(g.seed, 2000000000ULL));
        ImGui::InputInt("Random seed", &seed);
        ImGui::SetItemTooltip("The same number always makes the same farm.");
        g.seed = (unsigned long long)std::max(seed, 0);
        ImGui::InputInt("Crops", &g.crops);
        g.crops = std::clamp(g.crops, 1, 30);
        ImGui::InputInt("Racks", &g.racks);
        g.racks = std::clamp(g.racks, 1, 8);
        ImGui::Checkbox("Same demand every week", &g.flat);
        if (ImGui::Button("Make it")) {
            Scenario made = generateScenario(g);
            const std::vector<std::string> problems = validateScenario(made);
            if (problems.empty()) {
                useScenario(s, std::move(made), "");
                setStatus(s, "Made " + s.scenario.name, false);
            } else {
                setStatus(s, "The sample farm is not valid: " + problems[0], true);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    ImGui::SetNextItemWidth(-62.0f * s.scale);
    ImGui::InputText("##save", s.saveName, sizeof s.saveName);
    ImGui::SameLine();
    if (ImGui::Button("Save as") && s.saveName[0] != '\0') {
        fs::path file = fs::path(s.dataDir.empty() ? "." : s.dataDir) / s.saveName;
        if (file.extension() != ".json") file += ".json";
        try {
            saveScenario(s.scenario, file.string());
            refreshFiles(s);
            s.scenarioPath = file.string();
            setStatus(s, "Saved " + file.string(), false);
        } catch (const std::exception& e) {
            setStatus(s, std::string("Cannot save: ") + e.what(), true);
        }
    }
}


static void sidebarBudgets(AppState& s) {
    const Theme& t = theme();
    double* budget[4] = {&s.scenario.budget.labor, &s.scenario.budget.water, &s.scenario.budget.nutrient, &s.scenario.budget.energy};
    const char* label[kResources] = {"Work hours", "Water (L)", "Plant food (L)", "Electricity (kWh)", "Shelf space (m\xC2\xB2)"};
    if (!ImGui::BeginTable("budgets", 4, ImGuiTableFlags_SizingFixedFit)) return;
    ImGui::TableSetupColumn("on", ImGuiTableColumnFlags_WidthFixed, 22.0f * s.scale);
    ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthFixed, 112.0f * s.scale);
    ImGui::TableSetupColumn("budget", ImGuiTableColumnFlags_WidthFixed, 80.0f * s.scale);
    ImGui::TableSetupColumn("use", ImGuiTableColumnFlags_WidthStretch);
    for (int r = 0; r < kResources; ++r) {
        ImGui::PushID(r);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (ImGui::Checkbox("##active", &s.options.activeResource[size_t(r)])) s.dirty = true;
        ImGui::SetItemTooltip("Keep to this limit when choosing crops. Trays always have to fit the real shelves.");
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label[r]);
        ImGui::TableNextColumn();
        if (r < 4) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (inputDouble("##budget", budget[r], 0.0, 1e9, "%.0f")) s.dirty = true;
        } else {
            long long area = 0;
            for (const Shelf& shelf : s.scenario.shelves) area += static_cast<long long>(shelf.width) * shelf.depth;
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%.1f", double(area) / 10000.0);
        }
        ImGui::TableNextColumn();
        if (s.hasResult) {
            const double use = s.result.metrics.budgetUse[size_t(r)];
            const bool over = use > 1.0 + 1e-9;
            ImGui::AlignTextToFramePadding();
            if (over) ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.critical), "%.0f%% over", 100.0 * use);
            else ImGui::TextDisabled("%.0f%%", 100.0 * use);
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

static void sidebarAlgorithms(AppState& s) {
    PlanOptions& o = s.options;
    if (enumCombo("Sales forecast", &o.forecast, {ForecastMethod::Auto, ForecastMethod::SeasonalNaive, ForecastMethod::MovingAverage, ForecastMethod::Ses, ForecastMethod::HoltWinters})) s.dirty = true;
    if (enumCombo("Choosing crops", &o.knapsack, {KnapsackAlgo::Greedy, KnapsackAlgo::Dp, KnapsackAlgo::BranchAndBound})) s.dirty = true;
    if (enumCombo("Placing trays", &o.packer, {PackAlgo::FirstFitDecreasing, PackAlgo::BestFitDecreasing, PackAlgo::Genetic})) s.dirty = true;
    if (enumCombo("Planting calendar", &o.scheduler, {SchedAlgo::Edf, SchedAlgo::EdfLookahead, SchedAlgo::Exact})) s.dirty = true;
    ImGui::Spacing();
    if (!ImGui::CollapsingHeader("Expert settings")) return;
    ImGui::PushItemWidth(-150.0f * s.scale);
    GaParams& ga = o.ga;
    if (sliderInt("Evolution: population", &ga.population, 3, 200)) s.dirty = true;
    if (sliderInt("Evolution: generations", &ga.generations, 0, 1000)) s.dirty = true;
    if (sliderInt("Evolution: stop when stuck", &ga.stallGenerations, 1, 1000)) s.dirty = true;
    ImGui::SetItemTooltip("Stop after this many generations without a better layout (the stall limit).");
    if (inputDouble("Evolution: crossover", &ga.crossoverRate, 0.0, 1.0)) s.dirty = true;
    if (inputDouble("Evolution: mutation", &ga.mutationRate, 0.0, 1.0)) s.dirty = true;
    ImGui::InputScalar("Evolution: random seed", ImGuiDataType_U64, &ga.seed);
    if (ImGui::IsItemDeactivatedAfterEdit()) s.dirty = true;
    if (sliderInt("Look ahead (weeks)", &o.lookaheadWeeks, -1, 26)) s.dirty = true;
    ImGui::SetItemTooltip("How far the calendar looks ahead to protect contracts. -1: each crop's own growing time. 0: no look-ahead.");
    ImGui::InputScalar("Smart search: steps", ImGuiDataType_S64, &o.bnbNodeLimit);
    ImGui::SetItemTooltip("Branch-and-bound node limit.");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        o.bnbNodeLimit = std::clamp<long long>(o.bnbNodeLimit, 1, 1000000000LL);
        s.dirty = true;
    }
    double limitMs = 1000 * o.bnbTimeLimitSeconds;
    if (inputDouble("Smart search: time limit (ms)", &limitMs, 100.0, 600000.0, "%.0f")) {
        o.bnbTimeLimitSeconds = limitMs / 1000;
        s.dirty = true;
    }
    unsigned long long states = o.dpMaxStates;
    ImGui::InputScalar("Full table: size limit", ImGuiDataType_U64, &states);
    ImGui::SetItemTooltip("Dynamic-programming state limit.");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        o.dpMaxStates = size_t(std::clamp<unsigned long long>(states, 1000ULL, 20000000ULL));
        s.dirty = true;
    }
    if (ImGui::Checkbox("Fill gaps after placing", &o.refill)) s.dirty = true;
    ImGui::PopItemWidth();
}

static void sidebarRun(AppState& s) {
    const Theme& t = theme();
    ImGui::BeginDisabled(s.running || s.optimizing);
    ImGui::PushStyleColor(ImGuiCol_Button, t.accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, darker(t.accent, 0.9f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, darker(t.accent, 0.8f));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_WHITE);
    pushBold();
    if (ImGui::Button(s.optimizing ? "Optimizing..." : "Optimize", ImVec2(-FLT_MIN, 38.0f * s.scale))) {
        startOptimize(s);
        s.requestTab = TabCompare;
    }
    popBold();
    ImGui::PopStyleColor(4);
    ImGui::SetItemTooltip("Try every method, keep the best one for each step, and show the plan before and after.");
    if (ImGui::Button(s.running ? "Planning..." : "Re-plan with my methods", ImVec2(-FLT_MIN, 0))) s.requestRun = true;
    ImGui::EndDisabled();
    ImGui::Checkbox("Re-plan when I change something", &s.autoRun);
    if (!s.status.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, s.statusIsError ? t.critical : t.text2);
        ImGui::TextWrapped("%s", s.status.c_str());
        ImGui::PopStyleColor();
    }
    if (s.details && s.hasResult && ImGui::BeginTable("stages", 4, ImGuiTableFlags_SizingStretchProp)) {
        for (const auto& [stage, seconds] : s.result.stageSeconds) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", stage.c_str());
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", msText(1000 * seconds).c_str());
        }
        ImGui::EndTable();
    }
}

static std::vector<std::string> thingsToCheck(const AppState& s) {
    std::vector<std::string> all = s.check.warnings;
    if (s.hasResult) all.insert(all.end(), s.result.warnings.begin(), s.result.warnings.end());
    return all;
}

static void sidebarWarnings(const std::vector<std::string>& warnings) {
    for (const std::string& warning : warnings) {
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", warning.c_str());
    }
}

static void drawSidebar(AppState& s) {
    ImGui::BeginDisabled(s.optimizing);   // Optimize plans a copy; an edit now would be lost when it applies its result
    ImGui::PushItemWidth(-125.0f * s.scale);
    if (ImGui::CollapsingHeader("Your farm", ImGuiTreeNodeFlags_DefaultOpen)) sidebarFarm(s);
    ImGui::Spacing();
    sidebarRun(s);
    ImGui::Spacing();
    if (ImGui::CollapsingHeader("Weekly limits", ImGuiTreeNodeFlags_DefaultOpen)) sidebarBudgets(s);
    if (ImGui::CollapsingHeader("Plan ahead", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (sliderInt("##horizon", &s.scenario.horizonWeeks, 4, 26)) s.dirty = true;
        ImGui::TextDisabled("weeks of planting (the horizon)");
    }
    if (ImGui::CollapsingHeader("Methods", ImGuiTreeNodeFlags_DefaultOpen)) sidebarAlgorithms(s);
    const std::vector<std::string> warnings = thingsToCheck(s);
    if (!warnings.empty() && ImGui::CollapsingHeader(format("Things to check (%zu)###check", warnings.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        sidebarWarnings(warnings);
    if (ImGui::CollapsingHeader("Files")) sidebarFiles(s);   // folded: the farm is made in the app; files only keep it between sessions
    ImGui::PopItemWidth();
    ImGui::EndDisabled();
}

// ---- the window (plan 14.1) -------------------------------------------------------------------------------------------

static void bullets(const std::vector<std::string>& lines, size_t most) {
    for (size_t i = 0; i < lines.size() && i < most; ++i) {
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", lines[i].c_str());
    }
    if (lines.size() > most) ImGui::TextDisabled("and %zu more (see Things to check on the left)", lines.size() - most);
}

static void verdictText(const AppState& s, size_t mostWarnings) {
    pushBold(ImGui::GetStyle().FontSizeBase * 1.15f);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme().critical), "With the current constraints, this plan is not applicable.");
    popBold();
    ImGui::TextUnformatted("Find something else to do: farming is not for you. (Or change the farm data below and try again.)");
    ImGui::Spacing();
    ImGui::TextDisabled("Why");
    bullets(s.check.reasons, 10);
    if (!s.check.warnings.empty()) {
        ImGui::Spacing();
        ImGui::TextDisabled("Settings that look wrong");
        bullets(s.check.warnings, mostWarnings);
    }
}

// What every tab but Farm data shows while the plan does not pay: the verdict, not the plan's numbers.
static void drawNotWorkable(AppState& s) {
    if (beginCard("##notworkable")) {
        verdictText(s, 50);
        ImGui::Spacing();
        if (ImGui::Button("Change farm data")) s.requestTab = TabData;
    }
    endCard();
}

static void drawVerdictPopup(AppState& s) {
    if (s.showVerdict) {
        ImGui::OpenPopup("This plan does not work");
        s.showVerdict = false;
    }
    ImGui::SetNextWindowSize(ImVec2(620 * s.scale, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, ImGui::GetStyle().PopupRounding);   // a modal takes WindowRounding, which the main window keeps square
    const bool open = ImGui::BeginPopupModal("This plan does not work", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleVar();
    if (!open) return;
    verdictText(s, 6);
    ImGui::Spacing();
    if (ImGui::Button("Change farm data")) {
        s.requestTab = TabData;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

static void drawTab(AppState& s, int tab) {
    ImGui::BeginChild("##content", ImVec2(0, 0));
    ImGui::PushID(tab);   // each tab its own IDs, so one tab's card rows never size another's
    if (!s.check.workable && tab != TabData && !s.running && !s.optimizing) {
        drawNotWorkable(s);
        ImGui::PopID();
        ImGui::EndChild();
        return;
    }
    switch (tab) {
        case TabOverview: drawOverview(s); break;
        case TabFarm: drawFarm(s); break;
        case TabLayout: drawLayout(s); break;
        case TabSchedule: drawSchedule(s); break;
        case TabForecast: drawForecast(s); break;
        case TabConstraints: drawConstraints(s); break;
        case TabCompare: drawCompare(s); break;
        default: drawData(s); break;
    }
    ImGui::PopID();
    ImGui::EndChild();
}

// The top row: a leaf, the name and what the app does on the left; the state of the plan and the details switch on the right.
static void drawHeader(AppState& s) {
    const Theme& t = theme();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float line = ImGui::GetTextLineHeight(), r = line * 0.95f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 centre(at.x + r, at.y + r);
    dl->AddCircleFilled(centre, r, t.accent);
    dl->AddEllipseFilled(ImVec2(centre.x + 1, centre.y - 2), ImVec2(r * 0.62f, r * 0.34f), IM_COL32_WHITE, -0.8f);
    dl->AddLine(ImVec2(centre.x - r * 0.45f, centre.y + r * 0.5f), ImVec2(centre.x + r * 0.2f, centre.y - r * 0.15f), t.accent, 2.0f);
    ImGui::Dummy(ImVec2(2 * r, 2 * r));
    ImGui::SameLine(0, 12);
    ImGui::BeginGroup();
    pushBold(ImGui::GetStyle().FontSizeBase * 1.25f);
    ImGui::TextUnformatted("Smart Vertical Farm");
    popBold();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 6);
    ImGui::TextDisabled("Plans what to grow, where each tray goes and when to plant, for the most profit.");
    ImGui::EndGroup();

    std::string state;
    ImU32 dot = t.good;
    if (s.optimizing) state = "Optimizing...", dot = t.warning;
    else if (s.running) state = "Working out the plan...", dot = t.warning;
    else if (!s.check.workable) state = "This plan does not pay", dot = t.critical;
    else if (s.statusIsError) state = "Something needs a look (left panel)", dot = t.critical;
    else if (s.hasResult) state = "Plan ready in " + msText(1000 * s.result.totalSeconds);
    else state = "No plan yet", dot = t.grey;
    const float chipW = ImGui::CalcTextSize(state.c_str()).x + 20 + line * 0.64f + 6;
    const float toggleW = line * 1.8f + 8 + ImGui::CalcTextSize("Show details").x;
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    ImGui::SameLine();
    ImGui::SetCursorScreenPos(ImVec2(right - chipW - toggleW - 24, at.y + r - (line + 6) / 2));
    chip(state, dot);
    ImGui::SameLine(0, 24);
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, at.y + r - line / 2));
    toggle("Show details", &s.details);
    ImGui::SetItemTooltip("Also show the expert tables and charts: the algorithms' own names, errors, times and benchmarks.");
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + 2 * r + 10));
}

void drawApp(AppState& s) {
    // The report's figures (no sidebar) keep ImGui's default spacing, so that the slides' crops of them still line up.
    const bool figure = !s.showSidebar;
    if (figure) ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * s.scale, 8 * s.scale));
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("Smart Vertical Farm", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    if (s.requestTab >= 0) s.tab = s.requestTab;
    s.requestTab = -1;
    if (s.showSidebar) {
        drawHeader(s);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, theme().card);
        ImGui::BeginChild("sidebar", ImVec2(360.0f * s.scale, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleColor();
        drawSidebar(s);
        ImGui::EndChild();
        ImGui::SameLine(0, 14);
        ImGui::BeginChild("main", ImVec2(0, 0));
        const int clicked = pillNav(kTabNames, TabCount, s.tab);
        if (clicked >= 0) s.tab = clicked;
        ImGui::Spacing();
        drawTab(s, s.tab);
        ImGui::EndChild();
    } else {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s.scale, 4 * s.scale));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * s.scale, 3 * s.scale));
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4 * s.scale, 2 * s.scale));
        drawTab(s, s.tab);
        ImGui::PopStyleVar(3);
    }
    drawVerdictPopup(s);
    ImGui::End();
    if (figure) ImGui::PopStyleVar();
}
