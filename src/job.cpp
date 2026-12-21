#include "job.h"

#include "log.h"
#include "text_util.h"

#include <algorithm>
#include <mutex>

namespace ep {
namespace {

std::mutex g_mx;
std::wstring g_source, g_dest;
float g_plannedKm = 0.0f;

}  // namespace

void JobSet(const std::string& sourceCity, const std::string& destinationCity, float plannedKm) {
    std::lock_guard<std::mutex> lock(g_mx);
    g_source = ToWide(sourceCity);
    g_dest = ToWide(destinationCity);
    g_plannedKm = plannedKm;
    Logf("JOB '%s' -> '%s', %.0f km", sourceCity.c_str(), destinationCity.c_str(), plannedKm);
}

JobView JobGet(float navMeters) {
    JobView v;
    float planned;
    {
        std::lock_guard<std::mutex> lock(g_mx);
        v.source = g_source;
        v.destination = g_dest;
        planned = g_plannedKm;
    }
    if (planned > 0.5f && navMeters > 0.0f) v.progress = std::clamp(1.0f - navMeters / (planned * 1000.0f), 0.0f, 1.0f);
    return v;
}

}  // namespace ep
