#pragma once
// The desktop app (plan section 14): its state, the worker threads that run the plan, and the functions that draw it.
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "imgui.h"

#include "bench.h"
#include "generator.h"
#include "pipeline.h"

enum Tab { TabOverview, TabFarm, TabLayout, TabSchedule, TabForecast, TabConstraints, TabCompare, TabData, TabCount };
extern const char* const kTabNames[TabCount];

// One row of the "Compare packers" table of the Layout tab.
struct PackerRow {
    std::string name;
    int trays = 0, placed = 0, shelves = 0;
    double value = 0, utilisationPercent = 0, ms = 0;
};

// What the Optimize worker has done so far; the worker writes it, the window copies it each frame.
struct OptimizeProgress {
    std::mutex lock;
    int phase = 0;                               // 0: the plan as it is, 1: comparing every method, 2: the plan with the best methods
    CompareTable table;                          // the comparison so far, the open stage included
    std::string runningNow;                      // the method running now ("Packing: Genetic algorithm"), empty between methods
    std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();   // when runningNow started
};

// The result of Optimize: the plan before and after, the best method of each stage and why it won.
struct OptimizeResult {
    PlanResult before, after;
    PlanOptions best;
    Scenario scenario;                           // the copy the worker planned
    CompareTable compare;
    std::vector<std::string> why;                // one line per stage, in the order forecast, crops, trays, calendar
};

// The weekly profit of the plan made with one forecast method (the Forecast tab's bar chart).
struct ForecastProfit {
    ForecastMethod method = ForecastMethod::Auto;
    double weeklyProfit = 0;
    int fellBack = 0;                            // crops where the method could not be fitted, so the automatic choice was used
};

struct AppState {
    // What the person is working on.
    Scenario scenario;
    std::string scenarioPath;                    // the file it came from; empty for a generated one
    std::string dataDir;                         // the folder of the sample scenarios; empty when none was found
    std::vector<std::string> files;              // the .json files in dataDir
    int fileIndex = 0;
    PlanOptions options;
    GeneratorParams generator;                   // the values of the Generate popup
    char saveName[96] = "my_scenario";

    // The last result, with the scenario it was computed from: the tabs draw the two together, and the person may have edited
    // the live scenario since.
    PlanResult result;
    Scenario planned;
    bool hasResult = false;
    FarmCheck check;                             // whether the plan pays; when it does not, the tabs show why instead of the plan
    bool showVerdict = false;                    // open the "farming is not for you" popup on the next frame
    CompareTable compare;
    bool hasCompare = false;
    std::vector<PackerRow> packers;
    bool hasPackers = false;

    // The benchmark tables farm_cli bench wrote (plan 15), for the Scaling part of the Compare tab.
    std::vector<BenchSuiteView> bench;
    std::string benchDir;                        // where they were read from; empty when none were found
    std::string benchStatus;                     // why there are none, for the tab
    int benchSuite = 0;                          // the suite on show

    // The workers (plan 14.2): each gets copies and returns a value; only Optimize also shares its progress (below).
    std::future<PlanResult> pending;
    Scenario pendingScenario;
    std::future<CompareTable> pendingCompare;
    std::future<std::vector<PackerRow>> pendingPackers;
    bool running = false, comparing = false, packing = false;

    // Optimize (Compare & optimize tab): one worker that compares every method and plans with the best ones. The progress is the
    // one thing a worker shares with the window, behind its mutex.
    std::future<OptimizeResult> pendingOptimize;
    std::shared_ptr<OptimizeProgress> optimizeProgress;
    std::chrono::steady_clock::time_point optimizeStart;
    bool optimizing = false, hasOptimize = false;
    bool applyOptimize = true;                   // false in screenshot mode: the figures keep the starting plan
    OptimizeResult optimized;

    // Profit per forecast method (Forecast tab).
    std::future<std::vector<ForecastProfit>> pendingProfits;
    bool profiting = false, hasProfits = false;
    std::vector<ForecastProfit> profits;

    // My farm: the week on show and the playback.
    int farmWeek = 0, farmRack = 0;
    bool farmPlaying = false;
    double farmNextStep = 0;                     // ImGui::GetTime() at which playback shows the next week
    bool dirty = true, autoRun = true, requestRun = false;
    int runsFinished = 0;                        // runs that ended, with a result or with an error (the self-test counts them)

    std::string status;                          // the last error or information line
    bool statusIsError = false;

    // The window.
    float scale = 1;
    bool details = false;                        // "Show details": the expert tables and charts as well as the simple view
    bool showSidebar = true;                     // false: only the selected tab, for the figures of the report
    bool convergenceOnly = false;                // with the sidebar hidden: the convergence chart alone
    bool scalingOnly = false;                    // with the sidebar hidden: the charts of one benchmark suite alone (fig_bench_<suite>)
    int tab = TabOverview;                       // the tab on show
    int requestTab = -1;                         // a tab to select on the next frame
    int forecastCrop = 0;
    int dataSection = 0;                         // Farm data: crops, shelves, contracts, rules or settings
    int dataRow[4] = {0, 0, 0, 0};               // the row selected in each list of Farm data
};

// The options the app starts with: the genetic packer, because that combination gives the best plan.
PlanOptions startingOptions();

// Looks for the data folder and loads the scenario (scenarioFile, or data/default_scenario.json, or the built-in sample farm).
// Returns false, with s.status set, when scenarioFile cannot be used; the app then still holds a usable scenario.
bool initState(AppState& s, const std::string& exeDir, const std::string& scenarioFile);

// Once a frame: collects finished workers and starts a new run when the inputs changed.
void updateState(AppState& s);

// The plan, the comparison and the packer table on this thread; the screenshot mode waits for them.
void runSync(AppState& s);

// The buttons of the Compare and Layout tabs: start a worker unless one is already running (and, for the packers, there is a result).
void startCompare(AppState& s);
void startPackers(AppState& s);
// Optimize: the plan as it is, every method compared, the best of each stage chosen, the plan again with them; applied when done
// (unless s.applyOptimize is false). Profits: the plan once per forecast method.
void startOptimize(AppState& s);
void startForecastProfits(AppState& s);
OptimizeResult optimizeNow(const Scenario& scenario, const PlanOptions& options, OptimizeProgress* progress = nullptr);
int bestRow(const CompareStage& stage);          // the row Optimize picks in a stage of compareAll (Colouring: fewest groups); -1 when none
std::vector<ForecastProfit> forecastProfits(const Scenario& scenario, const PlanOptions& options);

// The whole window: the sidebar and the tab bar.
void drawApp(AppState& s);

// One function per tab (ui_tabs.cpp and ui_views.cpp).
void drawOverview(AppState& s);
void drawFarm(AppState& s);
void drawLayout(AppState& s);
void drawSchedule(AppState& s);
void drawForecast(AppState& s);
void drawConstraints(AppState& s);
void drawCompare(AppState& s);
void drawData(AppState& s);

// ---- helpers the drawing code shares ----------------------------------------------------------------------------------

ImU32 cropColour(int cropId);                    // twelve fixed colours, indexed by cropId % 12
ImU32 textColourOn(ImU32 fill);                  // black or white, by the luminance of the fill
ImU32 darker(ImU32 colour, float factor = 0.6f);
std::string format(const char* fmt, ...);        // printf into a std::string
std::string thousands(double value, int decimals);   // 1234567.5 as "1,234,567.5"
std::string msText(double ms);                   // a time in milliseconds: "0.42 ms", "12.5 ms", "1,234 ms"
void rightText(const std::string& text);         // text flush right in the current table cell
void dimWrapped(const std::string& text);        // wrapped text in the disabled colour
void cropLabel(int cropId, const std::string& name, bool dim);   // a square in the crop's colour, then its name
bool needResult(const AppState& s);              // draws "press Optimize" and returns true when there is no result yet
void setStatus(AppState& s, const std::string& text, bool isError);

// Farmer words for the methods; the technical name (core name()) is shown beside them in small grey type.
const char* friendly(ForecastMethod method);
const char* friendly(KnapsackAlgo algo);
const char* friendly(PackAlgo algo);
const char* friendly(SchedAlgo algo);
// Any row name of compareAll (stage: the stage's name, which tells the exact scheduler from the exact colouring); the name itself
// when unknown, so the result lives as long as coreName.
const char* friendlyMethod(const std::string& coreName, const std::string& stage = "");
const char* friendlyStage(const std::string& stage);       // "Packing" -> "Placing trays"

// One week of the My farm simulation. Income is the value of the lots delivered (due) that week, penalties those of the contract
// lots missed that week, costs the running cost of every tray growing that week; summed over the weeks, income - penalties is
// the plan's net (PlanMetrics::net).
struct FarmWeek {
    double income = 0, cost = 0, penalty = 0, harvestKg = 0;
    long long seedsSown = 0;                     // seeds planted this week
};
std::vector<FarmWeek> farmWeeks(const Scenario& planned, const PlanResult& result);   // weeks 0 .. horizon + longest cycle - 1

// ---- look (ui_style.cpp) ----------------------------------------------------------------------------------------------

struct Theme {
    bool light = false;
    ImU32 page, card, border, raised, track, text, text2, accent, grey;
    ImU32 good, warning, serious, critical, goodText;   // status colours, always shown with a word
};
const Theme& theme();
void applyTheme(bool light, float scale);        // ImGui and ImPlot colours and sizes
void loadFonts();                                // Segoe UI and Segoe UI Semibold when present
void pushBold(float size = 0);                   // the semibold font (or the normal one) at size (0: the current size)
void popBold();

bool beginCard(const char* id, float width = 0, const char* title = nullptr, const char* subtitle = nullptr);   // always call endCard
void sectionTitle(const char* text);             // a section heading (SeparatorText) with the same gap above it as a card
void endCard();
float chartHeight(const AppState& s, float figureHeight);   // a chart's full height in the app (the tab scrolls); figureHeight in a figure
// A tile: a muted label, a big value, a line of detail, and an optional chip (delta > 0 better, < 0 worse, 0 none).
void statTile(const char* id, float width, const char* label, const std::string& value, const std::string& detail, int delta = 0,
              const std::string& deltaText = "");
void chip(const std::string& text, ImU32 dot = 0, ImU32 fill = 0);   // a rounded label; dot draws a small coloured circle first
void meter(float fraction, float width, ImU32 colour = 0, float height = 8);   // a rounded bar over its track
struct BarItem {
    std::string label, sub, value;               // the name, a grey line under it, the number at the bar's tip
    double amount = 0;
    bool emphasis = false;                       // the one accent bar; the rest are grey
    std::string tooltip;
};
void barList(const char* id, const std::vector<BarItem>& items, float labelWidth);   // ranked horizontal bars, values at the tips
// Columns over track columns: grey before firstFuture, accent from it; a dashed reference line when refValue > 0.
void columnChart(const char* id, const std::vector<double>& values, int firstFuture, const std::vector<std::string>& xLabels, double refValue,
                 const std::string& refLabel, float height, const char* unit);
int pillNav(const char* const* names, int count, int selected);   // returns the pill clicked, or -1
bool toggle(const char* label, bool* value);     // a switch
