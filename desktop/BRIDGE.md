# PaDesk 桌面接口

QML 根为 `qrc:/qml/Main.qml`，上下文对象名为 `desk`。资源将递归打包 `qml/` 与 `assets/`，包含 Qt SVG 支持。界面从属性读取状态，网络请求均异步，数据变化时属性自动更新。所有列表用 `QVariantList` 包含 `QVariantMap`，QML 通过 `modelData` 取值。所有 id 为字符串，时间为本地时间格式化字符串。文本和文件名均为不可信纯文本，请显式使用 Text.PlainText。拖放请传递本地 URL 数组。

## 登录与设备

- `serverUrl`、`loginName`、`deviceName`、`displayName`、`deviceId`、`accountId`、`downloadDir` 是字符串，前三个供首次登录的默认值。密码不会通过属性返回。
- `authenticated` 为会话已获得访问许可，`pendingApproval` 为当前设备在等待批准，`busy` 为登录/账户操作中，`online` 为核心最近可达。状态栏分别读取 `statusText`、`errorText`。清空错误调用 `clearError()`。网络失败保留本地记录。
- `login(serverUrl, loginName, password, deviceName)`，`logout()`，`refresh()`。
- `devices` 中每个对象有 `id, name, owner, platform, mine, online, pending, lastSeen, lastMessage, lastTime, unread, pinned, fingerprint`。布尔值为 mine/online/pending/pinned，unread 为整数。当前设备由 deviceId/deviceName 表示，不列入会话列表。待批准的设备单列在 `pendingDevices`，不进 devices。
- `selectDevice(id)` 切换会话，`selectedDeviceId` 与 `selectedDevice` 同步更新，未选中为 "" 与 {}。本地置顶通过 `pinDevice(id, bool)`。
- `approveDevice(id)`、`revokeDevice(id)`。邀请通过 `createInvite()` 获取 `inviteCode`，`acceptInvite(code)` 接受。仅用户明确发起时展示邀请码，禁止自动复制。具体账号注册及邀请权限随服务端契约更新。

## 聊天与传输

- `messages` 为当前会话记录，按旧到新排列。每个对象有 `id, mine, type, text, time, state, fileName, size, sizeText, progress, localPath, transferId, replyTo, replyText`。mine 为布尔，type 取 text/file/folder，size 为字节数，progress 为 0..1 的小数，localPath 为空则不可打开。state 取 sending/sent/received/failed/uploading/hosted/downloading/paused/saved/canceled。文件托管与本地保存分别显示，不能显示未经确认的已读或已送达。纯文字的 text 为消息内容。
- `sendText(text)`、`reply(messageId,text)`、`forward(messageId,deviceId)`（文本，或有本地完整副本的文件）、`deleteLocal(messageId)` 仅删除本机记录。仅发送方可撤回消息，收件人此前保存的文件不受影响。搜索用 `searchMessages(query)`，清空字符串恢复当前会话全部近期记录。
- `chooseFiles()`、`chooseFolder()`、`sendFiles(urls)` 对当前会话发起传输。选择下载目录 `chooseDownloadDir()`。接收方主动点击 `download(messageId)` 后开始下载，文件已在核心托管，下载后可离线使用。
- `transfers` 为跨会话传输列表。每个对象有 `id, messageId, deviceId, deviceName, direction, fileName, size, sizeText, done, doneText, progress, state, speedText, localPath, error, time`。direction 取 upload/download。done 为已完成字节数，progress 与 state 同消息定义。
- `pauseTransfer(transferId)`、`resumeTransfer(transferId)`、`cancelTransfer(transferId)`，打开及定位用 `openFile(messageId)`、`revealFile(messageId)`，仅限已保存的本地文件。
- 无对应服务协议/权限的功能不要显示为已实现。任何字段的新增和调整须同步本文件。

## v1 协议补充（优先于上面同名字段）

- `registerAccount(serverUrl, loginName, password, deviceName, code)` 首位用户凭初始化码注册，此后通过所有者发放的一次性成员码注册。用户名 3..32 位英文、数字、点、横线、下划线。密码至少 12 字符。`owner` 为当前身份是否有发放成员码的权限。公开版首次登录时手动填写 PaCore HTTPS 地址。预设入口和本机初始化只适用于按需配置的构建。待批准页展示 `fingerprint`（本设备公钥指纹）。
- `createInvite()` 发放一次性好友码，绑定双方具体设备。`createMemberInvite()` 发放一次性注册邀请码，限 owner。`inviteCode`、`inviteKind`（contact/member）、`inviteExpires` 为结果，`clearInvite()` 清空显示。联系人解除 `removeContact(id)`。设备改名 `renameDevice(id, name)` 仅限自己。
- `quotaBytes`、`usedBytes`、`quotaText`、`usedText` 为核心存储用量和配额。
- `retract(messageId)` 仅自己发出的消息，停止对方后续下载，不能删除已下载的本地副本。消息布尔字段 `read`、`retracted`。已撤回时 state 为 retracted，text 为提示语。设备列表 `pinned` 与服务器同步。
- `copyText(text)`、`chooseImages()`，消息与传输的 `thumbnailUrl` 为已审核的本地位图缩略图地址或 ""。图片 type=image，视频 video，语音 voice，默认按普通附件处理。设备与待批准项均有 `fingerprint`。聊天中未下载的接收附件 state 为 received，上传完成且对端尚未下载的发送附件 state 为 hosted。可使用 `retryMessage(messageId)` 重试发送失败的文本。
- 入口会设置应用名和组织名。Qt 资源包含 *.js 和所有 qmldir。

## v1.1 增量接口

- 设备附加 `ownerId`、`alias`。按 ownerId 分组，显示 alias 或原始 owner。通过 `renameContact(ownerId, alias)` 修改私有备注，空字符串清除。通过 `removeFriend(ownerId)` 删除双方账号间的所有配对，单独解除仍使用 `removeContact(id)`。
- `messages` 仅含当前会话已加载页。搜索仅筛选这些行。通过 `hasMoreMessages`、`loadingOlderMessages`、`loadOlderMessages()` 上滑取更早记录。QML 记录首个可见条目的 id 与偏移用于翻页定位。通过 `markVisibleMessages(ids)` 更新真实可见消息集合。发文字的 `sendText` 和 `reply` 仅在已经入队时返回 true。
- `refreshDrive()` 打开或刷新私人云盘，`closeDrive()` 释放当前列表，`loadOlderLibrary()` 使用服务端游标。监听 `loadingLibrary`、`hasMoreLibrary`、`driveReady`、`driveStatus`。单页最多 40 项，清单最多并发获取 4 项。
- `library` 的每一项含 `id, messageId, scope, deviceId, deviceName, owner, mine, type, state, fileName, size, sizeText, localPath, time, progress, canDelete, canDownload`。scope 取 drive 或 chat。state 取 uploading 或 committed。上传使用 `uploadLibraryFiles()`、`uploadLibraryFolder()`、`uploadLibraryUrls(urls)`。下载使用 `downloadLibrary(id)`。仅在有本机副本时允许 `sendLibraryTo(ids, deviceId)`，会创建新的加密上传。
- 用量附加 `reservedBytes, reservedText, availableBytes, quotaWarning, quotaExceeded`。额满信号为 `quotaAlert(message)`。点击清理时默认 `previewCleanup("chat")`，可选 scope 为 chat、drive、uploads、all。单项或多选使用 `deleteHostedBatch(ids)`。等待 `cleanupReady(count, bytesText, scope)` 后显示完整影响，明确确认后 `confirmCleanup()`，取消则 `cancelCleanup()`。请求进行中及预览期间 `cleanupBusy` 为真。
- 拖放使用 `sendFilesTo(urls, deviceId)`，防止会话变更后误投递。截图用 `prepareClipboardImage()` 快照并绑定接收方，确认后 `sendClipboardImage()` 或 `discardClipboardImage()`。录音用 `startRecording()` 及 `stopRecording(send)`。SSH 仅在 `owner && sshAvailable` 时提供 `openCoreSsh(user)` 或 `openSsh(host, user, port)`。前者只连接预设 PaCore，并在退出时断开。
- 远程协助由 `desk.remote` 暴露，详见 [远控接口契约](../docs/remote.md)。

## 0.2.0 远控画面

- `desk.remote.videoActive` 表示当前正在跑协商后的视频通道，切换 JPEG 后自动变为 false。`frameWidth`、`frameHeight` 以有效画面为准。`fps` 与 `bitrateKbps` 为最近统计周期内的实际帧率和编码负载，`droppedFrames` 为本端累计丢帧，`hardwareVideo` 反映发送端编码器状态。
- 每个可见的原生查看窗口在进入视频状态后调用 `bindVideoSink(videoOutput.videoSink, true)`，隐藏、销毁或降级时解除绑定。可见区域按 `VideoOutput.contentRect` 扣除留黑区，JPEG 显示使用 `frameUrl` 及图片实际绘制区域。只对画面内部坐标进行 0 到 1 归一化。
- `setQuality(maxWidth, fps, quality)` 设置观看上限，H.264 与 JPEG 分别处理能力约束。窗口失焦、退出画面、降级及 Esc 先撤销焦点，已按下的按键和鼠标按钮要结束。被控端所有能力取自本机当次授权。
- 受邀成员的已批准设备可参与文件直连。远控仍只接受同账号设备的请求。云盘默认清理使用 `previewCleanup("chat")`，不包含单独上传的文件。
