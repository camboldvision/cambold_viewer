# CamBold Viewer

**简体中文** | [English](README.en.md)

CamBold Viewer 是相机桌面应用，提供图像预览、参数配置、视差与彩色点云、SLAM、
调试终端、相机标定和本地 bag 录制。设备型号从 USB 产品名称读取，显示在窗口标题和界面中。

顶部的 **中文 / English** 按钮可切换整个界面，包括 SLAM、标定和报告图表，无需重启程序。
语言选择会保存，下次启动时恢复。终端输出、文件名和用户数据保持原文。

每个桌面会话只运行一个 Viewer。再次启动时会激活已有窗口；连接多台相机时，使用顶部设备列表切换。

“相机”页的 **极线校验** 使用板端角点检测，提供左右矫正图、实时像素误差和累计误差分布图。支持暂停、清空累计、联动缩放及 HTML 报告导出。普通棋盘格填写内角点行列数，默认 6 行 × 9 列，左右目都完整识别才统计该帧。AprilGrid 按标签数、ChArUco 按方格数填写，允许局部入镜，仅统计左右目共有的编号角点。校验期间暂停深度预览，退出后恢复原采集帧率和深度预览。

## 源码结构

```text
cambold_viewer/
  src/           程序运行、设备状态、界面绑定与 bag 录制
  ui/            相机、深度、点云与终端页面
    slam/        SLAM 地图控制与三维显示
    calibration/ 板端标定控制、角点覆盖、求解进度与详细报告
  resources/     应用图标、Windows 资源和 macOS 应用包信息
  third_party/   界面、预览与本地 bag 录制所需依赖
  CMakeLists.txt 构建配置与网页资源嵌入
cambold_sdk/     独立的公共 SDK，位于同级目录
```

本程序通过 `CamBold::SDK` 调用公共 `cb_*` C API。SDK 的源码、公共头文件、
传输实现和第三方 USB 库由独立的 [cambold_sdk](../cambold_sdk/README.md) 管理。
开发者可单独分发 SDK，不需要携带 Viewer。

`src/main.cpp` 处理启动参数；`application.*` 管理窗口、连接和图像预览；
`camera_state.*` 处理 SDK 事件与共享状态；`ui_bindings.cpp` 提供网页调用；
`cb_rosbag.*` 管理本地录制。CHOC 仅保留窗口、WebView、消息循环及其传递依赖，
包含 Windows、Linux 和 macOS 分支所需的头文件。

MiniROS 的 bag 存储子集和 cpp-mjpeg-streamer 位于本目录 `third_party/`，
构建只需要同级的 `cambold_sdk`，不再引用 `cross_compile/`。
MiniROS 仅保留本地录制所需的存储、时间戳、序列化及图像/IMU 消息，
不构建 ROS 节点、网络服务、播放器或压缩库。

SLAM 页的“使用 HFNet”默认打开。启动前关闭可改用 CPU 上的 FAST、光流和 ORB。启动后开关锁定，续图和纯定位须与建图时设置一致。希望空出全部 NPU 时，请同时关闭稠密重建和深度预览。配套采集服务会将具体错误原因和错误码传给页面顶部的提示栏。

SLAM 页可显示实时位姿的运动轨迹，按 20 Hz 采样，最多保留 60,000 点（约 50 分钟），
超出后自动淘汰旧点。“运动轨迹”开关控制显示，关闭时继续记录；新会话或“清除显示”会清空轨迹。
轨迹记录相机当时输出的位置，回环后的关键帧优化不会回溯修改这份记录。

“相机标定”页需要配套固件的标定服务。进入前会确认停止录制和 SLAM，标定期间
暂停普通 IMU、深度和 SLAM 的 bulk 数据，UVC 原始预览仍可使用。静态 IMU 采集
倒计时取自板端；联合标定显示左右目角点覆盖和各求解阶段的实际进度。
切换标签或断开 Viewer 不会取消板端任务，重新连接后可继续查看状态。

联合采集前可组合选择 Triple Sphere 或 KB4、AprilGrid 或 ChArUco。ChArUco 使用 DICT_7X7_1000，填写整板方格行列数和方格边长（米）。参考板为 40 行 × 50 列，方格边长请按实物填写。奇数列时需选明左上角是纯黑格还是带标记的白格。极线校验也可选择这两种板。使用 KB4 时请同步更新板端标定、采集与 SLAM 服务。

连接后点击标定页的“查看标定结果”，可读取当前参数、双目与相机–IMU 联合报告、
IMU 静态噪声报告。报告包含参数表、角点覆盖、重投影误差、可旋转的采集轨迹、
IMU 残差及六轴 Allan 曲线，页面与图表资源均嵌入程序。查看报告不需要进入标定模式。
详细报告在完成对应阶段后保存在相机 `/data/share/calibration/`，附带当时的标定参数快照。
只有历史 YAML 时可以查看参数，无法还原当时的误差曲线。曲线抽样显示，统计值使用全部有效观测。

## 构建与运行

```sh
cmake -S cambold_viewer -B build/viewer -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/viewer --target cambold_viewer
cmake --install build/viewer --prefix ./cambold_viewer
```

Windows 使用 MinGW-w64；Linux 需要 GTK3 和 WebKit2GTK；macOS 使用系统 WebKit 显示界面，
SDK 通过 libuvc/libusb 读取 UVC 图像。
`CB_VIEWER_ROSBAG=OFF` 可关闭本地 bag 录制，默认开启。

Windows 构建并安装后运行：

```powershell
.\cambold_viewer\bin\cambold_viewer.exe
```

macOS 的 UVC 原始视频采集需要管理员权限。构建后使用 sudo 启动：

```sh
sudo build/viewer/cambold_viewer.app/Contents/MacOS/cambold_viewer
```

SDK 直接接收 UVC 原始 MJPEG，保留板端时间戳、帧序号和曝光参数。原始 USB 捕获
期间，MTP 和用户 ACM 等系统接口可能暂时不可用；退出释放设备
时可能重新枚举。权限说明见 [SDK README](../cambold_sdk/README.md#macos-usb-权限)。
分发时请保留完整 `.app` 包。

程序自动发现相机的 SDK bulk 接口。调试和控制分别使用 `gser.0` 与 `gser.1`，
用户 ACM 保留给用户应用。需要手动选择逻辑接口时，可传入
`--control-port gser.1 --debug-port gser.0`。不要同时启动两个电脑端程序争用同一
USB 接口。板端应用可以通过 LOCAL SDK 与 Viewer 同时订阅相机数据。

## 主要功能

- 相机页面显示原始双目预览，读取板端当前帧率、IMU 状态和可选配置。
- 深度区域并排显示同帧整流左目颜色和 FP16 视差，下方常驻彩色点云窗口。
  尺寸和投影参数取自设备，支持水平针孔与垂直圆柱模式。
  开启深度后，点击“两点测距”定格当前帧。在校正彩色图或视差图上依次点击
  A、B 两点，Viewer 显示空间直线距离，并在两张图和点云中标出端点与连线。
  点击第三个有效点开始新的测量。点击“退出测量”或按 Esc 恢复实时显示。
- SLAM 页面提供地图命名、加载、新建、续图和纯定位，显示实时位姿、关键帧
  视锥及增量地图。实时位姿采用绿色加粗线条。
  运行中可在“运行模式”切换纯定位和继续建图，地图名保持不变。
  续图直接更新原地图，切回纯定位后，此前建图的结果仍会保留。
  有待保存的更新时，点击“保存地图”可在运行中保存。保存状态显示本次运行的手动保存次数。
  新地图在首次保存后出现在列表里。“停止并保存”仍会保存后续更新。
  新建地图时，若名称与已有地图相同，Viewer 会在启用后端建图前确认。
  关闭后端启动时不弹窗。运行中首次开启后端时若取消确认，前端仍会继续输出位姿。
  建图默认关闭稠密重建。稠密点云和稀疏点云分别提供显示开关，点均绘制为固定屏幕大小的小球。
- 后端处理与稠密重建支持运行中切换。关闭后端会同时关闭稠密重建，保留前端
  位姿输出和已有地图；重新开启后端后继续处理。稠密重建从开启后接收的新帧
  生成点云，稀疏阶段未保存的深度不会补算。显示图层独立于建图方式，可同时显示地图中已有的
  稠密点云和稀疏点云。关闭稠密重建后，已有稠密点云仍可显示。
- 稀疏 SLAM 的相机帧率不受所选深度模型限制；开启深度预览时按深度模式限制帧率。
  开启稠密重建后，上位机 SDK 关闭本连接的
  IMU 上传，板端 SDK 的 IMU 订阅和算法内部 IMU 保持工作。停止稠密重建后，用户
  可重新开启 IMU 上传。两端 SDK 均接收 200 Hz 位姿，界面按屏幕刷新率绘制。
- 终端通过独立调试 bulk 通道提供 shell、窗口尺寸同步和常用终端控制。
- 本地 bag 录制在电脑上执行。勾选 IMU 时，先开启 IMU 上传并等待设备确认。

标定或模型缺失时，界面显示板端错误并禁止开启深度。相机其他功能仍可使用。
参数设置为异步操作，界面根据设备返回的结果更新状态。

## 内嵌资源

相机页面、SLAM 页面、Three.js、终端资源和 CamBold 蓝色 CB 相机 Logo 均编译进
可执行文件。Windows 程序内嵌同款应用图标，运行时不需要外部网页、图标或网络 CDN。
所有网页资源统一从 `ui/` 嵌入。修改页面或图标后，重新构建即可更新程序。

## 使用与开发文档

- [产品 Wiki](../docs/wiki/README.md)：零基础上手、连接和功能操作。
- [SDK 接口与两端共用示例](../cambold_sdk/README.md)：源码集成、线程和数据约定。
- [SLAM 使用指南](../docs/wiki/chapter-1.md#slam-与地图)：地图与运行模式。
- [Windows 连接](../docs/wiki/chapter-1.md)：接口与连接方式。

## 许可

CamBold Viewer 的第一方代码使用 [Apache License 2.0](LICENSE)，版权归
CamBold contributors 所有。SDK 的许可见 [cambold_sdk/LICENSE](../cambold_sdk/LICENSE)。

第三方代码保留各自的许可与版权声明：

| 组件 | 许可文本 |
|---|---|
| CHOC | ISC；`third_party/choc-src/LICENSE.md` |
| stb | MIT 或公有领域；`third_party/stb/stb_image.h`、`stb_image_write.h` 末尾 |
| xterm.js | MIT；`ui/vendor/xterm/LICENSE` |
| Three.js | MIT；`ui/slam/vendor/three/LICENSE` |
| cpp-mjpeg-streamer | MIT；`third_party/nadjieb/mjpeg_streamer.hpp` 开头 |
| MiniROS bag 存储子集 | `third_party/miniroscpp/LICENSE.txt` 和源码中的版权声明 |
| SDK 的 USB 与 JSON 依赖 | [SDK 第三方说明](../cambold_sdk/THIRD_PARTY.md) |
