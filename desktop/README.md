# PaDesk 原生桌面端 0.2.8

使用 C++20、Qt 6、libsodium、SQLite 和可选 libdatachannel。应用入口在 `src/main.cpp`，QML 从 `qrc:/qml/Main.qml` 加载。界面契约见 [BRIDGE.md](BRIDGE.md)，共享的网络与媒体协议见 [PaCore v1](../docs/protocol.md)、[v1.1 云盘和历史](../docs/cloud.md)、[文件直连](../docs/rtc.md) 和 [远控协议](../docs/remote.md)。

## Windows 构建与离屏验证

需要 64 位 Visual Studio 2022 C++ 桌面工具链、CMake 3.24 以上及 Qt 6.6 以上（含 Qt WebSockets）。当前构建使用 Qt 6.12.1。下列命令从 PaDesk 仓库根目录运行。公开构建不带服务地址、证书指纹或 SSH 主机公钥。登录时输入自己的 HTTPS 服务地址。

```powershell
$qt = (Resolve-Path -LiteralPath .\vendor\Qt).Path
$sodium = (Resolve-Path -LiteralPath .\vendor\libsodium).Path
cargo build --manifest-path account/Cargo.toml --locked --release --lib --target-dir build/account
$account = (Resolve-Path -LiteralPath .\build\account\release\padesk_account.lib).Path
cmake -S desktop -B build/desktop -G "Visual Studio 17 2022" -A x64 "-DCMAKE_PREFIX_PATH=$qt" "-DSODIUM_ROOT=$sodium" "-DPADESK_ACCOUNT_LIBRARY=$account" -DPADESK_REQUIRE_ACCOUNT=ON -DBUILD_TESTING=ON
cmake --build build/desktop --config Release --parallel 5
$env:Path = "$qt\bin;" + $env:Path
ctest --test-dir build/desktop -C Release --output-on-failure
& .\desktop\package-win.ps1
```

默认从 `vendor/rtc/libdatachannel-v0.25.0-windows-x64` 查找 libdatachannel。也可设置 `-DPADESK_RTC_ROOT=<安装前缀>`。Windows 便携目录为 `build/desktop/dist`，应整体分发。打包脚本会暂时去掉 Qt SDK 搜索路径，以离屏模式启动已部署程序并检查 Qt Quick、SVG、SQLite、TLS 和 libsodium。可在可写的工作目录手动运行 `PaDesk.exe --self-check`。此检查还会尝试 JPEG、音频解码器、合成 NV12 帧和 Qt 视频接收器，不发起登录。部署目录中的 `qt.conf` 将 Qt 插件和 QML 搜索位置限定为随包文件。Shell 图标从项目的 `assets/padesk.svg` 经 `tools/icon.cpp` 生成多尺寸资源，版本号由 CMake 项目统一管理。

构建机器可以用 [verify-win.ps1](verify-win.ps1) 对本机生成的 ZIP 做可重复验证。先在空目录解压，清除 Qt 相关环境变量，PATH 仅保留系统目录，用隔离的配置启动实际交付的程序。成功后只在验证目录加入 QtTest 和测试程序，继续运行桌面、直连、编码和渲染测试。示例如下。

```powershell
& .\desktop\verify-win.ps1 -BuildDirectory .\build\desktop -Archive .\build\desktop\PaDesk-Windows-x64-0.2.8.zip -TestCore .\build\desktop\pacore-test.exe -OutputDirectory .\build\desktop\portable-validation
```

验证脚本要求空的目标路径和支持 D3D11 硬件编码的系统。这种隔离验证仍共享当前电脑的系统 DLL、驱动、字体及系统组件，需要另外在目标系统测试实际显示、采集、声音和驱动。用户运行说明见 [START.md](windows/START.md)，第三方声明见 [licenses](licenses/README.md)。

## Ubuntu 构建

依赖 Qt 6 Core、Gui、Widgets、Network、Sql 与 QSQLite、Concurrent、Qml、Quick、QuickControls2、Svg、Multimedia、Test，以及 libsodium-dev。需要系统的 Qt Quick Controls Basic、Layouts、Shapes、Window 和 SVG 插件。使用同一 ABI 的编译器和 libdatachannel 安装包。

```bash
cargo build --manifest-path account/Cargo.toml --locked --release --lib --target-dir build/account
cmake -S desktop -B build/linux -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$QT_ROOT" -DPADESK_RTC_ROOT="$RTC_ROOT" -DPADESK_LAN_CERT_SHA256="$PADESK_LAN_CERT_SHA256" -DPADESK_ACCOUNT_LIBRARY="$PWD/build/account/release/libpadesk_account.a" -DPADESK_REQUIRE_ACCOUNT=ON
cmake --build build/linux --parallel
ctest --test-dir build/linux --output-on-failure
```

设置 `-DPADESK_RTC=OFF` 可编译仅支持受信内网文件数据通道的版本，无法通过其他设备补齐云端已清除的记录。Ubuntu 客户端可作为远程查看端。Windows 可在标准用户的已登录交互会话中作为被控端。

预编译的账号库可通过 `PADESK_ACCOUNT_LIBRARY` 指定，头文件目录 `PADESK_ACCOUNT_INCLUDE_DIR` 默认为 `../account/include`。正式构建启用 `PADESK_REQUIRE_ACCOUNT=ON`。开发时若省略该库，只能连接没有通告 OPAQUE 的旧核心。通告 OPAQUE 后遇到任何认证错误均会终止流程。

搭配 Qt 自带 FFmpeg 使用时，请在 `PADESK_FFMPEG_ROOT/include` 或 `PADESK_RTC_ROOT/include` 中放置对应版本的 libavcodec 和 libavutil 开发头，含构建生成的 avconfig.h。测试组合使用 Qt 6.12.1 和 FFmpeg 9.0.2。Linux 原生查看端启动解码前会比对两个库的完整版本号。开发包不可用时可禁用 `-DPADESK_FFMPEG=OFF` 并使用协商后的 JPEG。启用直接链接的版本仍需在发布包中保留相应动态库及全部传递依赖。Qt OpenSSL stub 与系统加密提供程序需按实际链接情况验证。

## 从固定 SDK 制作 Linux 公开版

有已经准备好的 Qt、sysroot、FFmpeg 头文件、libsodium 和 libdatachannel 时，设置 `PADESK_WORK` 指向 SDK 目录。在支持 `unshare --net` 和 `ip` 的隔离构建环境中从根目录执行以下命令。`PADESK_TEST_CORE` 是可选的本地兼容服务测试程序。留空时跳过服务端联测。

```bash
cargo build --manifest-path account/Cargo.toml --locked --release --lib --target-dir build/account
bash tools/build-linux.sh
bash tools/package-linux.sh
```

公开构建在独立缓存中完成，输出到 `build/public-linux/`。只在复制的安装目录中替换同架构、兼容 ABI 的 Qt 和媒体共享库，保留原件。更换后运行 `./PaDesk --self-check` 或 Windows 的 `PaDesk.exe --self-check` 验证加载。

## 定制预设

公开构建的服务器预设、LAN 探测、本机初始化与核心专用 SSH 通道默认关闭。预设值仅供独立部署方编译自己的专用版本。为此在独立的未跟踪目录中用 `cmake -C .local/pacore.cmake -S desktop -B build/private` 等方式载入自己的配置。可用参数见 [CMakeLists.txt](CMakeLists.txt) 中的 `PADESK_PUBLIC_URL`、`PADESK_LAN_URL`、`PADESK_WIFI_URL`、`PADESK_LAN_CERT_SHA256`、`PADESK_LOCAL_BOOTSTRAP` 和 `PADESK_KNOWN_HOSTS_FILE`。不要将任何实际配置、私钥或定制版本上传到公开仓库。

## 常规使用

- 首次启动有内网指纹的版本默认使用网线直连，家庭 Wi-Fi 和公网地址可在登录页切换。两条内网 IP 必须通过预置证书核验。公网域名按系统信任链核验。三者共用一份设备密钥、聊天记录、信任记录和断点状态。其它自定义核心按来源隔离。
- 仅当定制构建已开启本机引导，Windows 用户明确点击注册、邀请码留空、目标为已知正式入口且设备挑战成功时，可读取当前用户 DPAPI 保护的一次性引导文件。账号成功创建后移除相同的文件。注册过的用户直接登录。
- 验证同账号新设备时，请对照两台屏幕上的公钥指纹。成员邀请码用于注册，好友码用于添加好友。好友不能调用系统终端或请求远控。
- 当 PaCore 通告 `transfer_offers=1` 时，聊天附件先发邀请。接收方点击后授权本次文件直传，直连可能向对方暴露网络地址。双方在线时持续等待，接收方离线、直传网络中断或发送方点「立即发送」时转云。单文件同意不更改长期设备授权。即使已归档，收件仍须点击。
- 直传校验完成后，云盘空间足够时自动归档。空间不足时仅直传，暂停的任务须手动继续。「已归档」表示核心已确认完整归档，对方可在发送端离线时取件。发送端须保留原文件直至归档完成。接收方先将认证过的密文块写入本地缓存，再在目标目录校验并无覆盖发布。缓存与目标文件同时存在时，请预留约两份文件的磁盘空间。
- Windows SSH 入口由所有者显式启动系统 Windows Terminal 和 OpenSSH。PaCore 通道固定绑定 Ubuntu 主机 Ed25519 公钥，见 [终端说明](../docs/terminal.md)。凭据输入在系统终端内完成。当前版本未嵌入 ConPTY 终端。
- 文件内容使用端到端加密。支持 WebRTC 直连核心与经指纹验证的局域网入口。每次直连读取均核对授权和源文件。旧核心沿用先归档流程，双方可在收到文件卡片后再开启设备直连。旧协议的短时文件引用只在当前会话内保留，最多 30 分钟、16 份。
- 普通分块禁止通过公网 HTTPS 入口传输。仅当核心明确支持、WebRTC 网络失败、任务仍在运行且为单块非视频文件时，才可将不超过 2,000,000 字节的文件密文交给专用备用接口。禁止拆分大文件使用该接口。权限拒绝、校验错误、暂停与取消均不会触发备用传输。上传结果未知时先重新读取服务端的接收状态。
- 聊天选择、拖放、粘贴的附件按会话暂存，发送前不预留额度。输入框的文字、引用、待发附件与剪贴图片在本机加密保存，不加入历史同步或聊天备份。私人云盘仍会在选定项目后直接上传。
- 本机登录密码用于 Argon2id 派生密钥，解锁加密的设备身份和本机历史密钥。Windows 额外使用当前用户 DPAPI。访问令牌默认只存在于进程内。Windows 可选「记住我」，用当前用户的 DPAPI 保护本地会话和设备密钥，不保存密码。主动退出账号、取消记住或授权失效后需重新登录。启动选项的范围见 [Windows 使用说明](windows/START.md)。聊天正文、文件清单、传输密钥和本机路径在 SQLite 中逐条认证加密。原始文件、用户主动保存的文件及本机生成的截图和语音属于用户本地文件，请按敏感程度保护系统账号和磁盘。

## 好友、聊天记录和私人云盘

- 支持账号好友的 PaCore 在双方确认好友码后，允许双方当前和以后批准的设备收发消息和文件。旧服务只为两台设备配对。
- 名单、私人备注、好友设备会话置顶和上次打开的好友设备跟随账号。点好友展开列表，直接进入上次使用的设备。断网时的选择暂存本机，下次读取成功后采用服务器记录。同步时保留当前聊天，草稿和外观留在本机。
- 移除一台好友设备时，本账号所有设备与该目标断开。删除整位好友会解除双方所有配对并清除双方各自保存的备注、置顶和上次选择。
- 登录获取摘要和事件游标，打开会话先读本机最近 40 条，再按索引补齐缺失的密文。向上翻页或搜索可逐页查看更多。只有通过验证且可见的消息才会发送已读回执。支持账号历史时，原设备可分批加密旧消息，获批的同账号设备解锁后可同步同一好友设备的会话。云端缺失记录优先保留本机副本，也可通过获批的本人设备直连补齐。
- 「私人云盘 → 存储管理」提供本机和云端两个视图。本机历史加密长期保留，用户可选择移除、导出或导入加密备份。备份不包含附件原件、未发送文件和草稿。云端聊天预留默认取账号总容量三分之一和 500 MB 中较小者，可调整至 0，超出后按顺序滚动移除最早的云端记录。清理云端聊天会保留本机记录、聊天附件和独立上传。
- 云盘使用同账号设备共享的随机密钥。新设备加入时，请核对公钥指纹后再批准。若全部设备都丢失，需已建立密码保护的恢复密钥包，在申请设备通过审批后用原密码登录。管理员不持有用户的解密密钥。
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
