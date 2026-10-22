#pragma once
#include "source_routes.h"
namespace radio {
bool resolveStation(const char* uuid,SourceRoutes& routes,unsigned& bitrate);
}
