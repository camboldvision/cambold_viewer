/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "camera_state.hpp"
#include <atomic>
#include <condition_variable>
#include <thread>
#if defined(__linux__)
// CHOC's Linux window implementation requires GTK declarations first.
#include <gtk/gtk.h>
#endif
#include "choc/gui/choc_DesktopWindow.h"
#include "choc/gui/choc_MessageLoop.h"
#include "choc/gui/choc_WebView.h"

#if CB_VIEWER_VIDEO
namespace nadjieb
{
class MJPEGStreamer;
}
#endif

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
#if CB_VIEWER_VIDEO
    static void uvc_frame_callback(const cb_video_frame *frame, void *user);
    void on_native_frame(const cb_video_frame *frame);
    void request_video(bool preview);
    void refresh_video();
    void video_loop();
#endif
#if CB_VIEWER_ROSBAG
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
#if CB_VIEWER_VIDEO
    cb_video_t *uvc_ = nullptr;
    std::unique_ptr<nadjieb::MJPEGStreamer> streamer_;
    uint16_t mjpeg_port_ = 17880;
    std::string mjpeg_url_ = "http://127.0.0.1:17880/stream";
    std::atomic<bool> preview_requested_{false};
    std::thread video_thread_;
    std::mutex video_mutex_;
    std::condition_variable video_wake_;
    bool video_changed_ = false, video_stopping_ = false;
    uint64_t video_revision_ = 0;
#endif
#if CB_VIEWER_ROSBAG
    std::mutex local_bag_mutex_;
    HostRosbagWriter local_bag_;
#endif
};

} // namespace cambold::viewer
