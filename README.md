# PaDesk

[下载最新版本](https://github.com/Passer1072/PaDesk/releases/latest) · [桌面构建](desktop/README.md) · [网页部署](web/README.md) · [协议](docs/protocol.md) · [GPL-3.0-only](LICENSE)

PaDesk 把聊天、传文件和屏幕共享放在同一个设备会话里。打开「书房电脑」，可以先发一组原图，稍后取回归档，也可以请求查看这台电脑的桌面。

**使用前需要兼容 PaCore API 1.4 的服务。** 这个仓库包含 Windows、Linux 和 Web 客户端，以及配套的协议文档和测试工具。服务端单独维护。公开版没有预设服务器、托管账号或通用邀请码。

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

- 在会话内发送文字、语音、图片和文件，查看已读状态。向上滚动时按需加载历史。
- 通过好友码添加联系人，为对方设置本地备注。好友直传需要双方授权，建立直连时双方可能看到彼此的网络地址。
- 区分聊天归档和独立上传。云盘一键清理默认保留独立上传的文件，永久删除前会显示数量和容量。
- 公网文件数据走 WebRTC，直连失败时保留进度供重试。登录和信令可以使用 HTTPS 服务。
- 只有同一账号下已批准的设备可以请求远控。Windows 主机每次选择拒绝、仅共享屏幕或允许操作。好友关系不授予远控权限。当前不支持无人值守登录或控制 Windows 安全桌面。

## 构建与贡献

桌面端使用 C++20、Qt 6 和 CMake。网页端的构建与测试命令见 [Web README](web/README.md)。部分集成测试需要独立的测试服务。请使用合成账号，避免把生产设备、私钥和邀请凭据写入测试数据或问题报告。

| 方向 | 文档 |
| --- | --- |
| 桌面开发与界面测试 | [构建](desktop/README.md) · [界面接口](desktop/BRIDGE.md) · [QA](qa/README.md) |
| 消息和存储 | [基础协议](docs/protocol.md) · [云盘和分页](docs/cloud.md) |
| 多媒体与连接 | [文件直连](docs/rtc.md) · [远控会话](docs/remote.md) · [网络验证](docs/network-lab.md) |

## 许可

Copyright © 2026 Passer1072. PaDesk 原创代码按 [GNU GPL 第 3 版](LICENSE)（`GPL-3.0-only`）授权，不附带任何担保。第三方组件保留各自许可。桌面组件详见[第三方声明](desktop/licenses/README.md)。相应版本的依赖源码归档见 [Releases](https://github.com/Passer1072/PaDesk/releases)。
