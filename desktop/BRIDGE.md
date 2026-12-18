# PaDesk 桌面接口

QML 根为 `qrc:/qml/Main.qml`，上下文对象名为 `desk`。资源将递归打包 `qml/` 与 `assets/`，包含 Qt SVG 支持。界面从属性读取状态，网络请求均异步，数据变化时属性自动更新。所有列表用 `QVariantList` 包含 `QVariantMap`，QML 通过 `modelData` 取值。所有 id 为字符串，时间为本地时间格式化字符串。文本和文件名均为不可信纯文本，请显式使用 Text.PlainText。拖放请传递本地 URL 数组。

## 登录与设备

- `serverUrl`、`loginName`、`deviceName`、`displayName`、`deviceId`、`accountId`、`downloadDir` 是字符串，前三个供首次登录的默认值。密码不会通过属性返回。
- `authenticated` 为会话已获得访问许可，`pendingApproval` 为当前设备在等待批准，`busy` 为登录/账户操作中，`online` 为核心最近可达。状态栏分别读取 `statusText`、`errorText`。清空错误调用 `clearError()`。网络失败保留本地记录。
- `login(serverUrl, loginName, password, deviceName)`，`logout()`，`refresh()`。
- 仅在 `loginOptionsAvailable` 时显示三个登录选项。读取 `rememberMe`、`autoLogin`、`startOnBoot`，通过 `setRememberMe(bool)`、`setAutoLogin(bool)`、`setStartOnBoot(bool)` 更新。选用自动登录同时开启记住，取消记住会清除授权。自启独立生效，开启需先成功登录。
- 服务器或账号改变时调用 `loginTargetChanged(server, account)`。仅当 `hasSavedLogin(server, account)` 返回真时允许留空密码恢复。恢复期间显示 `restoringLogin`，允许 `cancelLogin()`。不向 QML 暴露保存在本机的密钥或会话。
- `devices` 中每个对象有 `id, name, owner, platform, mine, online, pending, lastSeen, lastMessage, lastTime, unread, pinned, fingerprint`。布尔值为 mine/online/pending/pinned，unread 为整数。当前设备由 deviceId/deviceName 表示，不列入会话列表。待批准的设备单列在 `pendingDevices`，不进 devices。
- `selectDevice(id)` 切换会话，`selectedDeviceId` 与 `selectedDevice` 同步更新，未选中为 "" 与 {}。`pinDevice(id, bool)` 按目标设备置顶，支持账号好友的核心会将置顶同步至同账号其他设备。
- `approveDevice(id)`、`revokeDevice(id)`。邀请通过 `createInvite()` 获取 `inviteCode`，`acceptInvite(code)` 接受。仅用户明确发起时展示邀请码，禁止自动复制。具体账号注册及邀请权限随服务端契约更新。

## 账号安全及存储

- `canRecover` 表示支持安全登录。`changePassword(current,next)` 在服务确认后更新本机密钥保护。其他设备提示 `localLocked` 时用 `loginAfterChange(server,account,current,name,old)` 解锁。`logoutDevice(id)` 保留授权，`revokeDevice(id)` 移除授权。
- 等待批准时 `requestRecovery(code)` 提交恢复申请，普通账号传空串。`refreshRecovery()` 更新 `recoveryState` 或管理员的 `recoveries`。核对指纹后用 `decideRecovery(id,approve)` 处理。`createRecoveryCode()` 发出的 `emergencyCode` 只允许一次性显示。
- `historySync` 表示核心支持历史同步。`refreshStorage()` 刷新 `storage`，`historyBytes` 是当前账号已计费的聊天密文字节数。`loadStored(cloud,older,peer)` 分页填充 `storedMessages`。`previewStorage(action,ids,bytes,reset)` 支持 `quota`、`local`、`cleanup` 三类操作，`storageConfirmation` 提供实际影响范围。确认须调用 `confirmStorage()`，取消调用 `cancelStorage()`。`exportBackup(path)` 和 `importBackup(path)` 的空路径会打开文件对话框。

## 聊天与传输

- `messages` 为当前会话记录，按旧到新排列。每个对象有 `id, mine, type, text, time, state, fileName, size, sizeText, progress, localPath, transferId, replyTo, replyText`。mine 为布尔，type 取 text/file/folder，size 为字节数，progress 为 0..1 的小数，localPath 为空则不可打开。state 取 sending/sent/received/failed/uploading/hosted/downloading/paused/saved/canceled。文件托管与本地保存分别显示，不能显示未经确认的已读或已送达。纯文字的 text 为消息内容。
- `sendText(text)`、`reply(messageId,text)`、`forward(messageId,deviceId)`（文本，或有本地完整副本的文件）、`deleteLocal(messageId)` 仅删除本机记录。仅发送方可撤回消息，收件人此前保存的文件不受影响。搜索用 `searchMessages(query)`，清空字符串恢复当前会话全部近期记录。
- `chooseFiles()`、`chooseImages()`、`chooseFolder()` 只向当前会话待发区添加条目。`attachmentDrafts` 提供 `id, fileName, type, size, sizeText, thumbnailUrl`，可用 `removeAttachment(id)` 移除。`stagingAttachments` 为真时等待暂存完成。`submitDraft(peer,text,reply)` 只在用户确认后调用。`saveDraft(peer,text,reply)` 与 `localDraft(peer)` 分别更新、恢复本机文字和引用。
- `chooseDownloadDir()` 选择下载目录，接收方点 `download(messageId)` 后开始下载。`transfers` 为跨会话传输列表。每个对象有 `id, messageId, deviceId, deviceName, direction, fileName, size, sizeText, done, doneText, progress, state, speedText, localPath, error, time, smallFallback, directBytes`。direction 取 upload/download。done 为已完成字节数，progress 与 state 同消息定义。`smallFallback` 标记本次小文件备用通道，`directBytes` 为来自发送方的直连字节数。
- `pauseTransfer(transferId)`、`resumeTransfer(transferId)`、`cancelTransfer(transferId)`，打开及定位用 `openFile(messageId)`、`revealFile(messageId)`，仅限已保存的本地文件。
- `transferOffers` 表示支持单文件邀请。消息的 `offerStage` 是服务器阶段，`canAccept` 标识原目标设备。只有用户主动点击才可调用 `download(messageId)`，支持 `declineAttachment(messageId)` 拒收待确认的邀请。归档后其他有权限的设备也可点击下载。
- 传输任务中 `offer` 标识邀请，`offerKnown` 标识本次登录已核对核心状态，`canCloud`、`peerOnline` 和 `direct` 分别表示容量允许归档、对方在线和本次直连已获同意。`delivered` 表示收件方已校验。发送端状态增加 `waiting`、`direct`、`declined`、`delivered`，接收端增加 `cloudWait`。等待同意时通过 `sendImmediately(transferId)` 转云。单次授权不改变好友设备偏好。
- 无对应服务协议/权限的功能不要显示为已实现。任何字段的新增和调整须同步本文件。

## v1 协议补充（优先于上面同名字段）

- `registerAccount(serverUrl, loginName, password, deviceName, code)` 首位用户凭初始化码注册，此后通过所有者发放的一次性成员码注册。用户名 3..32 位英文、数字、点、横线、下划线。密码至少 12 字符。`owner` 为当前身份是否有发放成员码的权限。公开版首次登录时手动填写 PaCore HTTPS 地址。预设入口和本机初始化只适用于按需配置的构建。待批准页展示 `fingerprint`（本设备公钥指纹）。
- `createInvite()` 发放一次性好友码。`accountFriends` 为真时，双方账号已批准的设备可互发消息和文件，新批准的设备自动加入。旧核心仅配对两台设备。`createMemberInvite()` 发放一次性注册邀请码，限 owner。`inviteCode`、`inviteKind`（contact/member）、`inviteExpires` 为结果，`clearInvite()` 清空显示。设备改名 `renameDevice(id, name)` 仅限自己。
- 好友设备的 `accountFriend`、`friendLast` 分别表示账号级关系和核心记录的上次目标。`friendDestination(ownerId, candidates)` 仅从当前有效的候选设备中选择。优先本机待确认的手动选择，其次使用核心记录、按服务与本人账号和本机设备隔离的旧加密记录、最近会话及在线状态。保存失败时暂用本机选择，下次成功拉取新清单后恢复核心记录优先。每位好友只串行写入上次选择，连续点击合并。另一端切换时更新记忆，保留当前会话和草稿。转发与云盘发送单独选择目标。
- `quotaBytes`、`usedBytes`、`quotaText`、`usedText` 为核心存储用量和配额。
- `retract(messageId)` 仅自己发出的消息，停止对方后续下载，不能删除已下载的本地副本。消息布尔字段 `read`、`retracted`。已撤回时 state 为 retracted，text 为提示语。设备列表 `pinned` 与服务器同步。
- `copyText(text)`、`chooseImages()`，消息与传输的 `thumbnailUrl` 为已审核的本地位图缩略图地址或 ""。图片 type=image，视频 video，语音 voice，默认按普通附件处理。设备与待批准项均有 `fingerprint`。聊天中未下载的接收附件 state 为 received，上传完成且对端尚未下载的发送附件 state 为 hosted。可使用 `retryMessage(messageId)` 重试发送失败的文本。
- 入口会设置应用名和组织名。Qt 资源包含 *.js 和所有 qmldir。

## v1.1 增量接口

- 设备附加 `ownerId`、`alias`。按 ownerId 分组，显示 alias 或原始 owner。通过 `renameContact(ownerId, alias)` 修改私有备注，空字符串清除。通过 `removeFriend(ownerId)` 删除双方账号间的所有配对。`removeContact(id)` 单独解绑一台好友设备。账号级好友解绑后，该设备与本账号所有设备断开。用新好友码重新配对，只恢复本次主动配对的设备，其他明确移除的设备保持断开。旧版好友文件直连需逐台授权，远控仅限同账号已批准的设备。
- `messages` 仅含当前会话已加载页。搜索仅筛选这些行。通过 `hasMoreMessages`、`loadingOlderMessages`、`loadOlderMessages()` 上滑取更早记录。QML 记录首个可见条目的 id 与偏移用于翻页定位。通过 `markVisibleMessages(ids)` 更新真实可见消息集合。发文字的 `sendText` 和 `reply` 仅在已经入队时返回 true。
- `refreshDrive()` 打开或刷新私人云盘，`closeDrive()` 释放当前列表，`loadOlderLibrary()` 使用服务端游标。监听 `loadingLibrary`、`hasMoreLibrary`、`driveReady`、`driveStatus`。单页最多 40 项，清单最多并发获取 4 项。
- `library` 的每一项含 `id, messageId, scope, deviceId, deviceName, owner, mine, type, state, fileName, size, sizeText, localPath, time, progress, canDelete, canDownload`。scope 取 drive 或 chat。state 取 uploading 或 committed。上传使用 `uploadLibraryFiles()`、`uploadLibraryFolder()`、`uploadLibraryUrls(urls)`。下载使用 `downloadLibrary(id)`。仅在有本机副本时允许 `sendLibraryTo(ids, deviceId)`，会创建新的加密上传。
- 用量附加 `reservedBytes, reservedText, availableBytes, quotaWarning, quotaExceeded`。额满信号为 `quotaAlert(message)`。点击清理时默认 `previewCleanup("chat")`，可选 scope 为 chat、drive、uploads、all。单项或多选使用 `deleteHostedBatch(ids)`。等待 `cleanupReady(count, bytesText, scope)` 后显示完整影响，明确确认后 `confirmCleanup()`，取消则 `cancelCleanup()`。请求进行中及预览期间 `cleanupBusy` 为真。
- 拖放使用 `stageFilesTo(urls, deviceId)`，防止会话变更后误投递。按 Ctrl+V 先调用 `pasteAttachments()`，返回 false 时由编辑器处理普通文字。录音用 `startRecording()` 及 `stopRecording(send)`。SSH 仅在 `owner && sshAvailable` 时提供 `openCoreSsh(user)` 或 `openSsh(host, user, port)`。前者只连接预设 PaCore，并在退出时断开。
- 远程协助由 `desk.remote` 暴露，详见 [远控接口契约](../docs/remote.md)。

## 0.2.0 远控画面

- `desk.remote.videoActive` 表示当前正在跑协商后的视频通道，切换 JPEG 后自动变为 false。`frameWidth`、`frameHeight` 以有效画面为准。`fps` 与 `bitrateKbps` 为最近统计周期内的实际帧率和编码负载，`droppedFrames` 为本端累计丢帧，`hardwareVideo` 反映发送端编码器状态。
- 每个可见的原生查看窗口在进入视频状态后调用 `bindVideoSink(videoOutput.videoSink, true)`，隐藏、销毁或降级时解除绑定。可见区域按 `VideoOutput.contentRect` 扣除留黑区，JPEG 显示使用 `frameUrl` 及图片实际绘制区域。只对画面内部坐标进行 0 到 1 归一化。
- `setQuality(maxWidth, fps, quality)` 设置观看上限，H.264 与 JPEG 分别处理能力约束。窗口失焦、退出画面、降级及 Esc 先撤销焦点，已按下的按键和鼠标按钮要结束。被控端所有能力取自本机当次授权。
- 受邀成员的已批准设备可参与文件直连。远控仍只接受同账号设备的请求。云盘默认清理使用 `previewCleanup("chat")`，不包含单独上传的文件。
