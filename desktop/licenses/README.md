# PaDesk 桌面端第三方组件

此目录随 Windows 与 Linux 客户端一同提供。以下为发布构建的主要依赖。自行构建时，请按实际使用的版本核对许可、源码及平台运行库。各组件的商标归相应权利人所有。

| 组件 | 用途和源码 | 许可文件 |
|---|---|---|
| Qt 6.12.1 | Qt Core、GUI、Network、WebSockets（Windows）、SQL、Concurrent、Widgets、QML、Quick、Controls、Multimedia、SVG 等动态库及插件。[上游源代码](https://download.qt.io/archive/qt/6.12/6.12.1/submodules/) 与 [第三方归属](https://doc.qt.io/qt-6/licenses-used-in-qt.html) | [LGPL 3.0](Qt-LGPL-3.0-only.txt) 与 [GPL 3.0](Qt-GPL-3.0-only.txt) |
| FFmpeg 9.0.2 | Qt Multimedia 运行时及 Linux 可选 H.264 解码。[官方源代码](https://ffmpeg.org/releases/ffmpeg-9.0.2.tar.xz) 与 [Qt 构建说明](https://doc.qt.io/qt-6/qtmultimedia-attribution-ffmpeg.html) | [LGPL 2.1 或更高版本](FFmpeg-LGPL-2.1.txt) |
| libsodium 1.0.22 | [密钥生成、加密和认证](https://github.com/jedisct1/libsodium/tree/1.0.22-RELEASE) | [ISC](libsodium-ISC.txt) |
| libdatachannel 0.25.0 | [WebRTC、数据通道和媒体](https://github.com/paullouisageneau/libdatachannel/tree/v0.25.0) | [MPL 2.0](libdatachannel-MPL-2.0.txt) |

Linux 发行包还使用 [ICU 73.2](https://github.com/unicode-org/icu/releases/tag/release-73-2)，见 [许可及第三方声明](ICU-73.2.txt)。

WebRTC 所用依赖的许可包括 [plog](plog-MIT.txt)、 [libjuice](libjuice.txt)、[libsrtp](libsrtp.txt)、[OpenSSL](OpenSSL.txt) 及 [usrsctp](usrsctp.txt)。SQLite 的[公开说明](https://sqlite.org/copyright.html)随 Qt SQLite 插件一并适用。

Qt、FFmpeg 等共享库按平台使用独立的动态文件。保留原文件副本后，可在测试目录中用同一架构及兼容 ABI 的构建替换相应库。PaDesk 不限制为调试这些库的修改而进行的逆向工程。在 [v0.2.4 发布页面](https://github.com/Passer1072/PaDesk/releases/tag/v0.2.4) 可取得客户端对应版本源码和第三方源码包。PaDesk 构建和替换说明见 [桌面端文档](https://github.com/Passer1072/PaDesk/blob/v0.2.4/desktop/README.md)。

Windows 使用操作系统提供的 D3D11、DXGI、Media Foundation 和凭据保护服务。随附的 Microsoft Visual C++ 运行库、DXCompiler 和 DXIL 依其各自条款提供。Linux 使用系统和 Qt 运行时提供的图形、声音及 TLS 库。
