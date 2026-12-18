# PaDesk

[下载最新版本](https://github.com/Passer1072/PaDesk/releases/latest) · [桌面构建](desktop/README.md) · [网页部署](web/README.md) · [协议](docs/protocol.md) · [GPL-3.0-only](LICENSE)

PaDesk 把聊天、传文件和屏幕共享放在同一个设备会话里。打开「书房电脑」，可以先发一组原图，稍后取回归档，也可以请求查看这台电脑的桌面。

**0.2.8 完整功能需要支持新版登录、聊天历史和文件邀请的 PaCore。** 详见[升级与兼容性](docs/storage.md)。 这个仓库包含 Windows、Linux 和 Web 客户端，以及配套的协议文档和测试工具。服务端单独维护。公开版没有预设服务器、托管账号或通用邀请码。

## 先选一个客户端

| 平台 | 如何启动 | 说明 |
| --- | --- | --- |
| Windows 10 / 11 x64 | 完整解压 Windows ZIP，运行 `PaDesk.exe` | [使用说明](desktop/windows/START.md) · 可在登录状态下共享桌面 |
| Ubuntu x86_64 | 解压 Linux tar.gz，在图形会话运行 `./PaDesk` | 需要 OpenSSL 3 和 X11 或 Wayland，可作为查看端 |
| Web / iPhone Safari | 打开管理员部署的 HTTPS 站点，可添加到主屏幕 | [部署和安装](web/README.md) · 需要同源 `/v1/` 服务 |

下载后可用 `SHA256SUMS` 核对文件。Windows 便携版未做代码签名，使用普通用户运行即可。桌面端首次启动时输入自己的 PaCore HTTPS 地址。新设备登录已有账号时，请在受信设备上核对完整指纹再批准。建议先试传一个小文件并核对内容。

## 一次设备会话能做什么

| 设备消息 | 云端文件 |
| --- | --- |
| ![测试设备之间的网页会话](docs/session.png) | ![私人云盘的分类和清理入口](docs/drive.png) |

- 好友优先显示备注，头像角标合计未读数。点好友就能进入上次打开的设备。好友、备注、置顶和上次使用的好友设备随账号同步。草稿与外观留在本机。
- 在同一好友设备的会话中，已批准的本机、浏览器和其他设备可共享加密历史与已读状态。默认先读最近 40 条，向上滚动时再补齐。换设备时请保留原设备的数据，以便迁移。
- 选择、粘贴或拖入附件后，先在输入框上方检查收件设备和内容。按 Enter 或点「发送」才发出。对方在线时先等待同意，对方点文件后才连接。单次文件直连可能让双方看到网络地址。
- 对方离线、选择「立即发送」或直连失败时自动转到 PaCore。容量足够时，直传成功也会在发送方云盘留一份。超额仅直连。大文件只走加密数据通道，受限网络会排队。启用小文件备用通道时，非视频整件上限为 2,000,000 字节。
- 本机长期保存加密记录。云端按账号独立滚动保留，默认占用总配额的三分之一，最多 500 MB。文件实体只计上传者一次。清云端记录会保留本机副本，云盘一键清理默认仅选聊天附件。
- 只有同一账号下已批准的设备可以请求远控。Windows 主机每次选择拒绝、仅共享屏幕或允许操作。好友关系不授予远控权限。当前不支持无人值守登录或控制 Windows 安全桌面。

## 构建与贡献

桌面端使用 C++20、Qt 6 和 CMake。[账号组件](account/README.md)使用 Rust，同时生成原生静态库和 WebAssembly 模块。网页端的构建与测试命令见 [Web README](web/README.md)。部分集成测试需要独立的测试服务。请使用合成账号，避免把生产设备、私钥和邀请凭据写入测试数据或问题报告。

| 方向 | 文档 |
| --- | --- |
| 桌面开发与界面测试 | [构建](desktop/README.md) · [界面接口](desktop/BRIDGE.md) · [QA](qa/README.md) |
| 消息和存储 | [使用和迁移](docs/storage.md) · [基础协议](docs/protocol.md) · [云盘和分页](docs/cloud.md) |
| 多媒体与连接 | [文件直连](docs/rtc.md) · [远控会话](docs/remote.md) · [网络验证](docs/network-lab.md) |

## 许可

Copyright © 2026 Passer1072. PaDesk 原创代码按 [GNU GPL 第 3 版](LICENSE)（`GPL-3.0-only`）授权，不附带任何担保。第三方组件保留各自许可。桌面组件详见[第三方声明](desktop/licenses/README.md)。相应版本的依赖源码归档见 [Releases](https://github.com/Passer1072/PaDesk/releases)。
