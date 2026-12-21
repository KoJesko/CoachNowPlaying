#pragma once
#include "common.h"

#include "scssdk_value.h"

#include <string>

namespace ep {

// Bus job (ETS2 1.61+, telemetry 1.20): configuration "bus_job". Per stage (attribute index):
//   source_stop.name / departure_time.planned, destination_stop.name / arrival_time.planned (game minutes),
//   plus bus.stages.count / bus.stages.current. Everything that arrives is logged (diag.log, "BUSJOB").
// The game's navigation leads to the FINAL stop of the line (checked: Edirne -> Tekirdag -> Istanbul, 288 km planned,
// navigation 288.8 km at the start). The time to the next stop is therefore estimated: the navigation time minus the
// share of the later legs (their planned driving minutes, scaled like the navigation scales the whole remaining line).
struct BusStop {
    std::wstring name;
    int64_t plannedArrival = -1;    // game minutes, -1 = unknown
    int64_t plannedDeparture = -1;  // departure from the source stop of this stage
};
void BusJobConfig(const scs_named_value_t* attributes);       // empty attribute set = no bus job
void BusJobStages(int count, int current);                    // -1 = unchanged
void BusJobLogGameplay(const char* id, const scs_named_value_t* attributes);
bool BusJobActive();
float BusJobPlannedKm();   // 0 = unknown

// Leg of the line the bus is on. navSeconds = game's remaining navigation time (in-game seconds, to the final stop).
struct BusLeg {
    std::wstring nextName, finalName, firstName;
    int stage = 0, count = 0;      // stage index (0 based) and number of stages
    bool last = true;              // the next stop is the final stop
    float nextSeconds = 0.0f;      // in-game seconds to the next stop (estimate; = navSeconds on the last leg)
};
// false without a bus job. Updates the estimate (call regularly; also advances the stage when the next stop was
// clearly passed and the game did not report the new stage).
bool BusJobLeg(uint32_t gameMinutes, float navSeconds, BusLeg& out);
// next stop (current stage) and final stop (last stage); false if unknown
bool BusJobNext(BusStop& out);
bool BusJobFinal(BusStop& out);

}  // namespace ep
