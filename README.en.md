# CamBold Viewer

[简体中文](README.md) | **English**

CamBold Viewer is the camera's desktop application. It provides live images,
camera settings, disparity and colored point clouds, SLAM, a debug terminal,
calibration, and local ROS1 bag recording. The window and interface show the
product name reported by the USB device.

Use the **中文 / English** button in the top bar to switch the complete interface,
including SLAM, calibration, and report plots, without restarting the application.
The choice is saved for the next launch. Shell output, filenames, and user data
retain their original text.

Only one Viewer instance runs per desktop session. Launching it again activates
the existing window. Use the device list in the top toolbar to switch between
connected cameras.

The Camera page's **Epipolar validation** runs corner detection on the device and shows both rectified images, current pixel errors, and accumulated per-eye error maps. It supports pause, reset, linked zoom, and HTML report export. Chessboard dimensions count inner corners (default 6 rows by 9 columns). Both images must contain the full grid. AprilGrid counts tags and ChArUco counts squares. Both allow partial views and use only shared corner IDs. Depth preview pauses during validation; the previous capture rate and preview are restored on exit.

## Source layout

```text
cambold_viewer/
  src/           Application, device state, UI bindings, and bag recording
  ui/            Camera, depth, point cloud, and terminal pages
    i18n.js      Language selection, persistence, and page synchronization
    translations.js  Shared English / Simplified Chinese text
    slam/        SLAM controls and 3D display
    calibration/ Capture, coverage, solver progress, and detailed reports
  resources/     Icons, Windows resources, and macOS bundle metadata
  third_party/   Bundled UI, preview, and bag-storage dependencies
  CMakeLists.txt Build configuration and embedded web resources
cambold_sdk/     Separate public SDK in the sibling directory
```

Viewer uses the public `cb_*` C API through `CamBold::SDK`. Headers, transport,
and USB dependencies are maintained in [cambold_sdk](../cambold_sdk/README.en.md),
which can be distributed without Viewer.

`src/main.cpp` handles arguments; `application.*` manages the window, connection,
and preview; `camera_state.*` handles SDK events and shared state;
`ui_bindings.cpp` exposes native operations to the web pages; and `cb_rosbag.*`
records local bags. The bundled CHOC subset supports Windows, Linux, and macOS.
MiniROS is limited to local bag storage, timestamps, serialization, and image/IMU
messages; it does not build ROS nodes, networking, a player, or compression libraries.

**Use HFNet** is on by default. Turn it off before starting SLAM to use FAST, optical flow and ORB on the CPU. The switch locks during a run. Use the same setting to resume or localize against the map. Turn off dense reconstruction and depth preview to free the NPU. The matching capture service supplies error codes and detailed causes for the banner at the top of the SLAM page.

The SLAM motion trail samples at 20 Hz and retains up to 60,000 points (about
50 minutes), removing old points automatically. Hiding the trail keeps recording.
A new session or Clear display resets it. The trail stores poses as received;
loop-closure keyframe optimization does not rewrite this display history.

Calibration requires matching camera firmware. Entering prompts you to stop
recording and SLAM. Regular IMU, depth, and SLAM bulk transfers pause; raw UVC
preview remains available. Stationary capture time comes from the camera. Joint
calibration shows coverage and actual solver progress. Switching tabs or
disconnecting Viewer does not cancel on-board tasks.

Choose Triple Sphere or KB4 and AprilGrid or ChArUco before joint capture. ChArUco uses DICT_7X7_1000. Count all squares including the outer ring (40 rows by 50 columns on the reference board) and enter the measured square edge in metres. For odd column counts select the top-left square explicitly. Epipolar validation supports both boards. Update the calibration, capture and SLAM services together before using KB4.

View calibration results without entering calibration mode. Reports include
parameter tables, coverage, reprojection errors, an interactive capture trajectory,
IMU residuals, and six-axis Allan plots. Reports persist under
`/data/share/calibration/` with the calibration snapshot used at the time.
Historical YAML alone cannot reconstruct past error curves. Curves are sampled
for display; statistics use all valid observations.

## Build and run

```sh
cmake -S cambold_viewer -B build/viewer -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/viewer --target cambold_viewer
cmake --install build/viewer --prefix ./cambold_viewer
```

Windows uses MinGW-w64. Linux requires GTK3 and WebKit2GTK. macOS uses system
WebKit for the UI and libuvc/libusb for raw video. Set `CB_VIEWER_ROSBAG=OFF` to
disable local bag recording; it is enabled by default. For a beginner's Windows
setup, see [Getting started](../docs/wiki/en/chapter-1.md#build-from-source-on-windows).

After building and installing on Windows:

```powershell
.\cambold_viewer\bin\cambold_viewer.exe
```

Raw UVC capture on macOS currently requires administrator privileges:

```sh
sudo build/viewer/cambold_viewer.app/Contents/MacOS/cambold_viewer
```

The SDK receives raw MJPEG with camera timestamps, sequence numbers, and exposure
metadata. During raw USB capture, MTP and user ACM interfaces may be unavailable;
releasing the device can trigger re-enumeration. See
[SDK permissions](../cambold_sdk/README.en.md#macos-usb-permissions).
Distribute the complete `.app` bundle on macOS.

Viewer automatically discovers the SDK bulk interface. Debug and control use
`gser.0` and `gser.1`; the user ACM interface is reserved for user applications.
To choose logical interfaces manually, pass
`--control-port gser.1 --debug-port gser.0`. Run one desktop application per USB
camera interface. On-board LOCAL applications can subscribe alongside Viewer.

## Main features

- Camera displays the original stereo image and reports frame rate, IMU state,
  and supported settings from the device.
- Depth shows synchronized rectified left color and FP16 disparity, with a
  colored point cloud below. Both horizontal perspective and vertical cylindrical
  projections use device-reported dimensions and geometry.
  Select **Measure distance** to freeze a frame. Click two points on either
  the rectified color image or the disparity image to measure their 3D distance.
  Both images and the point cloud show the endpoints and the line between them.
  A third valid click starts a new measurement. Select **Exit measurement** or
  press Esc to resume live updates.
- SLAM supports map naming, loading, new maps, resumed mapping, and localization.
  During a run, select **Localization only** or **Resume mapping** under
  **Operating mode**. Resuming updates the current map in place. Switching
  back to localization keeps earlier mapping work.
  Click **Save map** to save pending changes while SLAM keeps running. **Save status**
  shows the number of manual saves in this run. New maps appear in the list on
  the first save. **Stop and save** still saves later changes.
  In **New map** mode, Viewer asks before rebuilding an existing map. If you
  start with the backend off, the prompt appears when you first enable it.
  Cancelling leaves the backend off and pose tracking continues.
  It displays live poses, keyframe frusta, and incremental maps. Dense reconstruction
  is off by default. Dense and sparse clouds have separate visibility switches;
  both use sphere-shaped points with a fixed screen size.
- Backend processing and dense reconstruction can change while running. Disabling
  the backend also disables dense reconstruction while retaining frontend poses
  and the existing map. Re-enabling resumes processing of new frames.
  Cloud visibility is independent of reconstruction mode: both existing cloud
  layers can be displayed together. Disabling dense reconstruction retains its
  existing cloud for display.
- Sparse SLAM camera rates are independent of the selected depth model. Enabling
  depth preview applies the depth mode's rate limit. During dense SLAM,
  the USB SDK disables its IMU upload; on-board LOCAL subscriptions and the
  algorithm's internal IMU remain active. Re-enable upload after stopping dense
  reconstruction. Both SDK backends receive 200 Hz poses; rendering follows the
  screen refresh rate.
- The terminal uses an independent debug bulk channel, with window-size updates
  and standard terminal controls.
- ROS1 bag recording saves to the computer. Selecting IMU first enables upload
  and waits for camera confirmation.

Missing calibration or models disable depth and produce a device error. Other
camera features remain available. Settings are asynchronous and the UI follows
the confirmed device state.

## Embedded resources and language settings

Camera, SLAM, calibration, Three.js, terminal resources, translations, and the
CamBold icon are compiled into the executable. No external web pages, icons,
translation service, or CDN are required. Rebuild after changing files under `ui/`.

Language preference is stored in `%APPDATA%\CamBold\viewer-language` on Windows,
`$XDG_CONFIG_HOME/CamBold/viewer-language` (or `~/.config/CamBold/viewer-language`)
on Linux, and `~/Library/Application Support/CamBold/viewer-language` on macOS
when `XDG_CONFIG_HOME` is not set. Browser storage also keeps the selection.

## Documentation

- [Product Wiki](../docs/wiki/en/README.md): first use, connection, and operations.
- [SDK guide](../cambold_sdk/README.en.md): source integration, threading, and data conventions.
- [SLAM guide](../docs/wiki/en/chapter-1.md#slam-and-maps): maps and operating modes.
- [Windows setup](../docs/wiki/en/chapter-1.md): downloads, connections, and building from source.

## License

First-party Viewer code is licensed under the [Apache License 2.0](LICENSE),
copyright CamBold contributors. See [the SDK license](../cambold_sdk/LICENSE)
for SDK code. Third-party components retain their own licenses and notices:

| Component | License text |
| --- | --- |
| CHOC | ISC; `third_party/choc-src/LICENSE.md` |
| stb | MIT or public domain; end of `third_party/stb/stb_image.h` and `stb_image_write.h` |
| xterm.js | MIT; `ui/vendor/xterm/LICENSE` |
| Three.js | MIT; `ui/slam/vendor/three/LICENSE` |
| cpp-mjpeg-streamer | MIT; beginning of `third_party/nadjieb/mjpeg_streamer.hpp` |
| MiniROS bag storage subset | `third_party/miniroscpp/LICENSE.txt` and source notices |
| SDK USB and JSON dependencies | [SDK third-party licenses](../cambold_sdk/THIRD_PARTY.md) |
