/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "cb_sdk.h"

#include <cstdint>
#include <string>
#include <vector>

class HostRosbagWriter
{
  public:
    HostRosbagWriter();
    ~HostRosbagWriter();

    HostRosbagWriter(const HostRosbagWriter &) = delete;
    HostRosbagWriter &operator=(const HostRosbagWriter &) = delete;

    struct Stats
    {
        bool images = false, imu = false, waiting = false;
        uint64_t pairs_written = 0, imu_written = 0;
        uint64_t source_gaps = 0, pairs_dropped = 0, imu_dropped = 0, stale_pairs = 0, invalid_pairs = 0;
        double image_fps = 0, imu_hz = 0;
        std::string error;
    };

    int start(const std::string &path, bool record_image, bool record_imu,
              unsigned int jpeg_quality, std::string *error, unsigned int camera_fps = 0);
    void stop();
    bool active() const;
    bool record_image() const;
    bool record_imu() const;
    Stats stats() const;

    void submit_frame(std::vector<uint8_t> encoded, uint64_t sequence, uint64_t timestamp_ns);
    void submit_imu(const cb_imu_sample &sample);

  private:
    struct Impl;
    Impl *impl_ = nullptr;
};
