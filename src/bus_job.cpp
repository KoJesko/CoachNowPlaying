#include "bus_job.h"

#include "log.h"
#include "text_util.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>

namespace ep {
namespace {

std::mutex g_mx;
bool g_active = false;
std::map<int, BusStop> g_dest;   // per stage (attribute index; SCS_U32_NIL -> 0)
int g_stageCount = -1, g_stageCurrent = -1, g_stageIdxAttr = -1, g_stagesAttr = -1;
std::wstring g_firstSource;
float g_plannedKm = 0.0f;
// estimate of the time to the next stop: per stage the navigation seconds that belong to the later legs
int g_baseStage = -1;        // stage the baseline was taken for (-1 = none)
float g_laterNav = 0.0f;     // in-game seconds of the navigation time that belong to the legs after the next stop
int g_minStage = -1;         // stage reached by the estimate (next stop passed, the game did not report the new stage)

std::string ValueText(const scs_value_t& v) {
    char b[96];
    switch (v.type) {
        case SCS_VALUE_TYPE_string: return std::string("\"") + (v.value_string.value ? v.value_string.value : "") + "\"";
        case SCS_VALUE_TYPE_bool: return v.value_bool.value ? "true" : "false";
        case SCS_VALUE_TYPE_s32: snprintf(b, sizeof b, "%d (s32)", v.value_s32.value); return b;
        case SCS_VALUE_TYPE_u32: snprintf(b, sizeof b, "%u (u32)", v.value_u32.value); return b;
        case SCS_VALUE_TYPE_s64: snprintf(b, sizeof b, "%lld (s64)", static_cast<long long>(v.value_s64.value)); return b;
        case SCS_VALUE_TYPE_u64: snprintf(b, sizeof b, "%llu (u64)", static_cast<unsigned long long>(v.value_u64.value)); return b;
        case SCS_VALUE_TYPE_float: snprintf(b, sizeof b, "%.3f (float)", v.value_float.value); return b;
        case SCS_VALUE_TYPE_double: snprintf(b, sizeof b, "%.3f (double)", v.value_double.value); return b;
        default: snprintf(b, sizeof b, "(type %u)", static_cast<unsigned>(v.type)); return b;
    }
}
int64_t IntOf(const scs_value_t& v) {
    switch (v.type) {
        case SCS_VALUE_TYPE_s32: return v.value_s32.value;
        case SCS_VALUE_TYPE_u32: return v.value_u32.value;
        case SCS_VALUE_TYPE_s64: return v.value_s64.value;
        case SCS_VALUE_TYPE_u64: return static_cast<int64_t>(v.value_u64.value);
        case SCS_VALUE_TYPE_float: return static_cast<int64_t>(v.value_float.value);
        case SCS_VALUE_TYPE_double: return static_cast<int64_t>(v.value_double.value);
        default: return -1;
    }
}
// stage the job is in: the channel wins, else the configuration's stage index, else the first stage
int CurrentLocked() {
    if (g_stageCurrent >= 0) return g_stageCurrent;
    if (g_stageIdxAttr >= 0) return g_stageIdxAttr;
    return g_dest.empty() ? -1 : g_dest.begin()->first;
}

}  // namespace

void BusJobConfig(const scs_named_value_t* a) {
    std::lock_guard<std::mutex> lock(g_mx);
    // the game sends the configuration again during a job (e.g. twice right after taking it): same line and same
    // reported stage -> keep the estimate and the stages passed locally
    std::wstring oldKey = g_firstSource;
    for (const auto& d : g_dest) oldKey += L"|" + d.second.name;
    const int oldStage = g_stageIdxAttr;
    g_dest.clear();
    g_stageIdxAttr = -1;
    g_stagesAttr = -1;
    g_firstSource.clear();
    g_plannedKm = 0.0f;
    g_active = a && a->name;
    if (!g_active) {
        g_stageCurrent = -1;
        g_stageCount = -1;
        g_baseStage = -1;
        g_minStage = -1;
        Logf("BUSJOB none");
        return;
    }
    Logf("BUSJOB configuration:");
    for (; a && a->name; ++a) {
        const int idx = a->index == SCS_U32_NIL ? 0 : static_cast<int>(a->index);
        if (a->index == SCS_U32_NIL) Logf("BUSJOB   %s = %s", a->name, ValueText(a->value).c_str());
        else Logf("BUSJOB   %s[%u] = %s", a->name, a->index, ValueText(a->value).c_str());
        if (strcmp(a->name, "destination_stop.name") == 0 && a->value.type == SCS_VALUE_TYPE_string && a->value.value_string.value)
            g_dest[idx].name = ToWide(a->value.value_string.value);
        else if (strcmp(a->name, "destination_stop.arrival_time.planned") == 0)
            g_dest[idx].plannedArrival = IntOf(a->value);
        else if (strcmp(a->name, "source_stop.departure_time.planned") == 0)
            g_dest[idx].plannedDeparture = IntOf(a->value);
        else if (strcmp(a->name, "source_stop.name") == 0 && idx == 0 && a->value.type == SCS_VALUE_TYPE_string && a->value.value_string.value)
            g_firstSource = ToWide(a->value.value_string.value);
        else if (strcmp(a->name, "planned_distance.km") == 0) g_plannedKm = static_cast<float>(IntOf(a->value));
        else if (strcmp(a->name, "bus.stages.current") == 0 || strcmp(a->name, "stage_idx") == 0) g_stageIdxAttr = static_cast<int>(IntOf(a->value));
        else if (strcmp(a->name, "bus.stages.count") == 0 || strcmp(a->name, "stages") == 0) g_stagesAttr = static_cast<int>(IntOf(a->value));
    }
    std::wstring key = g_firstSource;
    for (const auto& d : g_dest) key += L"|" + d.second.name;
    if (key != oldKey || g_stageIdxAttr != oldStage) {
        g_baseStage = -1;
        g_minStage = -1;
        Logf("BUSJOB new line or stage: estimate reset");
    }
}

void BusJobStages(int count, int current) {
    std::lock_guard<std::mutex> lock(g_mx);
    if (count >= 0 && count != g_stageCount) { g_stageCount = count; Logf("BUSJOB channel bus.stages.count = %d", count); }
    if (current >= 0 && current != g_stageCurrent) { g_stageCurrent = current; Logf("BUSJOB channel bus.stages.current = %d", current); }
}

void BusJobLogGameplay(const char* id, const scs_named_value_t* a) {
    Logf("GAMEPLAY %s", id ? id : "?");
    for (; a && a->name; ++a) {
        if (a->index == SCS_U32_NIL) Logf("GAMEPLAY   %s = %s", a->name, ValueText(a->value).c_str());
        else Logf("GAMEPLAY   %s[%u] = %s", a->name, a->index, ValueText(a->value).c_str());
    }
}

bool BusJobActive() { std::lock_guard<std::mutex> lock(g_mx); return g_active; }

float BusJobPlannedKm() { std::lock_guard<std::mutex> lock(g_mx); return g_active ? g_plannedKm : 0.0f; }

bool BusJobLeg(uint32_t gameMinutes, float navSeconds, BusLeg& out) {
    std::lock_guard<std::mutex> lock(g_mx);
    if (!g_active || g_dest.empty()) return false;
    const int lastIdx = g_dest.rbegin()->first;
    out.count = static_cast<int>(g_dest.size());
    out.finalName = g_dest.rbegin()->second.name;
    out.firstName = g_firstSource;
    for (int pass = 0; pass < 2; ++pass) {
        int cur = std::min(std::max(CurrentLocked(), g_minStage), lastIdx);
        auto it = g_dest.find(cur);
        if (it == g_dest.end()) it = g_dest.begin();
        cur = it->first;
        out.stage = cur;
        out.nextName = it->second.name;
        out.last = cur >= lastIdx;
        if (out.last || navSeconds <= 0.0f) {
            out.nextSeconds = navSeconds;
            return true;
        }
        if (g_baseStage != cur) {
            // planned driving minutes: the rest of this leg and the legs after it
            auto drive = [](const BusStop& s) { return s.plannedArrival >= 0 && s.plannedDeparture >= 0 && s.plannedArrival > s.plannedDeparture ? double(s.plannedArrival - s.plannedDeparture) : 0.0; };
            double later = 0.0;
            for (auto j = std::next(it); j != g_dest.end(); ++j) later += drive(j->second);
            double here = drive(it->second);
            const int64_t now = gameMinutes;
            if (here > 0.0 && now > it->second.plannedDeparture && it->second.plannedArrival > now)   // loaded during the leg
                here = std::min(here, double(it->second.plannedArrival - now));
            g_laterNav = here + later > 0.0 ? static_cast<float>(navSeconds * later / (here + later)) : 0.0f;
            g_baseStage = cur;
            Logf("BUSJOB estimate stage %d ('%ls'): navigation %.0f s, planned %.0f + %.0f min -> later legs %.0f s, next stop in %.0f s",
                 cur, it->second.name.c_str(), navSeconds, here, later, g_laterNav, navSeconds - g_laterNav);
        }
        out.nextSeconds = navSeconds - g_laterNav;
        // clearly past the next stop (the game did not report the new stage): continue with the next leg
        if (out.nextSeconds < -180.0f && pass == 0) {
            g_minStage = std::next(it) != g_dest.end() ? std::next(it)->first : cur;
            g_baseStage = -1;
            Logf("BUSJOB stop '%ls' passed (estimate %.0f s), next leg", it->second.name.c_str(), out.nextSeconds);
            continue;
        }
        out.nextSeconds = std::max(0.0f, out.nextSeconds);
        return true;
    }
    return true;
}

bool BusJobNext(BusStop& out) {
    std::lock_guard<std::mutex> lock(g_mx);
    if (!g_active || g_dest.empty()) return false;
    const int cur = std::min(std::max(CurrentLocked(), g_minStage), g_dest.rbegin()->first);
    auto it = g_dest.find(cur);
    if (it == g_dest.end()) it = g_dest.begin();
    out = it->second;
    return true;
}

bool BusJobFinal(BusStop& out) {
    std::lock_guard<std::mutex> lock(g_mx);
    if (!g_active || g_dest.empty()) return false;
    out = g_dest.rbegin()->second;
    return true;
}

}  // namespace ep
