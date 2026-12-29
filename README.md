# CamBold Viewer

**简体中文** · [English](README.en.md)

通过 CamBold Viewer，你可以预览双目图像和点云、查看相机位置、建立地图、录制数据、标定相机和升级固件。

[下载 Windows 版](https://github.com/camboldvision/cambold_viewer/releases/latest) · [Linux 与 macOS 安装指南](https://camboldvision.github.io/docs/v1.0/#/chapter-1?id=linux-与-macos) · [使用手册](https://camboldvision.github.io/docs/v1.0/#/chapter-1)

## 首次使用

1. 在 Windows 10 或 11（64 位）上，下载并双击运行 `.exe` 文件。
2. 用随附的 USB 数据线将相机直连电脑，在顶部的 **设备** 菜单中选择相机。
3. 右上角显示 **在线** 后，在 **相机** 页点击 **开始预览**。

## 使用注意事项

- 建议使用供电能力达到 5 V / 2 A 的 USB 接口。如果预览画面为空，请先关闭其他占用相机的程序。
- 切换相机会停止当前预览和录制。正在建图时，请先保存地图。
- [升级固件](https://camboldvision.github.io/docs/v1.0/#/chapter-1?id=固件升级)前，请停止录制和 SLAM，退出标定模式。升级期间保持供电和 USB 连接。

[深度与点云](https://camboldvision.github.io/docs/v1.0/#/chapter-1?id=深度与点云) · [SLAM 与地图](https://camboldvision.github.io/docs/v1.0/#/chapter-1?id=slam-与地图) · [相机标定](https://camboldvision.github.io/docs/v1.0/#/chapter-1?id=相机标定) · [常见问题](https://camboldvision.github.io/docs/v1.0/#/chapter-1?id=常见问题)

---

[Apache License 2.0](LICENSE) · [CamBold SDK](https://github.com/camboldvision/cambold_sdk)

<details>
<summary>第三方许可</summary>

[CHOC](third_party/choc-src/LICENSE.md) · [stb_image](third_party/stb/stb_image.h) · [stb_image_write](third_party/stb/stb_image_write.h) · [xterm.js](ui/vendor/xterm/LICENSE) · [Three.js](ui/slam/vendor/three/LICENSE) · [WebView2](third_party/choc-src/WebView2-LICENSE.txt) · [MiniROS](third_party/miniroscpp/LICENSE.txt) · [SDK 依赖](https://github.com/camboldvision/cambold_sdk/blob/main/THIRD_PARTY.md)

</details>
