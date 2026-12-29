/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "camera_state.hpp"
#include <atomic>
#include <condition_variable>
#include <thread>
#include <filesystem>
#if defined(__linux__)
// CHOC's Linux window implementation requires GTK declarations first.
#include <gtk/gtk.h>
#endif
#include "choc/gui/choc_DesktopWindow.h"
#include "choc/gui/choc_MessageLoop.h"
#include "choc/gui/choc_WebView.h"

class CameraH264Decoder;

namespace cambold::viewer
{
class SingleInstance;

class ViewerApplication final
{
  public:
    ViewerApplication(SingleInstance &instance, std::string control, std::string debug,
                      std::string device_id = {});
    ~ViewerApplication();
    ViewerApplication(const ViewerApplication &) = delete;
    ViewerApplication &operator=(const ViewerApplication &) = delete;
    void run();

  private:
    void ensure_host();
    void update_port_snapshot();
    bool select_device(const std::string &device_id, std::string *error);
    void reopen_uvc_for_current_device();
    void setup_webview();
    void bind(choc::ui::WebView &view);
    std::atomic<bool> ota_running_{false};
    void bind_ota(choc::ui::WebView &);
    std::atomic<bool> ota_stop_{false};
    std::thread ota_thread_;
    std::mutex ota_mutex_;
    std::string ota_status_, ota_id_, ota_device_, ota_release_;
    std::filesystem::path ota_path_;
#if CB_VIEWER_VIDEO
    static void uvc_frame_callback(const cb_video_frame *frame, void *user);
    void on_native_frame(const cb_video_frame *frame);
    uint32_t reset_preview(bool enable, bool shared = false);
    uint32_t request_video(bool preview, bool shared = false);
    void notify_preview_locked();
    void preview_ready(uint32_t session, uint32_t ticket, bool drawn);
    void refresh_video();
    void video_loop();
#endif
#if CB_VIEWER_ROSBAG
    int set_recording_imu(bool enabled);
    void stop_local_bag_locked();
    int start_local_bag(const std::string &path, bool record_image, bool record_imu,
                        std::string *error);
#endif

    SingleInstance &instance_;
    UiState state_;
    std::string control_port_;
    std::string debug_port_;
    std::string selected_device_id_;
    bool multiple_devices_blocked_ = false;
    std::string window_title_ = "CamBold";
    choc::ui::DesktopWindow window_{{100, 100, 1200, 800}};
    std::unique_ptr<choc::ui::WebView> webview_;
    std::unique_ptr<choc::messageloop::Timer> timer_;
    std::shared_ptr<int> ui_lifetime_ = std::make_shared<int>(0);
#if CB_VIEWER_VIDEO
    cb_video_t *uvc_ = nullptr;
    std::unique_ptr<CameraH264Decoder> preview_decoder_;
    // The renderer owns at most one compressed frame. Until it asks for the next
    // one, newer frames replace the pending preview without touching the bag.
    struct Preview
    {
        using Clock = std::chrono::steady_clock;
        uint32_t ticket = 0;
        bool shared = false;
        bool visible = true;
        bool waiting = true; // initial ready message follows host_start_uvc
        std::string path;
        std::vector<uint8_t> pending;
        Clock::time_point received{}, sent{}, last_draw{}, start = Clock::now();
        uint64_t pending_sequence = 0, sent_sequence = 0;
        uint64_t skipped = 0;
        unsigned draws = 0;
        double fps = 0, latency_ms = 0;
    };
    std::mutex preview_mutex_;
    uint32_t preview_session_ = 0;
    std::shared_ptr<Preview> preview_;
    std::atomic<bool> preview_requested_{false};
    std::thread video_thread_;
    std::mutex video_mutex_;
    std::condition_variable video_wake_;
    bool video_changed_ = false, video_stopping_ = false;
    uint64_t video_revision_ = 0;
#endif
#if CB_VIEWER_ROSBAG
    std::mutex local_bag_mutex_;
    bool bag_enabled_imu_ = false;
    HostRosbagWriter local_bag_;
#endif
};

} // namespace cambold::viewer
