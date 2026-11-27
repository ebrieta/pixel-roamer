#pragma once
#include "source_routes.h"
#include "network_clock.h"
namespace radio {
bool resolveStation(const char* uuid,SourceRoutes& routes,unsigned& bitrate,network::CancelCheck cancelled);
}
