/* SPDX-License-Identifier: Apache-2.0 */
#include "application.hpp"
#include "cb_protocol.h"
#include "viewer_version.h"
#include "choc/text/choc_JSON.h"
#include <nlohmann/json.hpp>
#include <cwchar>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#ifdef _WIN32
#include <commdlg.h>
#endif

static_assert(CB_VIEWER_VERSION_MAJOR == CB_SDK_VERSION_MAJOR,
              "CamBold Viewer and SDK must use the same major version");

namespace cambold::viewer
{
namespace
{

template<size_t N>
void copy_calibration_id(char (&field)[N], const std::string &id)
{
    if (id.size() >= N || id.find('\0') != std::string::npos)
        throw std::runtime_error("Invalid calibration option ID");
    std::copy(id.begin(), id.end(), field);
    field[id.size()] = 0;
}

nlohmann::json calibration_status(cb_t *host)
{
    char buffer[32768];
    if (cb_get_calibration_status(host, buffer, sizeof(buffer)))
        throw std::runtime_error("Cannot read calibration status");
    auto status = nlohmann::json::parse(buffer);
    if (status.contains("heartbeat_ns") &&
        (!status.contains("camera_models") || !status.contains("calibration_targets"))) {
        cb_device_info device{};
        device.struct_size = sizeof(device);
        if (!cb_get_device_info(host, &device)) {
            status["legacy_charuco"] = bool(device.capabilities & CB_CAP_KB4_CHARUCO);
            status["legacy_chessboard"] = bool(device.capabilities & CB_CAP_EPIPOLAR_CHESSBOARD);
        }
    }
    return status;
}

std::filesystem::path language_settings_path()
{
#ifdef _WIN32
    if (const auto *base = _wgetenv(L"APPDATA"))
        return std::filesystem::path(base) / "CamBold" / "viewer-language";
#else
    if (const auto *base = std::getenv("XDG_CONFIG_HOME"))
        if (*base) return std::filesystem::path(base) / "CamBold" / "viewer-language";
    if (const auto *base = std::getenv("HOME")) {
#ifdef __APPLE__
        return std::filesystem::path(base) / "Library" / "Application Support" / "CamBold" / "viewer-language";
#else
        return std::filesystem::path(base) / ".config" / "CamBold" / "viewer-language";
#endif
    }
#endif
    throw std::runtime_error("User configuration directory is unavailable");
}

bool camera_configuration_locked(const nlohmann::json &state)
{
    const auto phase = state.value("state", std::string());
    return state.value("connection", std::string()) == "READY" &&
           (phase == "STARTING" || phase == "CONFIGURING_CAMERA" ||
            phase == "INITIALIZING" || phase == "RUNNING" || phase == "STOPPING");
}

std::string base64_encode(const uint8_t *data, size_t size)
{
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    for (size_t i = 0; i < size; i += 3)
    {
        const uint32_t a = data[i];
        const uint32_t b = (i + 1 < size) ? data[i + 1] : 0;
        const uint32_t c = (i + 2 < size) ? data[i + 2] : 0;
        const uint32_t v = (a << 16) | (b << 8) | c;
        out.push_back(alphabet[(v >> 18) & 0x3f]);
        out.push_back(alphabet[(v >> 12) & 0x3f]);
        out.push_back(i + 1 < size ? alphabet[(v >> 6) & 0x3f] : '=');
        out.push_back(i + 2 < size ? alphabet[v & 0x3f] : '=');
    }
    return out;
}

} // namespace

void ViewerApplication::bind(choc::ui::WebView &view)
{
    bind_ota(view);
    view.bind("host_list_devices",
              [](const choc::value::ValueView &)
              {
                  nlohmann::json devices = nlohmann::json::array();
                  size_t count = 0;
                  int rc = cb_enumerate_devices(nullptr, &count);
                  if ((rc == 0 || rc == -ENOSPC) && count > 0)
                  {
                      std::vector<cb_device_desc> list(count);
                      for (auto &item : list)
                          item.struct_size = sizeof(cb_device_desc);
                      rc = cb_enumerate_devices(list.data(), &count);
                      if (rc == 0)
                      {
                          for (size_t i = 0; i < count; ++i)
                          {
                              const auto &d = list[i];
                              devices.push_back({
                                  {"id", d.id},
                                  {"serial", d.serial},
                                  {"product", d.product},
                                  {"location", d.location},
                                  {"backend", d.backend},
                                  {"vendor_id", d.vendor_id},
                                  {"product_id", d.product_id},
                                  {"bus_number", d.bus_number},
                                  {"device_address", d.device_address},
                                  {"flags", d.flags},
                              });
                          }
                      }
                  }
                  return choc::value::Value(devices.dump());
              });
    view.bind("host_select_device",
              [this](const choc::value::ValueView &args)
              {
                  const std::string device_id =
                      args.size() > 0 ? args[0].getWithDefault<std::string>("") : std::string();
                  std::string error;
                  const bool ok = select_device(device_id, &error);
                  return choc::value::Value(
                      nlohmann::json({{"ok", ok}, {"error", error}}).dump());
              });
    view.bind("host_get_language", [](const choc::value::ValueView &) {
        std::string language;
        try {
            std::ifstream input(language_settings_path());
            input >> language;
        } catch (...) {}
        return choc::value::Value(language == "en" || language == "zh" ? language : "");
    });
    view.bind("host_set_language", [](const choc::value::ValueView &values) {
        if (values.size() < 1) return choc::value::Value(false);
        const auto language = values[0].getWithDefault<std::string>("");
        if (language != "zh" && language != "en") return choc::value::Value(false);
        try {
            const auto path = language_settings_path();
            std::filesystem::create_directories(path.parent_path());
            std::ofstream output(path, std::ios::trunc);
            output << language << '\n';
            output.close();
            return choc::value::Value(!output.fail());
        } catch (...) { return choc::value::Value(false); }
    });
    view.bind("host_epipolar", [this](const choc::value::ValueView &values) {
        try {
            const auto request = nlohmann::json::parse(choc::json::toString(values[0]));
            const std::string action = request.at("action");
            nlohmann::json result = {{"ok", true}};
            if (action == "export") {
                const std::string html = request.at("html");
                if (html.size() > 16 * 1024 * 1024) throw std::runtime_error("Report is too large");
                std::filesystem::path path;
#ifdef _WIN32
                wchar_t file[MAX_PATH] = L"epipolar-report.html";
                OPENFILENAMEW dialog{};
                dialog.lStructSize = sizeof(dialog);
                dialog.hwndOwner = static_cast<HWND>(window_.getWindowHandle());
                dialog.lpstrFilter = L"HTML (*.html)\0*.html\0";
                dialog.lpstrFile = file; dialog.nMaxFile = MAX_PATH;
                dialog.lpstrDefExt = L"html";
                dialog.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT;
                if (!GetSaveFileNameW(&dialog)) return choc::value::Value(result.dump());
                path = file;
#else
                const char *home = std::getenv("HOME");
                if (!home) throw std::runtime_error("Home directory unavailable");
                path = std::filesystem::path(home) / "Documents" / "CamBold";
                std::filesystem::create_directories(path);
                path /= "epipolar-" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count()) + ".html";
#endif
                std::ofstream output(path, std::ios::binary | std::ios::trunc);
                output.write(html.data(), std::streamsize(html.size()));
                output.close();
                if (output.fail()) throw std::runtime_error("Cannot save epipolar report");
                result["path"] = path.u8string();
                return choc::value::Value(result.dump());
            }
            if (!state_.host || !cb_connected(state_.host)) throw std::runtime_error("Camera is offline");
            if (action == "preflight") {
                cb_device_info device{}; device.struct_size = sizeof(device);
                if (cb_get_device_info(state_.host, &device) || !(device.capabilities & CB_CAP_EPIPOLAR_VALIDATION))
                    throw std::runtime_error("Camera firmware does not support epipolar validation");
                { std::lock_guard<std::mutex> lock(state_.mutex);
                  if (state_.local_bag_active) throw std::runtime_error("Stop recording before epipolar validation"); }
                char *data = nullptr;
                if (!cb_slam_get_json(state_.host, &data)) {
                    const auto slam = nlohmann::json::parse(data, nullptr, false);
                    cb_slam_free_json(data);
                    if (slam.is_object()) {
                        const auto mode = slam.value("state", nlohmann::json::object()).value("state", std::string());
                        if (mode == "RUNNING" || mode == "INITIALIZING" || mode == "STARTING" || mode == "CONFIGURING_CAMERA" || mode == "STOPPING")
                            throw std::runtime_error("Stop SLAM before epipolar validation");
                    }
                }
            } else if (action == "poll") {
                const auto parsed = calibration_status(state_.host);
                result["status"] = parsed.value("epipolar", nlohmann::json::object());
                for (const char *key : {"heartbeat_ns", "charuco_dictionaries", "calibration_targets",
                                        "legacy_charuco", "legacy_chessboard"})
                    if (parsed.contains(key)) result[key] = parsed.at(key);
                {
                    std::lock_guard<std::mutex> lock(state_.mutex);
                    result["device_id"] = state_.device_id;
                    result["replies"] = nlohmann::json::array();
                    for (const auto &reply : state_.epipolar_replies)
                        result["replies"].push_back({{"request_id", reply.first}, {"data", nlohmann::json::parse(reply.second, nullptr, false)}});
                    state_.epipolar_replies.clear();
                }
                std::vector<char> json;
                std::vector<uint8_t> jpeg;
                cb_calibration_preview info{};
                int rc = -EAGAIN;
                size_t json_size = 0, jpeg_size = 0;
                for (int attempt = 0; attempt < 3; ++attempt) {
                    json_size = json.size(); jpeg_size = jpeg.size();
                    rc = cb_get_epipolar_preview(state_.host, request.value("after", uint64_t(0)),
                        &info, json.data(), &json_size, jpeg.data(), &jpeg_size);
                    if (rc != -ENOSPC) break;
                    json.resize(json_size); jpeg.resize(jpeg_size);
                }
                if (!rc) {
                    result["frame"] = nlohmann::json::parse(json.data());
                    result["jpeg"] = base64_encode(jpeg.data(), jpeg_size);
                    result["sequence"] = info.sequence;
                }
            } else {
                static const std::vector<std::string> names = {"status", "start", "pause", "resume", "clear", "stop"};
                const auto found = std::find(names.begin(), names.end(), action);
                if (found == names.end()) throw std::runtime_error("Unknown epipolar action");
                cb_epipolar_options options{}; options.struct_size = sizeof(options);
                if (action == "start") {
                    options.tag_rows = request.at("rows"); options.tag_cols = request.at("cols");
                    const auto board = request.value("target_type", "aprilgrid");
                    if (board == "chessboard") options.target_type = CB_TARGET_CHESSBOARD;
                    else if (board == "charuco") options.target_type = CB_TARGET_CHARUCO;
                    else if (board == "aprilgrid") options.target_type = CB_TARGET_APRILGRID;
                    else throw std::runtime_error("Unsupported epipolar target");
                    options.tag_spacing = request.value("spacing", 0.0);
                    options.charuco_layout = request.value("charuco_layout", 0u);
                    copy_calibration_id(options.charuco_dictionary, request.value("dictionary", ""));
                }
                const auto id = cb_next_request_id(state_.host);
                const int rc = cb_epipolar_command(state_.host,
                    static_cast<cb_epipolar_action>(found - names.begin()), &options, id);
                if (rc == -ENOTSUP && options.target_type == CB_TARGET_CHESSBOARD)
                    throw std::runtime_error("Update camera firmware for chessboard validation");
                if (rc == -ENOTSUP) throw std::runtime_error("The camera does not support the selected calibration options");
                if (rc) throw std::runtime_error("Epipolar request failed: " + std::to_string(rc));
                result["request_id"] = id;
            }
            return choc::value::Value(result.dump());
        } catch (const std::exception &e) {
            return choc::value::Value(nlohmann::json({{"ok", false}, {"error", e.what()}}).dump());
        }
    });
    view.bind("host_calibration", [this](const choc::value::ValueView &values) {
        try {
            if (!state_.host || !cb_connected(state_.host))
                throw std::runtime_error("Camera is offline");
            const auto request = nlohmann::json::parse(choc::json::toString(values[0]));
            const std::string action = request.at("action");
            nlohmann::json result = {{"ok", true}};
            if (action == "preflight") {
                {
                    std::lock_guard<std::mutex> lock(state_.mutex);
                    result["recording"] = state_.local_bag_active;
                }
                char *json = nullptr;
                if (!cb_slam_get_json(state_.host, &json)) {
                    auto slam = nlohmann::json::parse(json, nullptr, false);
                    cb_slam_free_json(json);
                    const auto state =
                        slam.value("state", nlohmann::json::object()).value("state", std::string());
                    result["slam_running"] = state == "RUNNING" || state == "INITIALIZING" ||
                                             state == "STARTING" || state == "CONFIGURING_CAMERA" ||
                                             state == "STOPPING";
                }
            } else if (action == "report") {
                const std::string kind = request.at("kind");
                static const std::vector<std::string> names = {"current", "joint", "imu"};
                const auto found = std::find(names.begin(), names.end(), kind);
                if (found == names.end()) throw std::runtime_error("Unknown calibration report");
                const auto id = cb_next_request_id(state_.host);
                const int rc = cb_request_calibration_report(state_.host,
                    static_cast<cb_calibration_report_kind>(found - names.begin()),
                    request.value("revision", uint32_t(0)), request.value("offset", uint32_t(0)), id);
                if (rc) throw std::runtime_error("Report request failed: " + std::to_string(rc));
                result["request_id"] = id;
            } else if (action == "poll") {
                result["status"] = calibration_status(state_.host);
                {
                    std::lock_guard<std::mutex> lock(state_.mutex);
                    result["replies"] = nlohmann::json::array();
                    for (const auto &reply : state_.calibration_replies)
                        result["replies"].push_back(
                            {{"request_id", reply.first},
                             {"data", nlohmann::json::parse(reply.second, nullptr, false)}});
                    state_.calibration_replies.clear();
                }
                if (request.value("preview", true)) {
                    cb_calibration_preview info{};
                    std::vector<uint8_t> jpeg;
                    size_t size = 0;
                    int rc = -EAGAIN;
                    // Query the actual size, then retry if a larger frame arrives
                    // between the size query and the copy.
                    for (int attempt = 0; attempt < 3; ++attempt) {
                        size = jpeg.size();
                        rc = cb_get_calibration_preview(
                            state_.host, request.value("after", uint64_t(0)),
                            &info, jpeg.data(), &size);
                        if (rc != -ENOSPC) break;
                        jpeg.resize(size);
                    }
                    if (!rc) {
                        result["jpeg"] = base64_encode(jpeg.data(), size);
                        result["sequence"] = info.sequence;
                        result["width"] = info.width;
                        result["height"] = info.height;
                    }
                }
            } else {
                static const std::vector<std::string> names = {
                    "status", "enter", "start_imu", "start_camera", "solve", "cancel", "leave"};
                auto found = std::find(names.begin(), names.end(), action);
                if (found == names.end())
                    throw std::runtime_error("Unknown calibration action");
                {
                    std::lock_guard<std::mutex> lock(state_.mutex);
                    if (action == "enter" && state_.local_bag_active)
                        throw std::runtime_error("Stop recording before calibration");
                }
                const auto id = cb_next_request_id(state_.host);
                result["request_id"] = id;
                int rc;
                if (action == "start_camera") {
                    cb_camera_calibration_options options{};
                    options.struct_size = sizeof(options);
                    const auto board = request.value("target_type", "aprilgrid");
                    const auto model = request.value("camera_model", "triplesphere");
                    if ((board != "aprilgrid" && board != "charuco") || model.empty())
                        throw std::runtime_error("Unsupported calibration model or board");
                    options.target_type = board == "charuco" ? CB_TARGET_CHARUCO : CB_TARGET_APRILGRID;
                    copy_calibration_id(options.camera_model_id, model);
                    options.rows = request.at("rows");
                    options.cols = request.at("cols");
                    options.size_metres = request.at(board == "aprilgrid" ? "tag_size_m" : "square_size_m");
                    options.tag_spacing = request.value("spacing", 0.0);
                    options.charuco_layout = request.value("charuco_layout", 0u);
                    copy_calibration_id(options.charuco_dictionary, request.value("dictionary", ""));
                    rc = cb_calibration_start_camera(state_.host, &options, id);
                    if (rc == -ENOTSUP) throw std::runtime_error("The camera does not support the selected calibration options");
                } else {
                    rc = cb_calibration_command(state_.host, static_cast<cb_calibration_action>(
                        found - names.begin()), nullptr, id);
                }
                if (rc)
                    throw std::runtime_error("Calibration request failed: " + std::to_string(rc));
            }
            return choc::value::Value(result.dump());
        } catch (const std::exception &e) {
            return choc::value::Value(nlohmann::json({{"ok", false}, {"error", e.what()}}).dump());
        }
    });
    view.bind("viewer",
              [this](const choc::value::ValueView &values) {
                  try {
                      if (!state_.host)
                          throw std::runtime_error("SDK connection unavailable");
                      const auto request = nlohmann::json::parse(choc::json::toString(values[0]));
                      const auto action = request.at("action").get<std::string>();
                      nlohmann::json result = {{"ok", true}};
                      int status = 0;
                      if (action == "poll")
                      {
                          char *data = nullptr;
                          status = cb_slam_poll_json(state_.host, &data);
                          if (!status)
                          {
                              try
                              {
                                  result["data"] = nlohmann::json::parse(data);
                              }
                              catch (...)
                              {
                                  cb_slam_free_json(data);
                                  throw;
                              }
                              cb_slam_free_json(data);
                              const bool blocked = cb_slam_imu_upload_blocked(state_.host) > 0;
                              std::lock_guard<std::mutex> lock(state_.mutex);
                              auto &scene = result["data"];
                              scene["imu"] = nlohmann::json::array();
                              const auto now = std::chrono::steady_clock::now();
                              const bool fresh = state_.last_imu_event.time_since_epoch().count() &&
                                  now - state_.last_imu_event < std::chrono::seconds(1);
                              scene["imu_status"] =
                                  state_.connection != ConnectionState::Online ? "offline" :
                                  blocked ? "dense" : !state_.imu_enabled ? "disabled" :
                                  fresh ? "live" : "waiting";
                              if (!blocked && state_.imu_enabled && fresh)
                                  for (const auto &sample : state_.imu_preview)
                                      scene["imu"].push_back({
                                          double(sample.timestamp_monotonic_ns) * 1e-9,
                                          sample.gyro[0], sample.gyro[1], sample.gyro[2],
                                          sample.accel[0], sample.accel[1], sample.accel[2]});
                              state_.imu_preview.clear();
                          }
                      }
                      else if (action == "maps")
                          status = cb_slam_refresh_maps(state_.host);
                      else if (action == "enable_imu")
                          status = cb_set_imu_output(state_.host, 1,
                                                    cb_next_request_id(state_.host));
                      else if (action == "subscribe")
                          status = cb_slam_subscribe(state_.host, request.value("images", false),
                                                     request.value("dense", true));
                      else if (action == "clear")
                          status = cb_slam_clear_view(state_.host);
                      else if (action == "ports")
                          result["ports"] = nlohmann::json::array();
                      else if (action == "connect")
                          status = cb_refresh_connection(state_.host);
                      else if (action == "disconnect")
                          status = cb_slam_subscribe(state_.host, 0, 0);
                      else if (action == "command")
                      {
                          const auto command = request.at("command").get<std::string>();
                          if (command == "STOP")
                              status = cb_slam_stop(state_.host);
                          else if (command == "SAVE_MAP")
                              status = cb_slam_save_map(state_.host);
                          else if (command == "SET_MAP_MODE")
                          {
                              const auto mode = request.at("args").at("map_mode").get<std::string>();
                              if (mode != "resume" && mode != "localization")
                                  throw std::runtime_error("Invalid runtime map mode");
                              status = cb_slam_set_map_mode(state_.host, mode == "resume"
                                  ? CB_SLAM_RESUME : CB_SLAM_LOCALIZATION);
                          }
                          else if (command == "SET_ELEVATOR")
                              status = cb_slam_set_elevator(
                                  state_.host, request.at("args").at("enabled").get<bool>());
                          else if (command == "SET_PROCESSING")
                          {
                              const auto args = request.at("args");
                              const bool backend = args.at("backend_enabled").get<bool>();
                              const bool dense = backend && args.at("dense_reconstruction").get<bool>();
#if CB_VIEWER_ROSBAG
                              if (dense && local_bag_.active() && local_bag_.record_imu())
                                  throw std::runtime_error("Stop recording IMU data before enabling dense reconstruction.");
#endif
                              status = cb_slam_set_processing(state_.host, backend, dense);
                          }
                          else if (command == "START")
                          {
                              const auto args = request.value("args", nlohmann::json::object());
                              const auto name = args.at("map_name").get<std::string>(),
                                         mode = args.value("map_mode", std::string("new"));
                              if (mode != "new" && mode != "resume" && mode != "localization")
                                  throw std::runtime_error("Invalid map mode");
                              const bool backend = args.value("backend_enabled", true);
                              const bool dense = backend && args.value("dense_reconstruction", false);
#if CB_VIEWER_ROSBAG
                              if (dense && local_bag_.active() && local_bag_.record_imu())
                                  throw std::runtime_error(
                                      "Stop recording IMU data before starting dense reconstruction.");
#endif
                              cb_slam_options options{name.c_str(),
                                                      mode == "new"      ? 0u
                                                      : mode == "resume" ? 1u
                                                                         : 2u,
                                                      dense ? 1 : 0};
                              status = cb_slam_set_processing(state_.host, backend, dense);
                              if (!status)
                                  status = cb_slam_start_with_hfnet(state_.host, &options,
                                                                    args.value("use_hfnet", true));
                          }
                          else
                              throw std::runtime_error("Unknown SLAM command");
                      }
                      else
                          throw std::runtime_error("Unknown SLAM action");
                      if (status)
                          throw std::runtime_error("SDK request failed: " + std::to_string(status));
                      return choc::value::Value(result.dump());
                  } catch (const std::exception &e) {
                      return choc::value::Value(
                          nlohmann::json({{"ok", false}, {"error", e.what()}}).dump());
                  }
              });
    view.bind("host_get_state",
              [this](const choc::value::ValueView &)
              {
                  // A snapshot leaves the SLAM page's map/IMU queues untouched.
                  double big_mhz = 0.0;
                  bool configuration_locked = false;
                  char *snapshot = nullptr;
                  if (state_.host && cb_slam_get_json(state_.host, &snapshot) == 0)
                  {
                      const auto data = nlohmann::json::parse(snapshot, nullptr, false);
                      cb_slam_free_json(snapshot);
                      if (data.is_object() && data.contains("state"))
                      {
                          const auto &telemetry = data["state"];
                          configuration_locked = camera_configuration_locked(telemetry);
                          if (telemetry.value("connection", std::string()) == "READY" &&
                              telemetry.contains("cpu_big_current_mhz") &&
                              telemetry["cpu_big_current_mhz"].is_number())
                              big_mhz = telemetry["cpu_big_current_mhz"].get<double>();
                      }
                  }
                  std::lock_guard<std::mutex> lock(state_.mutex);
                  const auto metrics = nlohmann::json::parse(state_.metrics, nullptr, false);
                  if (metrics.is_object() && metrics.contains("cpu_big_current_mhz") &&
                      metrics["cpu_big_current_mhz"].is_number())
                      big_mhz = metrics["cpu_big_current_mhz"].get<double>();
                  auto result = choc::value::createObject("state");
                  update_rates_locked(&state_, std::chrono::steady_clock::now());
                  result.setMember("connected", state_.connection == ConnectionState::Online);
                  result.setMember("connection_state", connection_name(state_.connection));
                  result.setMember("control_port", state_.control_port);
                  result.setMember("debug_port", state_.debug_port);
                  result.setMember("device_name", state_.device_name);
                  result.setMember("device_id", state_.device_id);
                  result.setMember("device_serial", state_.device_serial);
                  result.setMember("selected_device_id", state_.selected_device_id);
                  result.setMember("viewer_version", std::string(CB_VIEWER_VERSION));
                  result.setMember("sdk_version", std::string(cb_sdk_version()));
                  result.setMember("protocol_version", state_.protocol_version);
                  result.setMember("ota_version", state_.ota_version);
                  result.setMember("ota_checked", state_.ota_checked);
                  result.setMember("imu", state_.imu_enabled);
                  result.setMember("imu_upload_blocked",
                                   state_.host && cb_slam_imu_upload_blocked(state_.host) > 0);
                  result.setMember("settings_valid", (int)state_.device_config.valid_flags);
                  result.setMember("frame_rate", (int)state_.device_config.frame_rate);
                  auto frame_rates = choc::value::createArray(
                      state_.frame_rates.size(),
                      [this](uint32_t i) { return (int)state_.frame_rates[i]; });
                  result.setMember("frame_rates", frame_rates);
                  auto stereo = choc::value::createObject("stereo");
                  stereo.setMember("flags", (int)state_.stereo_status.flags);
                  stereo.setMember("error", state_.stereo_status.error);
                  stereo.setMember("message", std::string(state_.stereo_status.message));
                  stereo.setMember("mode", (int)state_.stereo_status.mode_id);
                  stereo.setMember("focal", state_.stereo_status.focal_px);
                  stereo.setMember("maximum_disparity", state_.stereo_status.maximum_disparity);
                  stereo.setMember("projection", (int)state_.stereo_status.projection);
                  stereo.setMember("vertical_fov", state_.stereo_status.vertical_fov_deg);
                  stereo.setMember("cy", state_.stereo_status.cy);
                  stereo.setMember("cx", state_.stereo_status.cx);
                  stereo.setMember("saved_views", choc::value::createArray(2, [this](uint32_t i) {
                      const auto& s=state_.stereo_status.saved_views[i];
                      auto value=choc::value::createObject("view");
                      value.setMember("mode", (int)s.mode_id);
                      value.setMember("focal", s.focal_px);
                      value.setMember("principal", s.principal);
                      value.setMember("fov", s.vertical_fov_deg);
                      return value;
                  }));
                  stereo.setMember(
                      "modes",
                      choc::value::createArray(state_.stereo_modes.size(),
                                               [this](uint32_t i)
                                               {
                                                   const auto &m = state_.stereo_modes[i];
                                                   auto value = choc::value::createObject("mode");
                                                   value.setMember("id", (int)m.id);
                                                   value.setMember("width", (int)m.width);
                                                   value.setMember("height", (int)m.height);
                                                   value.setMember("max_fps", (int)m.max_fps);
                                                   value.setMember("model_type", (int)m.model_type);
                                                   value.setMember("projection", (int)m.projection);
                                                   return value;
                                               }));
                  result.setMember("stereo", stereo);
                  result.setMember("image_fps", state_.image_fps);
                  result.setMember("imu_fps", state_.imu_fps);
                  result.setMember("metrics", state_.metrics);
                  result.setMember("cpu_big_current_mhz", big_mhz);
                  result.setMember("stereo_config_locked", configuration_locked);
                  auto config_reply = choc::value::createObject("stereo_config_reply");
                  config_reply.setMember("request_id", std::to_string(state_.stereo_config_request));
                  config_reply.setMember("completed", state_.stereo_config_completed);
                  config_reply.setMember("status_received", state_.stereo_config_status_received);
                  config_reply.setMember("result", state_.stereo_config_result);
                  result.setMember("stereo_config_reply", config_reply);
                  auto enable_reply = choc::value::createObject("stereo_enable_reply");
                  enable_reply.setMember("request_id", std::to_string(state_.stereo_enable_request));
                  enable_reply.setMember("completed", state_.stereo_enable_completed);
                  enable_reply.setMember("result", state_.stereo_enable_result);
                  result.setMember("stereo_enable_reply", enable_reply);
                  auto filter_reply = choc::value::createObject("stereo_filter_reply");
                  filter_reply.setMember("request_id", std::to_string(state_.stereo_filter_request));
                  filter_reply.setMember("completed", state_.stereo_filter_completed);
                  filter_reply.setMember("result", state_.stereo_filter_result);
                  result.setMember("stereo_filter_reply", filter_reply);
                  result.setMember("last_result", state_.last_result);
                  result.setMember("last_error", state_.last_error);
                  result.setMember("native_uvc", state_.native_uvc);
#if CB_VIEWER_VIDEO
#endif
                  result.setMember("uvc_busy", state_.uvc_busy);
                  result.setMember("uvc_error", state_.uvc_error);
                  result.setMember("local_bag", state_.local_bag_active);
#if CB_VIEWER_ROSBAG
                  const auto bag = local_bag_.stats();
                  auto recording = choc::value::createObject("recording");
                  recording.setMember("images", bag.images);
                  recording.setMember("imu", bag.imu);
                  recording.setMember("waiting", bag.waiting);
                  recording.setMember("pairs", static_cast<int64_t>(bag.pairs_written));
                  recording.setMember("samples", static_cast<int64_t>(bag.imu_written));
                  recording.setMember("missing", static_cast<int64_t>(bag.source_gaps));
                  recording.setMember("dropped", static_cast<int64_t>(bag.pairs_dropped));
                  recording.setMember("invalid", static_cast<int64_t>(bag.invalid_pairs));
                  recording.setMember("imu_dropped", static_cast<int64_t>(bag.imu_dropped));
                  recording.setMember("stale", static_cast<int64_t>(bag.stale_pairs));
                  recording.setMember("fps", bag.image_fps);
                  recording.setMember("hz", bag.imu_hz);
                  recording.setMember("error", bag.error);
                  result.setMember("bag_stats", recording);
#endif
#if CB_VIEWER_VIDEO
                  {
                      std::lock_guard<std::mutex> preview_lock(preview_mutex_);
                      result.setMember("preview_session", int64_t(preview_session_));
                      if (preview_) {
                          const bool active = Preview::Clock::now() - preview_->last_draw < std::chrono::seconds(1);
                          result.setMember("preview_shared", preview_->shared);
                          result.setMember("preview_fps", active ? preview_->fps : 0.0);
                          result.setMember("preview_ms", active ? preview_->latency_ms : 0.0);
                          result.setMember("preview_skipped", int64_t(preview_->skipped));
                      }
                  }
#endif
                  return result;
              });

    view.bind("host_set_stereo",
              [this](const choc::value::ValueView &args)
              {
                  auto reply = choc::value::createObject("stereo_enable_result");
                  reply.setMember("ok", false);
                  reply.setMember("result", -ENOTCONN);
                  if (!state_.host || args.size() < 1)
                      return reply;
                  const auto id = cb_next_request_id(state_.host);
                  {
                      std::lock_guard<std::mutex> lock(state_.mutex);
                      state_.stereo_enable_request = id;
                      state_.stereo_enable_completed = false;
                      state_.stereo_enable_result = 0;
                  }
                  const int status = cb_set_disparity_enabled(
                      state_.host, args[0].getWithDefault<int>(0), id);
                  if (status)
                  {
                      std::lock_guard<std::mutex> lock(state_.mutex);
                      state_.stereo_enable_completed = true;
                      state_.stereo_enable_result = status;
                  }
                  reply.setMember("ok", status == 0);
                  reply.setMember("result", status);
                  reply.setMember("request_id", std::to_string(id));
                  return reply;
              });
    view.bind("host_configure_stereo",
              [this](const choc::value::ValueView &args)
              {
                  auto reply = choc::value::createObject("stereo_config_result");
                  reply.setMember("ok", false);
                  reply.setMember("result", -ENOTCONN);
                  if (!state_.host || args.size() < 5)
                      return reply;
                  char *snapshot = nullptr;
                  if (cb_slam_get_json(state_.host, &snapshot) == 0)
                  {
                      const auto data = nlohmann::json::parse(snapshot, nullptr, false);
                      cb_slam_free_json(snapshot);
                      if (data.is_object() && data.contains("state") &&
                          camera_configuration_locked(data["state"]))
                      {
                          reply.setMember("result", -EBUSY);
                          return reply;
                      }
                  }
                  const auto id = cb_next_request_id(state_.host);
                  {
                      std::lock_guard<std::mutex> lock(state_.mutex);
                      state_.stereo_config_request = id;
                      state_.stereo_config_completed = false;
                      state_.stereo_config_status_received = false;
                      state_.stereo_config_result = 0;
                  }
                  const auto projection = args.size() > 2 ? uint32_t(args[2].getWithDefault<int>(0)) : 0;
                  cb_disparity_config cfg{};
                  cfg.struct_size = sizeof(cfg);
                  cfg.field_mask = CB_DISPARITY_CFG_MODE | CB_DISPARITY_CFG_FOCAL |
                                   CB_DISPARITY_CFG_PROJECTION | CB_DISPARITY_CFG_VERTICAL_FOV |
                                   (projection == CB_CYLINDRICAL ? CB_DISPARITY_CFG_CX
                                                                 : CB_DISPARITY_CFG_CY);
                  cfg.mode_id = uint32_t(args[0].getWithDefault<int>(0));
                  cfg.focal_px = float(args[1].getWithDefault<double>(0));
                  cfg.projection = projection;
                  cfg.vertical_fov_deg =
                      args.size() > 3 ? float(args[3].getWithDefault<double>(180)) : 180.0f;
                  if (projection == CB_CYLINDRICAL)
                      cfg.cx = float(args[4].getWithDefault<double>(0));
                  else
                      cfg.cy = float(args[4].getWithDefault<double>(0));
                  const int status = cb_set_disparity_config_v2(state_.host, &cfg, id);
                  if (status)
                  {
                      std::lock_guard<std::mutex> lock(state_.mutex);
                      state_.stereo_config_completed = true;
                      state_.stereo_config_result = status;
                  }
                  reply.setMember("ok", status == 0);
                  reply.setMember("result", status);
                  reply.setMember("request_id", std::to_string(id));
                  return reply;
              });
    view.bind("host_set_stereo_filter", [this](const choc::value::ValueView &args)
    {
        auto reply = choc::value::createObject("stereo_filter_result");
        reply.setMember("ok", false);
        if (!state_.host || args.size() < 1) return reply;
        const auto id = cb_next_request_id(state_.host);
        {
            std::lock_guard<std::mutex> lock(state_.mutex);
            state_.stereo_filter_request = id;
            state_.stereo_filter_completed = false;
            state_.stereo_filter_result = 0;
        }
        const int status = cb_set_disparity_filter_enabled(state_.host, args[0].getWithDefault<int>(0), id);
        if (status) {
            std::lock_guard<std::mutex> lock(state_.mutex);
            state_.stereo_filter_completed = true;
            state_.stereo_filter_result = status;
        }
        reply.setMember("ok", status == 0);
        reply.setMember("request_id", std::to_string(id));
        reply.setMember("result", status);
        return reply;
    });
    view.bind("host_start_uvc",
              [this](const choc::value::ValueView &args)
              {
#if CB_VIEWER_VIDEO
                  if (ota_running_) return choc::value::Value(int64_t(0));
                  const bool shared = args.size() && args[0].getWithDefault<bool>(false);
                  return choc::value::Value(int64_t(request_video(true, shared)));
#else
        return choc::value::Value(std::string());
#endif
              });
#if CB_VIEWER_VIDEO
    view.bind("host_preview_visible",
              [this](const choc::value::ValueView &args)
              {
                  std::lock_guard<std::mutex> lock(preview_mutex_);
                  if (preview_ && args.size() == 2 &&
                      uint32_t(args[0].getWithDefault<int64_t>(0)) == preview_session_)
                  {
                      preview_->visible = args[1].getWithDefault<bool>(false);
                      if (!preview_->visible && !preview_->waiting)
                          preview_->pending.clear();
                      if (preview_->visible) notify_preview_locked();
                  }
                  return choc::value::Value(true);
              });
    view.bind("host_preview_ready",
              [this](const choc::value::ValueView &args)
              {
                  if (args.size() == 3)
                      preview_ready(uint32_t(args[0].getWithDefault<int64_t>(0)),
                                    uint32_t(args[1].getWithDefault<int64_t>(0)),
                                    args[2].getWithDefault<bool>(false));
                  return choc::value::Value(true);
              });
#endif
    view.bind("host_stop_uvc",
              [this](const choc::value::ValueView &)
              {
#if CB_VIEWER_VIDEO
                  request_video(false);
                  return choc::value::Value(true);
#else
        return choc::value::Value(false);
#endif
              });

    view.bind("host_refresh_metrics",
              [this](const choc::value::ValueView &)
              {
                  if (!state_.host || !cb_connected(state_.host))
                      return choc::value::Value(false);
                  return choc::value::Value(
                      cb_request_metrics(state_.host, cb_next_request_id(state_.host)) == 0);
              });
    view.bind("host_set_imu",
              [this](const choc::value::ValueView &args)
              {
                  if (!state_.host || args.size() < 1)
                      return choc::value::Value(false);
                  return choc::value::Value(
                      cb_set_imu_output(state_.host, args[0].getWithDefault<int>(0),
                                        cb_next_request_id(state_.host)) == 0);
              });
    view.bind("host_set_fps",
              [this](const choc::value::ValueView &args)
              {
                  if (!state_.host || args.size() < 1)
                      return choc::value::Value(false);
                  return choc::value::Value(
                      cb_set_frame_rate(state_.host, (uint32_t)args[0].getWithDefault<int>(0),
                                        cb_next_request_id(state_.host)) == 0);
              });
    view.bind("host_set_terminal_size",
              [this](const choc::value::ValueView &args)
              {
                  if (ota_running_) return choc::value::Value(-EBUSY);
                  if (!state_.host || args.size() < 2)
                      return choc::value::Value(-ENODEV);
                  const int cols = args[0].getWithDefault<int>(80);
                  const int rows = args[1].getWithDefault<int>(24);
                  if (cols < 2 || cols > 500 || rows < 1 || rows > 200)
                      return choc::value::Value(-EINVAL);
                  return choc::value::Value(cb_set_terminal_size(state_.host, (uint16_t)cols,
                                                                 (uint16_t)rows,
                                                                 cb_next_request_id(state_.host)));
              });
    view.bind("host_start_bag",
              [this](const choc::value::ValueView &args)
              {
                  if (ota_running_) return choc::value::Value(false);
                  if (args.size() < 3)
                      return choc::value::Value(false);
                  const auto name = args[0].getWithDefault<std::string>("capture.bag");
#if CB_VIEWER_ROSBAG
                  const bool record_image = args[1].getWithDefault<int>(1) != 0;
                  const bool record_imu = args[2].getWithDefault<int>(1) != 0;
                  if (record_imu && cb_slam_imu_upload_blocked(state_.host) > 0)
                  {
                      std::lock_guard<std::mutex> lock(state_.mutex);
                      state_.last_error =
                          "IMU upload is disabled during dense reconstruction. Disable IMU recording or stop SLAM.";
                      return choc::value::Value(false);
                  }
                  std::string path = name;
                  if (path.find('.') == std::string::npos)
                      path += ".bag";
                  std::string error;
                  const int result = start_local_bag(path, record_image, record_imu, &error);
                  if (result != 0)
                  {
                      std::lock_guard<std::mutex> lock(state_.mutex);
                      state_.last_error = error.empty() ? "unable to start local rosbag" : error;
                  }
                  return choc::value::Value(result == 0);
#else
        return choc::value::Value(false);
#endif
              });
    view.bind("host_stop_bag",
              [this](const choc::value::ValueView &)
              {
#if CB_VIEWER_ROSBAG
                  std::lock_guard<std::mutex> bag_lock(local_bag_mutex_);
                  stop_local_bag_locked();
                  {
                      std::lock_guard<std::mutex> lock(state_.mutex);
                      state_.local_bag_active = false;
                  }
#if CB_VIEWER_VIDEO
                  if (uvc_ && !preview_requested_)
                  {
                      refresh_video();
                  }
#endif
                  return choc::value::Value(true);
#else
        return choc::value::Value(false);
#endif
              });
    view.bind("host_choose_bag_path",
              [this](const choc::value::ValueView &args)
              {
#ifdef _WIN32
                  const bool chinese = args.size() > 0 && args[0].getWithDefault<std::string>("en") == "zh";
                  wchar_t file_name[MAX_PATH]{};
                  std::wstring default_name = L"capture.bag";
                  std::wcsncpy(file_name, default_name.c_str(), MAX_PATH - 1);
                  OPENFILENAMEW dialog{};
                  dialog.lStructSize = sizeof(dialog);
                  dialog.hwndOwner = static_cast<HWND>(window_.getWindowHandle());
                  dialog.lpstrTitle = chinese ? L"\u4fdd\u5b58 rosbag" : L"Save rosbag";
                  dialog.lpstrFilter = chinese
                      ? L"ROS bag (*.bag)\0*.bag\0\u6240\u6709\u6587\u4ef6 (*.*)\0*.*\0"
                      : L"ROS bag (*.bag)\0*.bag\0All files (*.*)\0*.*\0";
                  dialog.lpstrFile = file_name;
                  dialog.nMaxFile = MAX_PATH;
                  dialog.lpstrDefExt = L"bag";
                  dialog.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT;
                  if (!GetSaveFileNameW(&dialog))
                      return choc::value::Value(std::string());
                  const int size =
                      WideCharToMultiByte(CP_UTF8, 0, file_name, -1, nullptr, 0, nullptr, nullptr);
                  if (size <= 1)
                      return choc::value::Value(std::string());
                  std::string utf8(static_cast<size_t>(size - 1), '\0');
                  WideCharToMultiByte(CP_UTF8, 0, file_name, -1, utf8.data(), size, nullptr,
                                      nullptr);
                  return choc::value::Value(utf8);
#else
        return choc::value::Value(std::string());
#endif
              });
    view.bind("host_debug_write",
              [this](const choc::value::ValueView &args)
              {
                  if (ota_running_ || !state_.host || args.size() < 1)
                      return choc::value::Value(false);
                  const auto text = args[0].getWithDefault<std::string>("");
                  return choc::value::Value(
                      cb_debug_write(state_.host, reinterpret_cast<const uint8_t *>(text.data()),
                                     text.size()) == 0);
              });
    view.bind("host_debug_drain",
              [this](const choc::value::ValueView &)
              {
                  if (ota_running_ || !state_.host)
                      return choc::value::Value(std::string());
                  uint8_t data[8192];
                  const int count = cb_debug_read(state_.host, data, sizeof(data), 0);
                  if (count <= 0)
                      return choc::value::Value(std::string());
                  // Keep the serial stream byte-exact across the C++/WebView bridge.
                  // ESC/CSI/DEL bytes must not pass through text conversion before
                  // xterm.js parses them.
                  return choc::value::Value(base64_encode(data, (size_t)count));
              });
}

} // namespace cambold::viewer
