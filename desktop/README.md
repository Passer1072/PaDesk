# PaDesk 原生桌面端 0.2.4

使用 C++20、Qt 6、libsodium、SQLite 和可选 libdatachannel。应用入口在 `src/main.cpp`，QML 从 `qrc:/qml/Main.qml` 加载。界面契约见 [BRIDGE.md](BRIDGE.md)，共享的网络与媒体协议见 [PaCore v1](../docs/protocol.md)、[v1.1 云盘和历史](../docs/cloud.md)、[文件直连](../docs/rtc.md) 和 [远控协议](../docs/remote.md)。

## Windows 构建与离屏验证

需要 64 位 Visual Studio 2022 C++ 桌面工具链、CMake 3.24 以上及 Qt 6.6 以上（含 Qt WebSockets）。当前构建使用 Qt 6.12.1。下列命令从 PaDesk 仓库根目录运行。公开构建不带服务地址、证书指纹或 SSH 主机公钥。登录时输入自己的 HTTPS 服务地址。

```powershell
$qt = (Resolve-Path -LiteralPath .\vendor\Qt).Path
$sodium = (Resolve-Path -LiteralPath .\vendor\libsodium).Path
cmake -S desktop -B build/desktop -G "Visual Studio 17 2022" -A x64 "-DCMAKE_PREFIX_PATH=$qt" "-DSODIUM_ROOT=$sodium" -DBUILD_TESTING=ON
cmake --build build/desktop --config Release --parallel 5
$env:Path = "$qt\bin;" + $env:Path
ctest --test-dir build/desktop -C Release --output-on-failure
& .\desktop\package-win.ps1
```

默认从 `vendor/rtc/libdatachannel-v0.25.0-windows-x64` 查找 libdatachannel。也可设置 `-DPADESK_RTC_ROOT=<安装前缀>`。Windows 便携目录为 `build/desktop/dist`，应整体分发。打包脚本会暂时去掉 Qt SDK 搜索路径，以离屏模式启动已部署程序并检查 Qt Quick、SVG、SQLite、TLS 和 libsodium。可在可写的工作目录手动运行 `PaDesk.exe --self-check`。此检查还会尝试 JPEG、音频解码器、合成 NV12 帧和 Qt 视频接收器，不发起登录。部署目录中的 `qt.conf` 将 Qt 插件和 QML 搜索位置限定为随包文件。Shell 图标从项目的 `assets/padesk.svg` 经 `tools/icon.cpp` 生成多尺寸资源，版本号由 CMake 项目统一管理。

构建机器可以用 [verify-win.ps1](verify-win.ps1) 对本机生成的 ZIP 做可重复验证。先在空目录解压，清除 Qt 相关环境变量，PATH 仅保留系统目录，用隔离的配置启动实际交付的程序。成功后只在验证目录加入 QtTest 和测试程序，继续运行桌面、直连、编码和渲染测试。示例如下。

```powershell
& .\desktop\verify-win.ps1 -BuildDirectory .\build\desktop -Archive .\build\desktop\PaDesk-Windows-x64-0.2.4.zip -TestCore .\build\desktop\pacore-test.exe -OutputDirectory .\build\desktop\portable-validation
```

验证脚本要求空的目标路径和支持 D3D11 硬件编码的系统。这种隔离验证仍共享当前电脑的系统 DLL、驱动、字体及系统组件，需要另外在目标系统测试实际显示、采集、声音和驱动。用户运行说明见 [START.md](windows/START.md)，第三方声明见 [licenses](licenses/README.md)。

## Ubuntu 构建

依赖 Qt 6 Core、Gui、Widgets、Network、Sql 与 QSQLite、Concurrent、Qml、Quick、QuickControls2、Svg、Multimedia、Test，以及 libsodium-dev。需要系统的 Qt Quick Controls Basic、Layouts、Shapes、Window 和 SVG 插件。使用同一 ABI 的编译器和 libdatachannel 安装包。

```bash
cmake -S desktop -B build/linux -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$QT_ROOT" -DPADESK_RTC_ROOT="$RTC_ROOT" -DPADESK_LAN_CERT_SHA256="$PADESK_LAN_CERT_SHA256"
cmake --build build/linux --parallel
ctest --test-dir build/linux --output-on-failure
```

设置 `-DPADESK_RTC=OFF` 可编译仅支持受信内网文件数据通道的版本。Ubuntu 客户端可作为远程查看端。Windows 可在标准用户的已登录交互会话中作为被控端。

搭配 Qt 自带 FFmpeg 使用时，请在 `PADESK_FFMPEG_ROOT/include` 或 `PADESK_RTC_ROOT/include` 中放置对应版本的 libavcodec 和 libavutil 开发头，含构建生成的 avconfig.h。测试组合使用 Qt 6.12.1 和 FFmpeg 9.0.2。Linux 原生查看端启动解码前会比对两个库的完整版本号。开发包不可用时可禁用 `-DPADESK_FFMPEG=OFF` 并使用协商后的 JPEG。启用直接链接的版本仍需在发布包中保留相应动态库及全部传递依赖。Qt OpenSSL stub 与系统加密提供程序需按实际链接情况验证。

## 从固定 SDK 制作 Linux 公开版

有已经准备好的 Qt、sysroot、FFmpeg 头文件、libsodium 和 libdatachannel 时，设置 `PADESK_WORK` 指向 SDK 目录。在支持 `unshare --net` 和 `ip` 的隔离构建环境中从根目录执行以下命令。`PADESK_TEST_CORE` 是可选的本地兼容服务测试程序。留空时跳过服务端联测。

```bash
bash tools/build-linux.sh
bash tools/package-linux.sh
```

公开构建在独立缓存中完成，输出到 `build/public-linux/`。只在复制的安装目录中替换同架构、兼容 ABI 的 Qt 和媒体共享库，保留原件。更换后运行 `./PaDesk --self-check` 或 Windows 的 `PaDesk.exe --self-check` 验证加载。

## 定制预设

公开构建的服务器预设、LAN 探测、本机初始化与核心专用 SSH 通道默认关闭。预设值仅供独立部署方编译自己的专用版本。为此在独立的未跟踪目录中用 `cmake -C .local/pacore.cmake -S desktop -B build/private` 等方式载入自己的配置。可用参数见 [CMakeLists.txt](CMakeLists.txt) 中的 `PADESK_PUBLIC_URL`、`PADESK_LAN_URL`、`PADESK_WIFI_URL`、`PADESK_LAN_CERT_SHA256`、`PADESK_LOCAL_BOOTSTRAP` 和 `PADESK_KNOWN_HOSTS_FILE`。不要将任何实际配置、私钥或定制版本上传到公开仓库。

## 常规使用

- 首次启动有内网指纹的版本默认使用网线直连，家庭 Wi-Fi 和公网地址可在登录页切换。两条内网 IP 必须通过预置证书核验。公网域名按系统信任链核验。三者共用一份设备密钥、聊天记录、信任记录和断点状态。其它自定义核心按来源隔离。
- 仅当定制构建已开启本机引导，Windows 用户明确点击注册、邀请码留空、目标为已知正式入口且设备挑战成功时，可读取当前用户 DPAPI 保护的一次性引导文件。账号成功创建后移除相同的文件。注册过的用户直接登录。
- 验证同账号新设备时，请对照两台屏幕上的公钥指纹。成员邀请码与设备好友邀请码有不同用途。好友只能与已绑定设备交流，不能调用系统终端或请求远控。
- 文字和加密文件分块分别提交。显示“已托管”表示核心已确认完整归档，对方可在发送端离线时取件。发送端须保留原文件直至托管完成。接收方先将认证过的密文块写入本地缓存，再在目标目录校验并无覆盖发布。缓存与目标文件同时存在时，请预留约两份文件的磁盘空间。
- Windows SSH 入口由所有者显式启动系统 Windows Terminal 和 OpenSSH。PaCore 通道固定绑定 Ubuntu 主机 Ed25519 公钥，见 [终端说明](../docs/terminal.md)。凭据输入在系统终端内完成。当前版本未嵌入 ConPTY 终端。
- 只通过授权的文件数据通道传输密文。所有已获批准的设备均可使用 WebRTC 直连核心。仅当还没有发送请求头、当前网段匹配且预置证书指纹验证成功时，才允许切换到对应的内网入口。文件块不会经过公网隧道。中断后保留队列、快照和进度，按 1、2、4、8 秒间隔重试，仍未恢复可在传输列表手动续传。
- 本机登录密码用于 Argon2id 派生密钥，解锁加密的设备身份和本机历史密钥。Windows 额外使用当前用户 DPAPI。访问令牌仅存在于进程内，退出后重新登录。聊天正文、文件清单、传输密钥和本机路径在 SQLite 中逐条认证加密。原始文件、用户主动保存的文件及本机生成的截图和语音属于用户本地文件，请按敏感程度保护系统账号和磁盘。

## 好友、聊天记录和私人云盘

- 使用设备邀请码建立好友关系，每次发送前仍需选择具体设备。私人备注只对自己的账号可见。可以移除某个设备的配对，也可解除双方账号间全部配对，后者同时清除双方的私人备注。
- 登录先获取不含消息正文的会话摘要和事件游标。仅当前会话请求最新一页，每页最多 40 条。上滑按顺序号取更早记录，搜索仅检查已经加载的内容。可见且通过解密校验的消息才会发送已读回执。
- 云盘使用同账号设备共享的随机密钥。首次持有该密钥的设备应至少保留到第二台设备加入并确认云盘能打开。新设备需等待持钥设备上线分发加密信封。请核对公钥指纹后再批准设备。若所有持钥设备都丢失且没有有效备份，服务器无法恢复明文。
- 单独上传文件或文件夹不会发到聊天。发送聊天附件时会把同一份归档加入云盘，只占用一次配额。删除好友或撤回消息不会自动清理已归档的云盘文件。旧版聊天附件若无云盘密钥清单仍需从原会话获取。
- 清理会向核心申请带有效期的准确条数和字节数，在确认前不会删除。默认范围是聊天附件，保留单独上传。也可选择单项、多选、未完成上传或整个云盘。预览与确认之间若有变动，需要重新确认。清理后相关文件无法再次从核心下载，已保存在设备上的副本保留。

成员容量由所有者从头像菜单调整。桌面文件、配额与速度标签采用十进制 KB、MB、GB，确认保留精确字节。分块协议按 4 MiB 工作。

## 回归测试

设置 `PADESK_TEST_CORE` 指向一份独立的 PaCore API 1.4 测试可执行文件，QtTest 才会执行真实核心集成用例。用例在随机回环端口启动临时进程，使用随机密码、引导码和独立数据目录。未提供时该用例标为跳过。测试结果可用 `desk_tests.exe -o qt-results.txt,txt` 写出。测试不读取生产配置、登录实际服务器、采集真实桌面或向系统发出输入。远控用例注入合成帧和虚拟输入接收器。

离屏验证能覆盖逻辑与资源装载。物理显示器、显卡驱动、授权对话框、UAC 切换、声卡、摄像头和公网 NAT 行为需要另外在已授权的受控环境中验证。

## 远程协助和性能验证

远控仅限本人同账号的已批准设备。每次请求都要在被控设备上批准。被控端可仅允许查看，即使请求方想要输入。Windows 应保持已登录、解锁的交互式会话，用户可通过安全浮条或 Ctrl + Alt + Shift + F9 停止共享。会话在安全桌面、锁屏、显示模式变化、设备撤销或失去授权时结束。没有提权、启动服务、无人值守登录或安全桌面输入。

双方支持 `h264-rtp-v1` 时使用 SRTP 视频轨道，控制、指针和 JPEG 降级使用分离的数据通道。Windows 主屏采集采用 DXGI，优先使用 D3D11 纹理和系统 Media Foundation。窗口显示走 Qt 视频接收器。默认按对端 H.264 等级、请求画质、丢帧和往返延迟限制帧率，最高协商至 2560×1440 60 fps。若无法持续解码，可以降至 JPEG。用户选择的是上限，静止桌面无需持续刷新 60 帧。

开发者可以单独运行以下测试，均只使用程序生成的图案。

- `video_bench.exe` 对比 CPU 输入、D3D11 纹理、编码和解码。
- `video_rtp.exe --gpu-render` 生成 180 帧，经过本机 H.264、WebRTC、解码及 Qt Quick D3D11 离屏绘制。`--stress` 生成 3600 帧，检查时序和颜色码。在 Windows 的 offscreen 插件缺少字体时，可给测试进程设置 `QT_QPA_FONTDIR` 为系统字体目录。
- [独立两机测试](tests/link/README.md) 使用受限私网 UDP 和一次性管道传递会话描述，Linux 可用 FFmpeg 离屏解码。查看接收帧率和间隔时应与物理屏幕刷新率、操作到显示延迟区分开。

测试工具和隔离核心进程均不包含在便携包里。
