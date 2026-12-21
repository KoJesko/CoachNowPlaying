#pragma once
#include "common.h"

#include <string>

namespace ep {

// The current delivery job, from the telemetry "job" configuration (empty strings = no job). Used by the trip page and
// the destination field of the CarPlay mods. (CoachNowPlaying's passenger.cpp did this together with the coach TV and
// the announcements; EtsNowPlaying only keeps the job itself.)
void JobSet(const std::string& sourceCity, const std::string& destinationCity, float plannedKm);

struct JobView {
    std::wstring source, destination;
    float progress = -1.0f;  // 0..1 along the job, < 0 = unknown
};
JobView JobGet(float navMeters);

}  // namespace ep
