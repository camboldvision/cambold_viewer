// SPDX-License-Identifier: Apache-2.0
#include "application.hpp"
#include "ota.hpp"
#ifdef _WIN32
#include <commdlg.h>
#endif
#include <chrono>
#include <nlohmann/json.hpp>

namespace cambold::viewer
{
#ifdef __APPLE__
std::filesystem::path chooseOtaFile(void *);
#elif defined(__linux__)
static std::filesystem::path chooseOtaFile(void *owner)
{
    auto *dialog = gtk_file_chooser_native_new("CamBold OTA", GTK_WINDOW(owner),
                                              GTK_FILE_CHOOSER_ACTION_OPEN, nullptr, nullptr);
    auto *chooser = GTK_FILE_CHOOSER(dialog);
    gtk_file_chooser_set_local_only(chooser, TRUE);
    auto *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "CamBold OTA (*.ota)");
    gtk_file_filter_add_pattern(filter, "*.[oO][tT][aA]");
    gtk_file_chooser_add_filter(chooser, filter);
    std::filesystem::path path;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        auto *name = gtk_file_chooser_get_filename(chooser);
        if (name) path = name;
        g_free(name);
    }
    g_object_unref(dialog);
    return path;
}
#endif

void ViewerApplication::bind_ota(choc::ui::WebView &view)
{
    using json = nlohmann::json;
    view.bind(
        "host_ota",
        [this](const choc::value::ValueView &args)
        {
            auto reply = [](const json &j) { return choc::value::Value(j.dump()); };
            auto action = args.size() ? args[0].getWithDefault<std::string>("") : "";
            try
            {
                if (action == "poll")
                {
                    std::lock_guard<std::mutex> lock(ota_mutex_);
                    return choc::value::Value(ota_status_);
                }
                if (ota_running_)
                    return reply({{"error", "busy"}});
                if (action == "select")
                {
                    ota_path_.clear();
#ifdef _WIN32
                    wchar_t file[32768]{};
                    OPENFILENAMEW d{};
                    d.lStructSize = sizeof(d);
                    d.hwndOwner = static_cast<HWND>(window_.getWindowHandle());
                    d.lpstrFile = file;
                    d.nMaxFile = 32768;
                    d.lpstrFilter = L"CamBold OTA (*.ota)\0*.ota\0";
                    d.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
                    if (!GetOpenFileNameW(&d))
                        return reply({{"cancel", true}});
                    std::filesystem::path path(file);
#else
                    const auto path = chooseOtaFile(window_.getWindowHandle());
                    if (path.empty()) return reply({{"cancel", true}});
#endif
                    const auto p = ota::inspect(path);
                    ota_id_ = p.id;
                    ota_release_ = p.version;
                    {
                        std::lock_guard<std::mutex> lock(state_.mutex);
                        ota_device_ = state_.device_serial;
                    }
                    if (ota_device_.empty())
                        return reply({{"error", "disconnected"}});
                    ota_path_ = path;
                    return reply({{"name", path.filename().u8string()},
                                  {"size", p.size},
                                  {"version", p.version},
                                  {"serial", ota_device_}});
                }
                const bool query = action == "version";
                if (!query && (action != "start" || ota_path_.empty()))
                    return reply({{"error", "open"}});
                cb_t *host = state_.host;
                if (!host || !cb_connected(host))
                    return reply({{"error", "disconnected"}});
                if (query && args.size() < 2)
                    return reply({{"error", "disconnected"}});
                const auto device = query ? args[1].getWithDefault<std::string>("") : ota_device_;
                uint64_t epoch;
                {
                    std::lock_guard<std::mutex> lock(state_.mutex);
                    epoch = state_.connection_epoch;
                    if (device.empty() || state_.device_serial != device)
                        return reply({{"error", "changed"}});
                    if (!query && state_.local_bag_active)
                        return reply({{"error", "busy"}});
                }
                if (ota_thread_.joinable())
                    ota_thread_.join();
                auto progress = [this, device, release = ota_release_](std::string phase, int pct)
                {
                    if (phase == "done")
                    {
                        // install() has checked the serial, reboot and exact signed package receipt.
                        std::lock_guard<std::mutex> lock(state_.mutex);
                        if (state_.device_serial == device)
                        {
                            state_.ota_version = release;
                            state_.ota_checked = true;
                        }
                    }
                    std::lock_guard<std::mutex> lock(ota_mutex_);
                    ota_status_ = json({{"phase", phase}, {"pct", pct}}).dump();
                };
                progress(query ? "reading" : "verify", 0);
                ota_running_ = true;
                try
                {
                    ota_thread_ = std::thread(
                        [this, host, progress, device, epoch, query, path = ota_path_, id = ota_id_]
                        {
                            try
                            {
                                if (query)
                                {
                                    const auto version = ota::readVersion(host, device, ota_stop_);
                                    {
                                        std::lock_guard<std::mutex> lock(state_.mutex);
                                        if (epoch != state_.connection_epoch || device != state_.device_serial)
                                            throw std::runtime_error("changed");
                                        state_.ota_version = version;
                                        state_.ota_checked = true;
                                    }
                                    std::lock_guard<std::mutex> lock(ota_mutex_);
                                    ota_status_ = json({{"phase", "read"}}).dump();
                                    ota_running_ = false;
                                    return;
                                }
                                // WebView requests an asynchronous stop. Wait for libuvc to release
                                // the stream before taking ownership of the USB terminal.
                                const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                                for (;;)
                                {
                                    {
                                        std::lock_guard<std::mutex> lock(state_.mutex);
                                        if (!state_.uvc_busy && !state_.native_uvc) break;
                                    }
                                    if (ota_stop_ || std::chrono::steady_clock::now() >= end)
                                        throw std::runtime_error("busy");
                                    std::this_thread::sleep_for(std::chrono::milliseconds(40));
                                }
                                ota::install(host, device, path, id, ota_stop_, progress);
                            }
                            catch (const std::exception &e)
                            {
                                std::lock_guard<std::mutex> lock(ota_mutex_);
                                ota_status_ =
                                    json({{"error", e.what()}})
                                        .dump(-1, ' ', false, json::error_handler_t::replace);
                            }
                            ota_running_ = false;
                        });
                }
                catch (...)
                {
                    ota_running_ = false;
                    throw;
                }
                if (!query) ota_path_.clear();
                return reply({{"ok", true}});
            }
            catch (const std::exception &e)
            {
                return reply({{"error", e.what()}});
            }
        });
}
} // namespace cambold::viewer
