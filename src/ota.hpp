// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cb_sdk.h"
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>

namespace cambold::ota
{
using Progress = std::function<void(std::string, int)>;
struct Package
{
    std::string version, id, contents;
    uint64_t size{};
};
Package inspect(const std::filesystem::path &);
Package verifyPackage(const std::filesystem::path &);
// Explicit read for older cameras that do not advertise an OTA version.
std::string readVersion(cb_t *, std::string serial, const std::atomic<bool> &stop);
void install(cb_t *, std::string serial, const std::filesystem::path &, const std::string &id,
             const std::atomic<bool> &stop, Progress report);
} // namespace cambold::ota
