# 受限双进程合成视频测试

`video_link` 独立构建，不随 PaDesk 发行。仅链接生成的测试画面、视频编解码、WebRTC 传输，以及所需 Qt 和系统运行库。没有采屏、真实输入、账号登录、文件传输或远控 UI 代码。仅通过父进程管道传递一次信令，不提供信令监听端口，不使用 STUN 或 TURN 服务器。

## 构建

从仓库根目录运行。Windows 需 64 位 MSVC、支持媒体轨的 libdatachannel、Qt Core、Gui、Network、Multimedia，以及可直接处理 D3D11 纹理的 Media Foundation 编码器。

```powershell
cmake -S desktop/tests/link -B build/desktop-link -G "Visual Studio 17 2022" -A x64 "-DCMAKE_PREFIX_PATH=$env:QT_ROOT" "-DPADESK_RTC_ROOT=$env:RTC_ROOT"
cmake --build build/desktop-link --config Release --parallel 4
ctest --test-dir build/desktop-link -C Release --output-on-failure
$env:Path = "$env:QT_ROOT\bin;" + $env:Path
python.exe -B desktop/tests/link/local.py build/desktop-link/Release/video_link.exe --seconds 5
```

Linux 只做接收和真实视频解码。构建环境使用与 Qt 运行库版本完全一致的 FFmpeg 头文件、libavcodec、libavutil、OpenSSL 3 以及启用媒体的 libdatachannel。程序使用 QCoreApplication，不依赖显示会话。

```bash
cmake -S desktop/tests/link -B build/video-link -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$QT_ROOT" -DPADESK_RTC_ROOT="$RTC_ROOT"
cmake --build build/video-link --parallel 3
ctest --test-dir build/video-link --output-on-failure
ldd build/video-link/video_link
```

## 两台授权测试机

分别指定两个**实际属于测试端点的私有 IPv4**。只允许 RFC 1918 数字地址或两端同时使用 127.0.0.1。必须是 Host/UDP 直连，双方会核对 ICE 最终选中的地址。只在这两台机器使用以下参数，示例变量指代操作者已经确认的端点。

- Windows 发送端使用 `video_link.exe --send --bind WINDOWS_IP --peer LINUX_IP --seconds 60`。
- Ubuntu 接收端使用 `./video_link --receive --bind LINUX_IP --peer WINDOWS_IP --seconds 60`。
- 每个进程使用独立的 stdin、stdout 和 stderr 管道。父进程必须验证 SSH 服务端身份，不能分配交互终端。对等描述含会话密钥材料和地址，避免保存或显示。
- 先读取接收端 stdout 首行，验证 JSON 的 type 为 offer，再把原行连同换行写进发送端 stdin 并 flush。随后将发送端首行 type 为 answer 的完整 JSON 按同样方式交回接收端。每行上限 100000 字节，不能合并标准错误流。
- 两边自动开始，持续时间范围 2 至 90 秒。协商限时 30 秒，全流程限时为设定秒数加 40 秒。结束时分别读取两边 stdout 的 result 记录及进程退出码，回收父进程创建的子进程。参考 [local.py](local.py) 的回环管道示例。

## 如何读结果

`target` 为期望总帧数，`sent` 为真正进入传输的帧，`received` 为按时间戳去重的完整视频帧，`decoded` 为满足尺寸要求的解码帧。发送侧 `missing` 等于 target 减 sent，接收侧等于 target 减 received。用 sent 减 received 查看网络与组帧损失，用 received 减 decoded 检查解码失败或等待关键帧时丢弃的帧。成功退出不保证零丢帧，需检查这些数值。这些指标不能直接解释成 IP 包丢失率。

`fps` 在首帧至末帧之间统计，启动等待单列在 `ready_ms` 和 `first_frame_ms`。`encode_ms`、`decode_ms`、`interval_ms` 和数据通道 `rtt_ms` 均有 p50/p95/p99。`wire_payload_mbps` 仅计算编码视频负载，未计入 UDP、SRTP 或链路层开销。`color_checks` 与 `color_mismatches` 独立验证合成图颜色变化。此工具不测量真实采集、物理显示、手指操作延迟或完整桌面内容的画质。

退出码 2 表示参数或管道错误，3 为 Linux 不提供编码，77 为本机编解码器不支持。8、14、16、17 指向直连路径及连接状态。10 至 13 为本地纹理、编码或队列异常。15、18、19 为确认或帧校验错误。20 和 21 为管道损坏或对等信令不合规，22 和 23 为协商或整体超时。


## 分片重排和恢复

`h264_ingress` 是独立的离线测试。它分别以六种顺序提交同一帧的三个分片，再验证缺片、重复、混合 NAL、整帧缺失、序号与时间戳回绕、RTCP、字节和包数上限。重传测试在内存中把合法的 NACK 交给 libdatachannel 的 RtcpNackResponder，比较补回的字节和原帧，并验证未协商 NACK 时不会发送请求。

接收端只保留一个 RTP 时间戳，最多 2048 个包和 2.5 MiB。完整帧一到即交给解包器。收到标记包但仍缺少 1 至 8 个包、序号跨度小于 512 且双方协商了通用 NACK 时，可以请求补片。每次只发一个 PID 加 16 位掩码，每帧至多一次，两次至少间隔 30 毫秒。新帧到达后不继续等前帧。

- `lost_units` 计数表示接收器通知上层需要恢复的次数。一次事件可能涉及多帧。`decode_failures` 用于区分真正进入解码器后出错的帧。
- `nack_requests` 为发出的请求数。`completed_after_nack` 为提出请求后完成重组的帧数。自然晚到的包也可能填补缺口，不能据此推断重传成功率。
- `transport_fault` 是测试进程报告的异常。若已经完成停止握手，随后通道关闭以 `closed_after_stop` 单独标记。应同时查看两端退出码，保留失败样本。



## 可重复的本机丢片对照

先按前述 Windows 步骤生成 `video_link.exe`，在 PaDesk 根目录执行。此功能只编入合成链路测试，要求双方都绑定到本机 `127.0.0.1`。发送端将生成的 RTP 包放到重传缓存后，在保护并交给网络之前省略一份。模拟不会改动操作系统、真实网络、接收端认证或防重放设置。

~~~powershell
$exe = 'build/desktop-link-check/Release/video_link.exe'
python.exe -I -B desktop/tests/link/local.py $exe --seconds 6 --sample-loss fragment
python.exe -I -B desktop/tests/link/local.py $exe --seconds 6 --sample-loss marker --fixed-refresh
python.exe -I -B desktop/tests/link/local.py $exe --seconds 6 --sample-loss marker
~~~

- `fragment` 在第 29 帧起每 48 帧省略一个非末包。首帧序号为零。使用默认的 `h264-rtp-v1` 路径，在传递协商描述前先检查通用 NACK。回环重传足够快时，可以在下一帧前补齐。
- `marker` 每 120 帧省略偏移为 39、46、53、60 的末包。每 6 秒共省略 12 个末包。这是短时间内重复缺帧的压力场景，丢片时刻刻意固定，不模拟真实运营商概率分布。
- `--fixed-refresh` 在两端启用原先 400 毫秒固定间隔。默认使用与桌面共用的 `KeyframeBudget`。`max_interval_ms` 是相邻解码帧之间最长的空档，`sample_dropped` 只在发送端统计。比较时应同时列出总帧数、成功解码数、最长间隔、关键帧数和视频负载。不能将这个间隔解读为键鼠延迟。
- 真实网络测量不启用任何人为丢片。候选对可见前不允许开始发送，若整个检查窗口未能核实测试端点，丢弃本轮并记录失败。每秒和每次提交视频时仍复核端点。

