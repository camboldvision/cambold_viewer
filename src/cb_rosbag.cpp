/* SPDX-License-Identifier: Apache-2.0 */

#include <cambold/example/camera_h264_decoder.hpp>
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../third_party/stb/stb_image_write.h"

#include "cb_rosbag.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#include <minibag/bag.h>
#include <sensor_msgs/CompressedImage.hxx>
#include <sensor_msgs/Imu.hxx>

namespace
{

using Clock = std::chrono::steady_clock;

struct WriteRate
{
    uint64_t first = 0, last = 0;
    Clock::time_point started{};
    std::deque<Clock::time_point> times;

    void add(uint64_t stamp)
    {
        const auto now = Clock::now();
        if (!first)
        {
            first = stamp;
            started = now;
        }
        last = stamp;
        times.push_back(now);
        while (now - times.front() > std::chrono::seconds(2))
            times.pop_front();
    }

    double rate(uint64_t count, bool active) const
    {
        if (!active)
            return last > first ? 1e9 * (count - 1) / (last - first) : 0;
        if (times.size() < 2)
            return 0;
        auto now = Clock::now();
        if (now - times.back() > std::chrono::seconds(1))
            return 0;
        // IMU samples are written in bursts between pairs. Count them over
        // the full window, including the gaps between consecutive bursts.
        const auto cutoff = now - std::chrono::seconds(2);
        const auto begin = std::lower_bound(times.begin(), times.end(), cutoff);
        const double seconds = std::chrono::duration<double>(now - std::max(started, cutoff)).count();
        return (times.end() - begin) / std::max(1.0, seconds);
    }
};

void jpeg_writer(void *context, void *data, int size)
{
    auto &bytes = *static_cast<std::vector<uint8_t> *>(context);
    const auto *begin = static_cast<const uint8_t *>(data);
    bytes.insert(bytes.end(), begin, begin + size);
}

miniros::Time ros_time(uint64_t timestamp_ns)
{
    miniros::Time result;
    result.fromNSec(timestamp_ns);
    return result;
}

} // namespace

struct HostRosbagWriter::Impl
{
    struct Frame
    {
        std::vector<uint8_t> encoded;
        uint64_t sequence = 0;
        uint64_t timestamp_ns = 0;
        std::vector<uint8_t> left, right;
        bool ready = false;
    };

    // Keep one owner for the ROS file. Encoders can finish out of order, but the
    // writer always reads the front of the original capture queue.
    using FramePtr = std::shared_ptr<Frame>;
    std::mutex mutex;
    std::condition_variable work, output;
    std::deque<FramePtr> frames, jobs;
    std::deque<cb_imu_sample> imu;
    std::vector<std::thread> encoders;
    std::thread writer;
    minibag::Bag bag;
    bool stopping = false;
    std::atomic<bool> active_value{false};
    std::atomic<bool> record_image_value{false};
    std::atomic<bool> record_imu_value{false};
    unsigned int quality = 90;
    uint64_t period_ns = 0;
    uint64_t last_frame_ns = 0, last_sequence = 0, last_imu_ns = 0, last_imu_sequence = 0;
    FramePtr first;
    Stats counters;
    WriteRate image_rate, imu_rate;

    static constexpr size_t frame_capacity = 24;
    static constexpr size_t imu_capacity = 4096;
    static constexpr uint64_t preroll_ns = 150000000;
    static constexpr uint64_t imu_break_ns = 50000000;
    static constexpr uint64_t reorder_ns = 350000000;

    bool encode_crop(Frame &frame, CameraH264Decoder &decoder,
                     std::vector<uint8_t> &rgb, std::vector<uint8_t> &eye)
    {
        constexpr int width = CameraH264Decoder::width, height = CameraH264Decoder::height;
        if (frame.encoded.size() >= 2 && frame.encoded[0] == 0xff && frame.encoded[1] == 0xd8)
        {
            int w = 0, h = 0, channels = 0;
            const int n = static_cast<int>(frame.encoded.size());
            if (!stbi_info_from_memory(frame.encoded.data(), n, &w, &h, &channels) ||
                w != width || h != height)
                return false;
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
                stbi_load_from_memory(frame.encoded.data(), n, &w, &h, &channels, 3), stbi_image_free);
            if (!pixels || w != width || h != height) return false;
            rgb.assign(pixels.get(), pixels.get() + size_t(w) * h * 3);
        }
        else if (!decoder.decode(frame.encoded, rgb, 3))
            return false;

        const size_t row = size_t(width / 2) * 3;
        eye.resize(row * height);
        for (int side = 0; side < 2; ++side)
        {
            auto &bytes = side == 0 ? frame.left : frame.right;
            bytes.reserve(frame.encoded.size() / 2);
            for (int y = 0; y < height; ++y)
                std::memcpy(eye.data() + y * row, rgb.data() + (2 * y + side) * row, row);
            if (!stbi_write_jpg_to_func(jpeg_writer, &bytes, width / 2, height, 3, eye.data(),
                                        static_cast<int>(quality)))
                return false;
        }
        return true;
    }

    void encode_loop()
    {
        // Release the codec and COM before thread teardown and its loader lock.
        CameraH264Decoder decoder;
        std::vector<uint8_t> rgb, eye;
        for (;;)
        {
            FramePtr frame;
            {
                std::unique_lock<std::mutex> lock(mutex);
                work.wait(lock, [this] { return stopping || !jobs.empty(); });
                if (jobs.empty())
                    return;
                frame = std::move(jobs.front());
                jobs.pop_front();
            }
            bool ok = false;
            try
            {
                ok = encode_crop(*frame, decoder, rgb, eye);
            }
            catch (const std::exception &)
            {
                // Always release the writer, even when decoding or allocating fails.
            }
            std::vector<uint8_t>().swap(frame->encoded);
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (!ok)
                {
                    frame->left.clear();
                    if (counters.error.empty())
                        counters.error = "Failed to decode UVC video or encode the stereo image pair";
                }
                frame->ready = true;
            }
            output.notify_one();
        }
    }

    void enqueue(const FramePtr &frame)
    {
        if (last_sequence && frame->sequence > last_sequence + 1)
            counters.source_gaps += frame->sequence - last_sequence - 1;
        last_sequence = frame->sequence;
        last_frame_ns = frame->timestamp_ns;
        if (frames.size() >= frame_capacity)
        {
            ++counters.pairs_dropped;
            return;
        }
        frames.push_back(frame);
        jobs.push_back(frame);
        work.notify_one();
    }

    void begin_video()
    {
        // Retain only the continuous IMU lead-in to the first real exposure.
        // The camera can pause IMU delivery while the UVC endpoint starts.
        while (!imu.empty() && imu.front().timestamp_monotonic_ns + preroll_ns < first->timestamp_ns)
            imu.pop_front();
        counters.waiting = false;
        enqueue(first);
        first.reset();
    }

    void submit_frame(FramePtr frame)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!active_value || stopping || !counters.images)
            return;
        const auto stamp = frame->timestamp_ns;
        if (!stamp || !frame->sequence || frame->encoded.empty() || stamp <= last_frame_ns ||
            frame->sequence == last_sequence)
        {
            ++counters.invalid_pairs;
            return;
        }
        if (counters.waiting)
        {
            // A reopened UVC stream may deliver one cached buffer, even if
            // the device counter continues across starts. Check the next
            // exposure before committing either stream to the file.
            if (!first)
            {
                first = std::move(frame);
                return;
            }
            if (stamp <= first->timestamp_ns || frame->sequence <= first->sequence ||
                stamp - first->timestamp_ns > period_ns * 2 + 10000000 ||
                first->timestamp_ns + reorder_ns + period_ns < last_imu_ns)
            {
                ++counters.stale_pairs;
                first = std::move(frame);
                begin_video();
                output.notify_one();
                return;
            }
            begin_video();
        }
        enqueue(frame);
        output.notify_one();
    }

    void submit_imu(const cb_imu_sample &sample)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!active_value || stopping || !counters.imu)
            return;
        const uint64_t stamp = sample.timestamp_monotonic_ns;
        if (stamp <= last_imu_ns)
        {
            ++counters.imu_dropped;
            return;
        }
        if (counters.waiting)
        {
            if (stamp - last_imu_ns > imu_break_ns)
                imu.clear();
            while (!imu.empty() && imu.front().timestamp_monotonic_ns + preroll_ns +
                   reorder_ns + period_ns * 2 < stamp)
                imu.pop_front();
        }
        else if (last_imu_sequence && sample.sequence > last_imu_sequence + 1)
            counters.imu_dropped += sample.sequence - last_imu_sequence - 1;
        last_imu_ns = stamp;
        last_imu_sequence = sample.sequence;
        if (imu.size() >= imu_capacity)
        {
            ++counters.imu_dropped;
            return;
        }
        imu.push_back(sample);
        if (!counters.waiting)
            output.notify_one();
    }

    void write_frame(Frame &frame)
    {
        const miniros::Time stamp = ros_time(frame.timestamp_ns);
        sensor_msgs::CompressedImage left;
        left.header.seq = static_cast<uint32_t>(frame.sequence);
        left.header.stamp = stamp;
        left.header.frame_id = "camera_left_optical";
        left.format = "jpeg";
        left.data = std::move(frame.left);

        sensor_msgs::CompressedImage right;
        right.header.seq = static_cast<uint32_t>(frame.sequence);
        right.header.stamp = stamp;
        right.header.frame_id = "camera_right_optical";
        right.format = "jpeg";
        right.data = std::move(frame.right);

        bag.write("/camera/left/image/compressed", stamp, left);
        bag.write("/camera/right/image/compressed", stamp, right);
    }

    void write_imu(const cb_imu_sample &sample)
    {
        const miniros::Time stamp = ros_time(sample.timestamp_monotonic_ns);
        sensor_msgs::Imu message;
        message.header.seq = static_cast<uint32_t>(sample.sequence);
        message.header.stamp = stamp;
        message.header.frame_id = "imu_link";
        message.orientation_covariance[0] = -1.0;
        message.angular_velocity.x = sample.gyro[0];
        message.angular_velocity.y = sample.gyro[1];
        message.angular_velocity.z = sample.gyro[2];
        message.linear_acceleration.x = sample.accel[0];
        message.linear_acceleration.y = sample.accel[1];
        message.linear_acceleration.z = sample.accel[2];
        bag.write("/imu/data", stamp, message);
    }

    bool next_is_image() const
    {
        return !frames.empty() && (imu.empty() ||
            frames.front()->timestamp_ns <= imu.front().timestamp_monotonic_ns);
    }

    bool can_write() const
    {
        if (frames.empty() && imu.empty())
            return stopping;
        if (counters.waiting)
            return false;
        if (next_is_image())
        {
            const auto &frame = frames.front();
            return frame->ready && (stopping || !counters.imu ||
                last_imu_ns >= frame->timestamp_ns || last_frame_ns - frame->timestamp_ns >= reorder_ns);
        }
        // USB IMU packets normally lead UVC by several exposures. Bound the
        // wait so that a stalled camera cannot block IMU recording indefinitely.
        const auto stamp = imu.front().timestamp_monotonic_ns;
        return stopping || !counters.images || stamp <= last_frame_ns || last_imu_ns - stamp >= reorder_ns;
    }

    void write_loop()
    {
        for (;;)
        {
            FramePtr frame;
            cb_imu_sample sample{};
            {
                std::unique_lock<std::mutex> lock(mutex);
                output.wait(lock, [this] { return can_write(); });
                if (frames.empty() && imu.empty())
                    break;
                if (next_is_image())
                {
                    frame = std::move(frames.front());
                    frames.pop_front();
                    if (frame->left.empty())
                    {
                        ++counters.pairs_dropped;
                        continue;
                    }
                }
                else
                {
                    sample = imu.front();
                    imu.pop_front();
                }
            }
            try
            {
                if (frame)
                    write_frame(*frame);
                else
                    write_imu(sample);
                std::lock_guard<std::mutex> lock(mutex);
                if (frame)
                {
                    ++counters.pairs_written;
                    image_rate.add(frame->timestamp_ns);
                }
                else
                {
                    ++counters.imu_written;
                    imu_rate.add(sample.timestamp_monotonic_ns);
                }
            }
            catch (const std::exception &e)
            {
                std::lock_guard<std::mutex> lock(mutex);
                counters.error = std::string("rosbag write failed: ") + e.what();
                counters.pairs_dropped += frames.size() + (frame ? 1 : 0);
                counters.imu_dropped += imu.size() + (frame ? 0 : 1);
                stopping = true;
                jobs.clear();
                work.notify_all();
                break;
            }
        }
    }

    Stats stats()
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto result = counters;
        result.image_fps = image_rate.rate(result.pairs_written, active_value);
        result.imu_hz = imu_rate.rate(result.imu_written, active_value);
        return result;
    }

    int start(const std::string &path, bool record_image, bool record_imu,
              unsigned int quality_value, std::string *error_out, unsigned int camera_fps)
    {
        if (path.empty() || (!record_image && !record_imu))
            return -EINVAL;
        if (active_value)
            return -EBUSY;
        try
        {
            bag.open(path, minibag::bagmode::Write);
            bag.setCompression(minibag::compression::Uncompressed);
            bag.setChunkThreshold(4U * 1024U * 1024U);
            {
                std::lock_guard<std::mutex> lock(mutex);
                counters = {};
                counters.images = record_image;
                counters.imu = record_imu;
                counters.waiting = record_image;
                image_rate = {};
                imu_rate = {};
                last_frame_ns = last_sequence = last_imu_ns = last_imu_sequence = 0;
                period_ns = 1000000000ULL / (camera_fps ? camera_fps : 20);
                quality = std::clamp(quality_value, 1U, 100U);
                stopping = false;
            }
            if (record_image)
            {
                const unsigned threads = std::clamp(std::thread::hardware_concurrency() / 2, 2u, 6u);
                for (unsigned i = 0; i < threads; ++i)
                    encoders.emplace_back(&Impl::encode_loop, this);
            }
            writer = std::thread(&Impl::write_loop, this);
            record_image_value = record_image;
            record_imu_value = record_imu;
            active_value = true;
            return 0;
        }
        catch (const std::exception &exception)
        {
            if (error_out)
                *error_out = exception.what();
            stop();
            return -EIO;
        }
    }

    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!writer.joinable() && encoders.empty() && !bag.isOpen())
                return;
            if (counters.waiting)
            {
                if (first && last_imu_ns && first->timestamp_ns + reorder_ns >= last_imu_ns &&
                    last_imu_ns + reorder_ns >= first->timestamp_ns)
                    begin_video();
                else
                {
                    if (first)
                        ++counters.stale_pairs;
                    first.reset();
                    imu.clear();
                    counters.waiting = false;
                    counters.error = "No current camera frames received";
                }
            }
            stopping = true;
        }
        work.notify_all();
        output.notify_one();
        for (auto &encoder : encoders)
            encoder.join();
        encoders.clear();
        if (writer.joinable())
            writer.join();
        try
        {
            bag.close();
        }
        catch (const std::exception &e)
        {
            std::lock_guard<std::mutex> lock(mutex);
            counters.error = std::string("rosbag close failed: ") + e.what();
        }
        std::lock_guard<std::mutex> lock(mutex);
        frames.clear();
        jobs.clear();
        imu.clear();
        if (counters.imu && !counters.imu_written && counters.error.empty())
            counters.error = "No IMU samples recorded";
        active_value = false;
        record_image_value = false;
        record_imu_value = false;
    }
};

HostRosbagWriter::HostRosbagWriter() : impl_(new Impl) {}
HostRosbagWriter::~HostRosbagWriter()
{
    if (impl_)
    {
        impl_->stop();
        delete impl_;
    }
}

int HostRosbagWriter::start(const std::string &path, bool record_image, bool record_imu,
                            unsigned int quality, std::string *error, unsigned int camera_fps)
{
    return impl_->start(path, record_image, record_imu, quality, error, camera_fps);
}

void HostRosbagWriter::stop()
{
    impl_->stop();
}
bool HostRosbagWriter::active() const
{
    return impl_->active_value;
}
bool HostRosbagWriter::record_image() const
{
    return impl_->record_image_value;
}
bool HostRosbagWriter::record_imu() const
{
    return impl_->record_imu_value;
}

HostRosbagWriter::Stats HostRosbagWriter::stats() const
{
    return impl_->stats();
}

void HostRosbagWriter::submit_frame(std::vector<uint8_t> encoded, uint64_t sequence,
                                    uint64_t timestamp_ns)
{
    auto frame = std::make_shared<Impl::Frame>();
    frame->encoded = std::move(encoded);
    frame->sequence = sequence;
    frame->timestamp_ns = timestamp_ns;
    impl_->submit_frame(std::move(frame));
}

void HostRosbagWriter::submit_imu(const cb_imu_sample &sample)
{
    impl_->submit_imu(sample);
}
