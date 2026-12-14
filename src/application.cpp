/* SPDX-License-Identifier: Apache-2.0 */
#include "application.hpp"
#include "single_instance.hpp"
#include "ui_embedded.hpp"
#if CB_VIEWER_VIDEO
#include "mjpeg_streamer.hpp"
#endif
#include <cerrno>
#include <cstdlib>
#include <utility>
#ifdef _WIN32
#include "resource.h"
#include <dwmapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace cambold::viewer
{
namespace
{

cb_ui::EmbeddedResource find_resource(const std::string &request_path)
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

uint16_t pick_available_mjpeg_port(uint16_t start_port = 17880, uint16_t end_port = 17940)
{
#ifdef _WIN32
    WSADATA wsa{};
    const bool wsa_ok = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    for (uint16_t port = start_port; port <= end_port; ++port)
    {
        SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock == INVALID_SOCKET)
            continue;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port);
        const bool free_port = bind(sock, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) == 0;
        closesocket(sock);
        if (free_port)
        {
            if (wsa_ok)
                WSACleanup();
            return port;
        }
    }
    if (wsa_ok)
        WSACleanup();
#else
    for (uint16_t port = start_port; port <= end_port; ++port)
    {
        int sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0)
            continue;
        int reuse = 1;
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port);
        const bool free_port = bind(sock, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) == 0;
        close(sock);
        if (free_port)
            return port;
    }
#endif
    return start_port;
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
#if CB_VIEWER_VIDEO
    streamer_ = std::make_unique<nadjieb::MJPEGStreamer>();
#endif
#if CB_VIEWER_ROSBAG
    state_.local_bag_writer = &local_bag_;
#endif
}

ViewerApplication::~ViewerApplication()
{
#if CB_VIEWER_VIDEO
    {
        std::lock_guard<std::mutex> lock(video_mutex_);
        video_stopping_ = true;
    }
    video_wake_.notify_one();
    if (video_thread_.joinable()) video_thread_.join();
#endif
#if CB_VIEWER_ROSBAG
    local_bag_.stop();
#endif
#if CB_VIEWER_VIDEO
    if (uvc_)
        cb_video_close(uvc_);
    if (streamer_)
        streamer_->stop();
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
        /* The preview is served locally so the WebView never opens the
         * UVC interface.  The first empty JPEG only creates the stream
         * topic; real frames replace it as soon as capture starts. */
        mjpeg_port_ = pick_available_mjpeg_port();
        mjpeg_url_ = "http://127.0.0.1:" + std::to_string(mjpeg_port_) + "/stream";
        streamer_->start(mjpeg_port_, 1);
        streamer_->publish("/stream", std::string("\xff\xd8\xff\xd9", 4));
        ensure_host();
        if (!uvc_)
            reopen_uvc_for_current_device();
        if (!video_thread_.joinable())
            video_thread_ = std::thread(&ViewerApplication::video_loop, this);
    }
    catch (const std::exception &error)
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        state_.last_error = std::string("local MJPEG server: ") + error.what();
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
    if (device_id == selected_device_id_ && state_.host)
        return true;

#if CB_VIEWER_ROSBAG
    {
        std::lock_guard<std::mutex> bag_lock(local_bag_mutex_);
        local_bag_.stop();
    }
#endif
#if CB_VIEWER_VIDEO
    preview_requested_ = false;
    {
        std::lock_guard<std::mutex> lock(video_mutex_);
        if (uvc_)
            cb_video_stop(uvc_);
        video_changed_ = false;
        ++video_revision_;
    }
#endif
    if (state_.host)
    {
        cb_close(state_.host);
        state_.host = nullptr;
    }

#if CB_VIEWER_VIDEO
    if (video_thread_.joinable())
    {
        {
            std::lock_guard<std::mutex> lock(video_mutex_);
            video_stopping_ = true;
        }
        video_wake_.notify_one();
        video_thread_.join();
        video_stopping_ = false;
    }
#endif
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
        state_.capabilities = 0;
        state_.metrics = "{}";
        state_.calibration_replies.clear();
        state_.epipolar_replies.clear();
        state_.last_result = selected_device_id_.empty() ? "searching for camera"
                                                         : ("connecting to " + selected_device_id_);
        state_.last_error.clear();
        state_.native_uvc = false;
        state_.uvc_busy = false;
        state_.uvc_error.clear();
        state_.local_bag_active = false;
    }
    {
        std::lock_guard<std::mutex> frame_lock(state_.disparity_mutex);
        state_.disparity_frame.reset();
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
        state_.device_serial = device_serial;
        state_.selected_device_id = selected_device_id_;
        state_.protocol_version = proto;
        state_.capabilities = caps;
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
        if (path.find("/disparity.frame") != std::string::npos)
        {
            std::shared_ptr<std::vector<uint8_t>> frame;
            {
                std::lock_guard<std::mutex> lock(state_.disparity_mutex);
                frame = state_.disparity_frame;
            }
            if (!frame)
                return {std::string(), "application/octet-stream"};
            const auto query = path.find("after=");
            if (query != std::string::npos)
            {
                const uint64_t after = strtoull(path.c_str() + query + 6, nullptr, 10);
                cb_disparity info{};
                if (cb_decode_disparity(frame->data(), frame->size(), &info, nullptr, nullptr) ==
                        0 &&
                    after == info.frame_id)
                    return {std::string(), "application/octet-stream"};
            }
            return {std::string(reinterpret_cast<const char *>(frame->data()), frame->size()),
                    "application/octet-stream"};
        }
        const auto resource = find_resource(path);
        if (!resource.data)
            return {};
        return {std::string(reinterpret_cast<const char *>(resource.data), resource.size),
                resource.mime};
    };
    webview_ = std::make_unique<choc::ui::WebView>(options);
    window_.setContent(webview_->getViewHandle());
}

#if CB_VIEWER_VIDEO
void ViewerApplication::request_video(bool preview)
{
    preview_requested_ = preview;
    refresh_video();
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
                local_bag_.stop();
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
    if (!frame || !frame->jpeg || frame->jpeg_size == 0)
        return;
    streamer_->publish("/stream",
                       std::string(reinterpret_cast<const char *>(frame->jpeg), frame->jpeg_size));
    {
        std::lock_guard<std::mutex> lock(state_.mutex);
        state_.rate_image_count++;
        state_.last_image_event = std::chrono::steady_clock::now();
    }
#if CB_VIEWER_ROSBAG
    if (local_bag_.active() && local_bag_.record_image())
        local_bag_.submit_frame(std::vector<uint8_t>(frame->jpeg, frame->jpeg + frame->jpeg_size),
                                frame->sequence, frame->timestamp_monotonic_ns);
#endif
}
#endif

#if CB_VIEWER_ROSBAG
int ViewerApplication::start_local_bag(const std::string &path, bool record_image, bool record_imu,
                                       std::string *error)
{
    std::lock_guard<std::mutex> bag_lock(local_bag_mutex_);
    if (record_imu)
    {
        if (!state_.host || !cb_connected(state_.host))
        {
            if (error)
                *error = "Cannot enable IMU: board is disconnected";
            return -ENOTCONN;
        }
        const uint64_t request = cb_next_request_id(state_.host);
        {
            std::lock_guard<std::mutex> lock(state_.mutex);
            state_.imu_enable_request = request;
            state_.imu_enable_completed = false;
            state_.imu_enable_result = 0;
        }
        int ret = cb_set_imu_output(state_.host, 1, request);
        if (ret == 0)
        {
            std::unique_lock<std::mutex> lock(state_.mutex);
            if (!state_.imu_condition.wait_for(lock, std::chrono::seconds(3),
                                               [this] { return state_.imu_enable_completed; }))
                ret = -ETIMEDOUT;
            else
                ret = state_.imu_enable_result;
        }
        {
            std::lock_guard<std::mutex> lock(state_.mutex);
            state_.imu_enable_request = 0;
        }
        if (ret != 0)
        {
            if (error)
                *error = "Board did not confirm IMU output enabled: " + std::to_string(ret);
            return ret;
        }
    }
    const int result = local_bag_.start(path, record_image, record_imu, 90, error);
    if (result != 0)
        return result;
#if CB_VIEWER_VIDEO
    if (record_image)
    {
        refresh_video();
    }
#else
    if (record_image)
    {
        local_bag_.stop();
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
