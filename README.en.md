# CamBold Viewer

[简体中文](README.md) · **English**

Use CamBold Viewer to preview stereo images and point clouds, track the camera's position, build maps, record data, calibrate your camera and update its firmware.

[Download for Windows](https://github.com/camboldvision/cambold_viewer/releases/latest) · [Linux and macOS setup](https://camboldvision.github.io/docs/v1.0/#/en/chapter-1?id=linux-and-macos) · [User guide](https://camboldvision.github.io/docs/v1.0/#/en/chapter-1)

## First connection

1. On 64-bit Windows 10 or 11, download the `.exe` file and double-click it to open Viewer.
2. Connect the camera directly to your computer with the supplied USB data cable. Select your camera from the **Device** menu at the top.
3. When **Online** appears in the upper-right corner, open the **Camera** tab and click **Start preview**.

## Usage notes

- Use a 5 V USB port that can supply at least 2 A. If the preview is blank, close other applications using the camera.
- Switching cameras stops the current preview and recording. Save your map before switching.
- Before [updating the firmware](https://camboldvision.github.io/docs/v1.0/#/en/chapter-1?id=firmware-update), stop recording and SLAM and leave calibration mode. Keep the camera powered and connected throughout the update.

[Depth and point clouds](https://camboldvision.github.io/docs/v1.0/#/en/chapter-1?id=depth-and-point-clouds) · [SLAM and maps](https://camboldvision.github.io/docs/v1.0/#/en/chapter-1?id=slam-and-maps) · [Camera calibration](https://camboldvision.github.io/docs/v1.0/#/en/chapter-1?id=camera-calibration) · [Troubleshooting](https://camboldvision.github.io/docs/v1.0/#/en/chapter-1?id=troubleshooting)

---

[Apache License 2.0](LICENSE) · [CamBold SDK](https://github.com/camboldvision/cambold_sdk)

<details>
<summary>Third-party licenses</summary>

[CHOC](third_party/choc-src/LICENSE.md) · [stb_image](third_party/stb/stb_image.h) · [stb_image_write](third_party/stb/stb_image_write.h) · [xterm.js](ui/vendor/xterm/LICENSE) · [Three.js](ui/slam/vendor/three/LICENSE) · [WebView2](third_party/choc-src/WebView2-LICENSE.txt) · [MiniROS](third_party/miniroscpp/LICENSE.txt) · [SDK dependencies](https://github.com/camboldvision/cambold_sdk/blob/main/THIRD_PARTY.md)

</details>
