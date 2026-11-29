// ADALM-Pluto over libiio (0.2x C API). libiio is loaded at run time, so the app also
// starts (in --sim mode) on PCs without libiio. Mirrors python/pluto_health/device.py.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "radio.hpp"

bool iio_available(std::string* err = nullptr);
std::vector<FoundDevice> iio_scan(std::string* err = nullptr);
std::unique_ptr<IRadio> open_pluto(const std::string& uri);   // throws std::runtime_error
