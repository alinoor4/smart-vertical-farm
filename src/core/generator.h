#pragma once
// Seeded sample-data generator (plan section 6). Same parameters, same scenario, on every machine.
#include "model.h"

struct GeneratorParams {
    unsigned long long seed = 42;
    int crops = 12;          // more than 12 creates jittered variants of the catalogue
    int racks = 4;           // rack r uses template r % 4
    bool flat = false;       // constant order history
    double jitter = 0.0;     // relative jitter on numeric crop fields
    int historyWeeks = 156;
    int horizonWeeks = 12;
    double noiseOverride = -1;   // relative noise sigma of the order histories: negative draws it per crop as usual (plan 6.4), otherwise this value for every crop
};

// Time O(crops * historyWeeks). Does not validate: the caller runs validateScenario on the result.
Scenario generateScenario(const GeneratorParams& params);

// Edits that keep ids equal to indices (the app's Farm data tab). removeCrop also drops the crop's order history, contracts and
// conflict pairs and renumbers the rest; copyCrop appends a copy of crop `from`, its order history included, under a new name.
void removeCrop(Scenario& s, int crop);
void copyCrop(Scenario& s, int from);
void removeShelf(Scenario& s, int shelf);
void copyShelf(Scenario& s, int from);
// addCrop appends the sample lettuce as "New crop" with a steady sales history of its usual demand; addShelf appends a shelf one
// level above the top of the last rack (the first shelf of rack 1 when there is none).
void addCrop(Scenario& s);
void addShelf(Scenario& s);
// A farm to fill in by hand: the sample farm's costs and weekly limits, one crop, one shelf, no contracts and no rules.
Scenario newFarm();
// The mean of a crop's sales history, kg a week; setUsualSales scales the history to the new mean, keeping its pattern (a history
// of zeros becomes steady at kg).
double usualSales(const Scenario& s, int crop);
void setUsualSales(Scenario& s, int crop, double kg);
