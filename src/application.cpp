/* SPDX-License-Identifier: Apache-2.0 */
#include "application.hpp"
#include "cb_protocol.h"
#include <cambold/example/camera_h264_decoder.hpp>
#include "single_instance.hpp"
#include "ui_embedded.hpp"
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <utility>
#ifdef _WIN32
#include "resource.h"
#include <dwmapi.h>
#endif

namespace cambold::viewer
{
namespace
{

std::string resource_path(const std::string &request_path)
{
    std::string path = request_path;
    /* WebView backends do not all pass the same form to fetchResource():
     * some use "/vendor/...", others pass the complete choc.localhost URL.
     * Normalize both forms before looking up the embedded asset. */
    const auto scheme = path.find("://");
    if (scheme != std::string::npos)
    {
        const auto slash = path.find('/', scheme + 3);
        path = slash == std::string::npos ? "/" : path.substr(slash);
    }
    const auto query = path.find('?');
    if (query != std::string::npos)
        path.resize(query);
    if (path.empty() || path.front() != '/')
        path.insert(path.begin(), '/');
    return path;
}

cb_ui::EmbeddedResource find_resource(std::string path)
{
    if (path == "/xterm.js")
        path = "/vendor/xterm/xterm.js";
    if (path == "/xterm.css")
        path = "/vendor/xterm/xterm.css";
    if (path.empty() || path == "/")
        path = "/index.html";
    for (std::size_t i = 0; i < cb_ui::resource_count; ++i)
        if (path == cb_ui::resources[i].path)
            return cb_ui::resources[i];
    return {};
}

} // namespace

ViewerApplication::ViewerApplication(SingleInstance &instance, std::string control,
                                     std::string debug, std::string device_id)
    : instance_(instance), control_port_(std::move(control)), debug_port_(std::move(debug)),
      selected_device_id_(std::move(device_id))
{
    instance_.register_window(window_.getWindowHandle());
    window_.setWindowTitle(window_title_);
    // macOS creates a fixed-size window unless resizing is explicitly enabled.
    window_.setResizable(true);
#ifdef _WIN32
    const auto module = GetModuleHandleW(nullptr);
    const auto window = static_cast<HWND>(window_.getWindowHandle());
    // Older Windows SDK headers omit this attribute; unsupported systems
    // simply retain their native title-bar appearance.
    constexpr DWORD use_immersive_dark_mode = 20;
    const BOOL dark_title_bar = TRUE;
    DwmSetWindowAttribute(window, use_immersive_dark_mode, &dark_title_bar,
                          sizeof(dark_title_bar));
    // Shared resource handles live for the process lifetime. Use both
    // sizes so the title bar and task switcher select the native icon.
    const auto large_icon =
        LoadImageW(module, MAKEINTRESOURCEW(IDI_CAMBOLD), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                   GetSystemMetrics(SM_CYICON), LR_SHARED);
    const auto small_icon =
        LoadImageW(module, MAKEINTRESOURCEW(IDI_CAMBOLD), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                   GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    if (large_icon)
        SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(large_icon));
    if (small_icon)
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small_icon));
#endif
    window_.centreWithSize(1200, 800);
    window_.setMinimumSize(860, 620);
    window_.windowClosed = [] { choc::messageloop::stop(); };
    state_.selected_device_id = selected_device_id_;
    state_.notify_disparity = [this, weak = std::weak_ptr<int>(ui_lifetime_)] {
        choc::messageloop::postMessage([this, weak] {
            if (!weak.expired() && webview_)
                webview_->evaluateJavascript("window.requestDisparity?.()");
        });
    };
#if CB_VIEWER_ROSBAG
    state_.local_bag_writer = &local_bag_;
#endif
}

ViewerApplication::~ViewerApplication()
{
    ota_stop_ = true;
    if (ota_thread_.joinable()) ota_thread_.join();
    ui_lifetime_.reset();
#if CB_VIEWER_VIDEO
    {
        std::lock_guard<std::mutex> lock(video_mutex_);
        video_stopping_ = true;
    }
    video_wake_.notify_one();
    if (video_thread_.joinable()) video_thread_.join();
#endif
#if CB_VIEWER_ROSBAG
    stop_local_bag_locked();
#endif
#if CB_VIEWER_VIDEO
    if (uvc_)
        cb_video_close(uvc_);
    reset_preview(false);
#endif
    if (state_.host)
        cb_close(state_.host);
}

void ViewerApplication::run()
{
    choc::ui::setWindowsDPIAwareness();
    choc::messageloop::initialise();
#if CB_VIEWER_VIDEO
    try
    {
        ensure_host();
        if (!uvc_)
            reopen_uvc_for_current_device();
        if (!video_thread_.joinable())
            video_thread_ = std::thread(&ViewerApplication::video_loop, this);
    }
    catch (const std::exception &error)
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        state_.last_error = std::string("UVC setup: ") + error.what();
    }
#endif
    setup_webview();
    window_.setVisible(true);
    window_.toFront();

    timer_ = std::make_unique<choc::messageloop::Timer>(
        250,
        [this]()
        {
            if (instance_.take_activation_request())
            {
                window_.setVisible(true);
#ifdef _WIN32
                const auto window = static_cast<HWND>(window_.getWindowHandle());
                if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
                SetForegroundWindow(window);
                window_.toFront();
#elif defined(__linux__)
                gtk_window_present(GTK_WINDOW(window_.getWindowHandle()));
#else
                window_.toFront();
#endif
            }
            ensure_host();
            update_port_snapshot();
            return true;
        });
    choc::messageloop::run();
    timer_.reset();
}
void ViewerApplication::reopen_uvc_for_current_device()
{
#if CB_VIEWER_VIDEO
    cb_video_t *replacement = nullptr;
    cb_video_open_options options{};
    options.struct_size = sizeof(options);
    options.flags = CB_VIDEO_ALLOW_MJPEG;
    options.device_id = selected_device_id_.empty() ? nullptr : selected_device_id_.c_str();
    options.host = state_.host;
    options.callback = &ViewerApplication::uvc_frame_callback;
    options.user = this;
    const int rc = cb_video_open_ex(&options, &replacement);
    cb_video_t *previous = nullptr;
    {
        std::lock_guard<std::mutex> lock(video_mutex_);
        previous = uvc_;
        uvc_ = (rc == 0) ? replacement : nullptr;
    }
    if (previous)
        cb_video_close(previous);
    if (rc != 0)
    {
        std::lock_guard<std::mutex> state_lock(state_.mutex);
        state_.last_error = "unable to create host SDK UVC session";
    }
#endif
}

bool ViewerApplication::select_device(const std::string &device_id, std::string *error)
{
    if (ota_running_) {
        if (error) *error = "Firmware update in progress";
        return false;
    }
    if (device_id == selected_device_id_ && state_.host)
        return true;

#if CB_VIEWER_ROSBAG
    {
        std::lock_guard<std::mutex> bag_lock(local_bag_mutex_);
        stop_local_bag_locked();
    }
#endif
#if CB_VIEWER_VIDEO
    reset_preview(false);
    // The video thread owns start/stop. Join it before releasing the
    // previous host so it cannot race a pending ReadSample or a reopen.
    if (video_thread_.joinable())
    {
        {
            std::lock_guard<std::mutex> lock(video_mutex_);
            video_changed_ = false;
            video_stopping_ = true;
            ++video_revision_;
        }
        video_wake_.notify_one();
        video_thread_.join();
        video_stopping_ = false;
    }
    if (uvc_) cb_video_close(uvc_);
    uvc_ = nullptr;
#endif
    if (state_.host)
    {
        cb_close(state_.host);
        state_.host = nullptr;
    }
    selected_device_id_ = device_id;
    multiple_devices_blocked_ = false;
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        state_.connection = ConnectionState::Offline;
        state_.imu_enabled = false;
        state_.device_config = {};
        state_.frame_rates.clear();
        state_.stereo_status = {};
        state_.stereo_modes.clear();
        state_.control_port.clear();
        state_.debug_port.clear();
        state_.device_name.clear();
        state_.device_id.clear();
        state_.device_serial.clear();
        state_.selected_device_id = selected_device_id_;
        state_.protocol_version.clear();
        state_.ota_version.clear();
        state_.ota_checked = false;
        ++state_.connection_epoch;
        state_.capabilities = 0;
        state_.metrics = "{}";
        state_.calibration_replies.clear();
        state_.epipolar_replies.clear();
        state_.last_result = selected_device_id_.empty() ? "searching for camera"
                                                         : ("connecting to " + selected_device_id_);
        state_.last_error.clear();
        state_.native_uvc = false;
        state_.image_fps = 0;
        state_.last_image_tick = 0;
        state_.rate_image_count = 0;
        state_.uvc_busy = false;
        state_.uvc_error.clear();
        state_.local_bag_active = false;
    }
    {
        std::lock_guard<std::mutex> frame_lock(state_.disparity_mutex);
        state_.disparity_frame.clear();
    }
    ensure_host();
#if CB_VIEWER_VIDEO
    if (!uvc_)
        reopen_uvc_for_current_device();
    if (!video_thread_.joinable())
        video_thread_ = std::thread(&ViewerApplication::video_loop, this);
#endif
    update_port_snapshot();
    if (error)
        error->clear();
    return true;
}

void ViewerApplication::ensure_host()
{
    if (state_.host)
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        if (state_.connection != ConnectionState::Online)
            state_.connection = ConnectionState::Waiting;
        return;
    }

    if (selected_device_id_.empty())
    {
        size_t count = 0;
        const int enum_rc = cb_enumerate_devices(nullptr, &count);
        if ((enum_rc == 0 || enum_rc == -ENOSPC) && count > 1)
        {
            multiple_devices_blocked_ = true;
            std::lock_guard<std::mutex> lock(state_.mutex);
            state_.connection = ConnectionState::Offline;
            state_.last_result = "multiple cameras detected; select one to connect";
            state_.last_error = "Multiple cameras detected; select a camera from the device list.";
            return;
        }
        if ((enum_rc == 0 || enum_rc == -ENOSPC) && count == 1)
        {
            cb_device_desc only{};
            only.struct_size = sizeof(only);
            size_t one = 1;
            if (cb_enumerate_devices(&only, &one) == 0 && one == 1 && only.id[0] != '\0')
            {
                selected_device_id_ = only.id;
                std::lock_guard<std::mutex> lock(state_.mutex);
                state_.selected_device_id = selected_device_id_;
            }
        }
        multiple_devices_blocked_ = false;
    }

    cb_open_options options{};
    options.struct_size = sizeof(options);
    options.device_id = selected_device_id_.empty() ? nullptr : selected_device_id_.c_str();
    options.control_port = control_port_.empty() ? nullptr : control_port_.c_str();
    options.control_baudrate = 115200;
    options.callback = host_event;
    options.user = &state_;

    cb_t *candidate = nullptr;
    const int result = cb_open_ex(&options, &candidate);
    if (result != 0)
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        state_.connection = ConnectionState::Offline;
        state_.last_error = "cannot create host transport: " + std::to_string(result);
        return;
    }

    state_.host = candidate;
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        state_.connection = ConnectionState::Waiting;
        state_.last_result = "searching for control bulk interface";
        state_.last_error.clear();
    }
#if CB_VIEWER_VIDEO
    if (!video_thread_.joinable())
        reopen_uvc_for_current_device();
#endif
    (void)cb_debug_open(candidate, debug_port_.empty() ? nullptr : debug_port_.c_str(), 115200);
}

void ViewerApplication::update_port_snapshot()
{
    if (!state_.host)
        return;
    char path[128]{};
    const int control_result = cb_get_control_port(state_.host, path, sizeof(path));
    const std::string control = control_result >= 0 ? path : std::string();
    path[0] = '\0';
    const int debug_result = cb_get_debug_port(state_.host, path, sizeof(path));
    const std::string debug = debug_result >= 0 ? path : std::string();
    char name[512]{};
    const int name_result = cb_get_device_name(state_.host, name, sizeof(name));
    const std::string device_name = name_result >= 0 ? name : std::string();
    char dev_id[128]{};
    const int id_result = cb_get_device_id(state_.host, dev_id, sizeof(dev_id));
    const std::string device_id = id_result >= 0 ? dev_id : std::string();
    char dev_serial[128]{};
    const int serial_result = cb_get_device_serial(state_.host, dev_serial, sizeof(dev_serial));
    const std::string device_serial = serial_result >= 0 ? dev_serial : std::string();
    cb_device_info info{};
    info.struct_size = sizeof(info);
    std::string proto;
    uint32_t caps = 0;
    if (cb_get_device_info(state_.host, &info) == 0 && info.protocol_major > 0)
    {
        proto = std::to_string(info.protocol_major) + "." + std::to_string(info.protocol_minor);
        caps = info.capabilities;
    }
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        state_.control_port = control;
        state_.debug_port = debug;
        state_.device_name = device_name;
        state_.device_id = device_id;
        if (state_.device_serial != device_serial)
        {
            state_.ota_version.clear();
            state_.ota_checked = false;
            ++state_.connection_epoch;
        }
        state_.device_serial = device_serial;
        state_.selected_device_id = selected_device_id_;
        state_.protocol_version = proto;
        state_.capabilities = caps;
        if (state_.connection == ConnectionState::Online && !device_serial.empty() &&
            device_serial == info.serial && (caps & CB_CAP_OTA_VERSION))
        {
            state_.ota_version = info.ota_version;
            state_.ota_checked = true;
        }
    }
    std::string title = device_name.empty() ? "CamBold" : device_name;
    if (!device_serial.empty())
        title += " (" + device_serial + ")";
    else if (!device_id.empty())
        title += " (" + device_id + ")";
    if (title != window_title_)
    {
        window_title_ = title;
        window_.setWindowTitle(window_title_);
    }
}

void ViewerApplication::setup_webview()
{
    choc::ui::WebView::Options options;
    options.enableDebugMode = false;
    options.webviewIsReady = [this](choc::ui::WebView &view)
    {
        bind(view);
#ifdef _WIN32
        view.navigate("https://choc.localhost/");
#else
        view.navigate("choc://cambold/");
#endif
    };
    options.fetchResource = [this](const std::string &path) -> choc::ui::WebView::Options::Resource
    {
        const auto name = resource_path(path);
#if CB_VIEWER_VIDEO
        if (name.compare(0, 9, "/preview/") == 0)
        {
            choc::ui::WebView::Options::Resource packet;
            const bool raw = name.size() > 5 && name.compare(name.size()-5,5,".rgba")==0;
            const auto expected = raw ? name.substr(0, name.size() - 5) + ".uvc" : name;
            {
                std::lock_guard<std::mutex> lock(preview_mutex_);
                if (!preview_ || preview_->path != expected) return {};
                packet.data.swap(preview_->pending);
                preview_->sent_sequence = preview_->pending_sequence;
                preview_->sent = preview_->received;
                preview_->path.clear();
            }
            packet.mimeType = "application/octet-stream";
            if (packet.data.size() >= 2 && packet.data[0] == 0xff && packet.data[1] == 0xd8)
                packet.mimeType = "image/jpeg";
            else if (raw)
            {
                // WebKit builds without WebCodecs use the application decoder.
                if (!preview_decoder_) preview_decoder_ = std::make_unique<CameraH264Decoder>();
                std::vector<uint8_t> pixels;
                if (!preview_decoder_->decode(packet.data, pixels, 4)) return {};
                packet.data.swap(pixels);
            }
            return packet;
        }
#endif
        if (name == "/disparity.frame")
        {
            choc::ui::WebView::Options::Resource frame;
            frame.mimeType = "application/octet-stream";
            std::lock_guard<std::mutex> lock(state_.disparity_mutex);
            frame.data.swap(state_.disparity_frame);
            return frame;
        }
        const auto resource = find_resource(name);
        if (!resource.data)
            return {};
        return {std::string_view(reinterpret_cast<const char *>(resource.data), resource.size),
                resource.mime};
    };
    webview_ = std::make_unique<choc::ui::WebView>(options);
    window_.setContent(webview_->getViewHandle());
}

#if CB_VIEWER_VIDEO
uint32_t ViewerApplication::reset_preview(bool enable, bool shared)
{
    std::lock_guard<std::mutex> lock(preview_mutex_);
    preview_ = enable ? std::make_shared<Preview>() : nullptr;
    if (preview_) preview_->shared = shared;
    preview_requested_ = enable;
    return ++preview_session_;
}

uint32_t ViewerApplication::request_video(bool preview, bool shared)
{
    const auto session = reset_preview(preview, shared);
    refresh_video();
    return session;
}

void ViewerApplication::notify_preview_locked()
{
    auto &p = *preview_;
    if (!p.visible || p.waiting || p.pending.empty())
        return;
    p.waiting = true;
    const auto ticket = ++p.ticket;
    const auto session = preview_session_;
    // Never queue per-frame UI work. A late event after stop or a device
    // switch can only refer to the expired preview, never the new camera.
    choc::messageloop::postMessage([this, session, ticket, weak = std::weak_ptr<Preview>(preview_)] {
        if (weak.expired())
            return;
#ifdef _WIN32
        // The UI thread owns WebView2. Take the newest frame when this
        // message runs and never hold the capture mutex across a COM call.
        if (auto current = weak.lock(); current && current->shared && webview_)
        {
            std::vector<uint8_t> data;
            {
                std::lock_guard<std::mutex> lock(preview_mutex_);
                data.swap(current->pending);
                current->sent_sequence = current->pending_sequence;
                current->sent = current->received;
                current->path.clear();
            }
            const auto metadata = L"[" + std::to_wstring(session) + L"," +
                                  std::to_wstring(ticket) + L"]";
            const bool posted = webview_->postSharedBuffer(data, metadata);
            std::lock_guard<std::mutex> lock(preview_mutex_);
            if (posted)
            {
                // Retain capacity for the next callback if it hasn't run yet.
                data.clear();
                if (current->pending.empty()) current->pending.swap(data);
                return;
            }
            // Reuse the same ticket on older runtimes and on allocation failure.
            current->shared = false;
            if (current->pending.empty()) current->pending.swap(data);
        }
#endif
        {
            std::lock_guard<std::mutex> lock(preview_mutex_);
            if (!preview_ || preview_session_ != session) return;
            preview_->path = "/preview/" + std::to_string(session) + "/" +
                             std::to_string(ticket) + ".uvc";
        }
        if (!webview_ || !webview_->evaluateJavascript("window.showPreviewFrame(" +
                std::to_string(session) + "," + std::to_string(ticket) + ")"))
            preview_ready(session, ticket, false);
    });
}

void ViewerApplication::preview_ready(uint32_t session, uint32_t ticket, bool drawn)
{
    std::lock_guard<std::mutex> lock(preview_mutex_);
    if (!preview_ || preview_session_ != session || !preview_->waiting || preview_->ticket != ticket)
        return;
    auto &p = *preview_;
    p.waiting = false;
    if (drawn && ticket && p.path.empty())
    {
        const auto now = Preview::Clock::now();
        p.last_draw = now;
        p.latency_ms = std::chrono::duration<double, std::milli>(now - p.sent).count();
#ifdef _WIN32
        static const bool trace = [] {
            const auto *mode = std::getenv("CB_VIDEO_DIAGNOSTICS");
            return mode && std::strcmp(mode, "all") == 0;
        }();
        if (trace)
        {
            LARGE_INTEGER ack{};
            QueryPerformanceCounter(&ack);
            std::fprintf(stderr, "CB_DRAW session=%u ticket=%u trigger=%llu ack_qpc=%lld sdk_ms=%.3f\n",
                         session, ticket, static_cast<unsigned long long>(p.sent_sequence),
                         ack.QuadPart, p.latency_ms);
        }
#endif
        ++p.draws;
        const double seconds = std::chrono::duration<double>(now - p.start).count();
        if (seconds >= 1)
        {
            p.fps = p.draws / seconds;
            p.draws = 0;
            p.start = now;
        }
    }
    // A failed request that never reached fetchResource must not spin on
    // the same payload. The next camera frame can retry immediately.
    if (!p.path.empty())
    {
        p.path.clear();
        p.pending.clear();
    }
    notify_preview_locked();
}

void ViewerApplication::refresh_video()
{
    {
        std::scoped_lock lock(video_mutex_, state_.mutex);
        state_.uvc_busy = true;
        state_.uvc_error.clear();
        video_changed_ = true;
        ++video_revision_;
    }
    video_wake_.notify_one();
}

void ViewerApplication::video_loop()
{
    // Creation, start and stop use one owner thread. No camera-driver call is
    // made by the WebView thread or while holding the UI snapshot mutex.
    for (;;) {
        uint64_t revision = 0;
        {
            std::unique_lock<std::mutex> lock(video_mutex_);
            video_wake_.wait_for(lock, std::chrono::seconds(1), [this] { return video_stopping_ || video_changed_; });
            if (video_stopping_) break;
            if (!video_changed_) {
                const bool is_running = uvc_ && cb_video_running(uvc_);
                lock.unlock();
                std::lock_guard<std::mutex> state_lock(state_.mutex);
                if (state_.native_uvc && !is_running) {
                    state_.native_uvc = false;
                    state_.uvc_error = "UVC stream stopped. Check the camera and start preview again.";
                }
                continue;
            }
            video_changed_ = false;
            revision = video_revision_;
        }
        bool needed = preview_requested_.load();
#if CB_VIEWER_ROSBAG
        needed = needed || (local_bag_.active() && local_bag_.record_image());
#endif
        cb_video_t *active_uvc = nullptr;
        {
            std::lock_guard<std::mutex> lock(video_mutex_);
            active_uvc = uvc_;
        }
        char error[512]{};
        bool running = false;
        if (needed) running = active_uvc && cb_video_start(active_uvc, error, sizeof(error)) == 0;
        else if (active_uvc) cb_video_stop(active_uvc);
#if CB_VIEWER_ROSBAG
        if (needed && !running) {
            std::lock_guard<std::mutex> bag_lock(local_bag_mutex_);
            bool current = false;
            {
                std::lock_guard<std::mutex> lock(video_mutex_);
                current = revision == video_revision_;
            }
            if (current && local_bag_.active() && local_bag_.record_image()) {
                stop_local_bag_locked();
                std::lock_guard<std::mutex> lock(state_.mutex);
                state_.local_bag_active = false;
                state_.last_error = error[0] ? error : "unable to start native UVC";
            }
        }
#endif
        {
            std::scoped_lock lock(video_mutex_, state_.mutex);
            state_.native_uvc = running;
            state_.uvc_busy = revision != video_revision_;
            if (needed && !running && !state_.uvc_busy)
                state_.uvc_error = error[0] ? error : "unable to start native UVC";
        }
    }
    cb_video_t *final_uvc = nullptr;
    {
        std::lock_guard<std::mutex> lock(video_mutex_);
        final_uvc = uvc_;
    }
    if (final_uvc) cb_video_stop(final_uvc);
}

void ViewerApplication::uvc_frame_callback(const cb_video_frame *frame, void *user)
{
    auto *self = static_cast<ViewerApplication *>(user);
    if (self)
        self->on_native_frame(frame);
}

void ViewerApplication::on_native_frame(const cb_video_frame *frame)
{
    if (!frame)
        return;
    const auto *data = frame->jpeg ? frame->jpeg : frame->h264;
    const auto size = frame->jpeg ? frame->jpeg_size : frame->h264_size;
    if (!data || size == 0)
        return;
    const auto now = Preview::Clock::now();
    if (preview_requested_)
    {
        std::lock_guard<std::mutex> lock(preview_mutex_);
        if (preview_ && preview_->visible)
        {
            if (!preview_->pending.empty())
                ++preview_->skipped;
            preview_->pending_sequence = frame->sequence;
            preview_->received = now;
            preview_->pending.assign(data, data + size);
            notify_preview_locked();
        }
    }
#if CB_VIEWER_ROSBAG
    if (local_bag_.active() && local_bag_.record_image())
        local_bag_.submit_frame(std::vector<uint8_t>(data, data + size),
                                frame->sequence, frame->timestamp_monotonic_ns);
#endif
    // UI snapshots and control operations must not stall the capture callback.
    state_.last_image_tick.store(now.time_since_epoch().count(), std::memory_order_relaxed);
    state_.rate_image_count.fetch_add(1, std::memory_order_relaxed);
}
#endif

#if CB_VIEWER_ROSBAG
int ViewerApplication::set_recording_imu(bool enabled)
{
    if (!state_.host || !cb_connected(state_.host))
        return -ENOTCONN;
    const uint64_t request = cb_next_request_id(state_.host);
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        state_.imu_enable_request = request;
        state_.imu_enable_expected = enabled;
        state_.imu_enable_completed = false;
    }
    int ret = cb_set_imu_output(state_.host, enabled, request);
    std::unique_lock<std::mutex> lock(state_.mutex);
    if (ret == 0)
    {
        if (!state_.imu_condition.wait_for(lock, std::chrono::seconds(3),
                                           [this] { return state_.imu_enable_completed; }))
            ret = -ETIMEDOUT;
        else
            ret = state_.imu_enable_result;
    }
    state_.imu_enable_request = 0;
    return ret;
}

void ViewerApplication::stop_local_bag_locked()
{
    local_bag_.stop();
    if (bag_enabled_imu_)
    {
        bag_enabled_imu_ = false;
        const int ret = set_recording_imu(false);
        if (ret && ret != -ENOTCONN)
        {
            std::lock_guard<std::mutex> lock(state_.mutex);
            state_.last_error = "Failed to restore IMU output: " + std::to_string(ret);
        }
    }
}

int ViewerApplication::start_local_bag(const std::string &path, bool record_image, bool record_imu,
                                       std::string *error)
{
    std::lock_guard<std::mutex> bag_lock(local_bag_mutex_);
    if (local_bag_.active())
    {
        if (error) *error = "Already recording";
        return -EBUSY;
    }
    uint32_t fps;
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        fps = state_.device_config.frame_rate;
        bag_enabled_imu_ = record_imu && !state_.imu_enabled;
    }
    if (record_imu)
    {
        const int ret = set_recording_imu(true);
        if (ret != 0)
        {
            if (error)
                *error = "Board did not confirm IMU output enabled: " + std::to_string(ret);
            stop_local_bag_locked();
            return ret;
        }
    }
    const int result = local_bag_.start(path, record_image, record_imu, 90, error, fps);
    if (result != 0)
    {
        stop_local_bag_locked();
        return result;
    }
#if CB_VIEWER_VIDEO
    if (record_image)
    {
        refresh_video();
    }
#else
    if (record_image)
    {
        stop_local_bag_locked();
        return -ENOTSUP;
    }
#endif
    if (result == 0)
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        state_.local_bag_active = local_bag_.active();
    }
    return result;
}
#endif

} // namespace cambold::viewer
