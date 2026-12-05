/*
    Created by Yinghao He on 2026-12-05
*/
#pragma once

#include "Util.hpp"

// Process-wide Embree device. Every mesh and the scene must share one device,
// because a scene can only instance geometry created on the same device.
// The returned handle carries one extra reference; release it with rtcReleaseDevice.
RTCDevice AcquireEmbreeDevice();
