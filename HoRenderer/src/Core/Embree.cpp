/*
    Created by Yinghao He on 2026-12-05
*/
#include "Embree.hpp"

RTCDevice AcquireEmbreeDevice()
{
    // Created once; the static holds one reference for the process lifetime.
    static const RTCDevice device = [] {
        RTCDevice created = rtcNewDevice(nullptr);
        if (!created) throw std::runtime_error("Failed to create Embree device");
        return created;
    }();
    rtcRetainDevice(device);
    return device;
}
