# PaDesk 网页端 0.2.4

PaDesk 把聊天、传文件和远程桌面放在同一个设备会话里。手机和电脑都可以用浏览器打开，也可以把它添加到主屏幕作为网页 App（PWA）使用。

**需要已部署的网页和一个兼容 PaCore API 1.4 的服务。** 这里仅提供客户端。网页通过当前站点的 `/v1/` 访问服务，没有预设服务器、公共账号或通用邀请码。拿到静态文件包后，请先按本文部署，直接双击 `index.html` 无法登录。

## 在 iPhone 上使用

1. 在 Safari 打开部署方提供的 HTTPS 网址，核对域名。点「分享 → 添加到主屏幕」。如果看到「作为网页 App 打开」，请开启后再添加。
2. 从主屏幕上的 PaDesk 图标启动，填写用户名、密码和本机名称。新成员可选择「使用邀请码注册」。成员邀请码由服务管理员提供，好友码仅用于添加好友。
3. 加入已有账号时，在已受信设备上核对新设备名称和完整指纹，再点「批准设备」。保持持有云盘密钥的旧设备在线，直到新设备能打开云盘文件。首次使用建议先互发一条消息和一个小文件，下载后检查内容。

网页 App 不需要安装 IPA 或定期续签。Safari 标签页和主屏幕 App 可能各自生成设备身份。如果再次看到批准请求，请核对当前实例的指纹。无痕窗口不适合长期使用。清除站点数据可能导致本机密钥、历史消息和未完成的任务丢失，尤其要保留仅有的持钥设备。

## 日常操作

- **会话** 选择设备即可聊天。先载入最近一页，向上滚动再读取更早的消息。搜索范围取决于本机已解密的内容。发送失败时可在原消息上重试或丢弃。
- **传输** 看到「已归档」后发送设备可以离线。切到后台、锁屏或存储不足都可能中断传输。返回后在「传输记录」中继续，必要时重新选择原件。接收端下载并校验后，再把文件保存到系统文件夹。
- **私人云盘** 独立上传的原件与聊天附件分开管理。一键清理默认包含所有聊天归档，包括尚未载入的项目，保留独立上传的文件。也可勾选指定文件。永久删除前核对范围、数量和容量。所有者可在账号页的「成员容量」调整配额。
- **远程桌面** 在支持该功能的本人 Windows 设备会话中选「仅查看」或「请求操作」，等待主机同意。加好友不会授予远控权限。网页端不提供 SSH 终端。

好友设备直传需要双方逐台授权。建立连接时可能向对方暴露公网和局域网地址。直传中断后，客户端可以从已授权的归档补齐缺块。公网归档使用 WebRTC，连接失败会保留进度供重试，文件分块不会改走公网 HTTP。建立公网连接时会使用 Cloudflare 的 STUN 服务发现网络地址。

## 构建

在仓库的 `web/` 目录使用 Node.js 24 和 npm。以下命令以 PowerShell 为例。

```powershell
npm ci
npm run test:policy
npm run build:public
```

| 命令 | 产物目录（相对 `web/`） | 文件分块策略 |
| --- | --- | --- |
| `npm run build:public` | `../build/web-public/dist/` | 公开发布，忽略私有局域网设置 |
| `npm run build` | `dist/` | 同公开版，覆盖此目录内的旧产物 |
| `npm run build:lan` | `../build/web-lan/dist/` | 仅对显式指定的受信局域网来源额外允许同源 HTTPS 分块 |

所有构建都允许在 `localhost` 或 `127.0.0.1` 做本机环回测试。公网域名只承载网页、控制请求、加密消息和信令。公开发布时只取公开版产物。保留 `THIRD-PARTY-NOTICES.txt`，分发时附带 [GPL-3.0-only 许可证](../LICENSE) 和对应版本的源码。

### 可选的私有局域网构建

在本机受 Git 忽略的 `web/.env` 里设置 `PADESK_LAN_ORIGINS`，或在执行 `npm run build:lan` 前设置同名环境变量。只填自己信任的网页来源，格式为 `https://<内网 IPv4>:<端口>`，多个值用英文逗号分隔。每个来源都必须显式写端口，包括 443。仅接受 RFC 1918 私有地址，不接受域名、通配符、路径、凭据或明文 HTTP。

访问时协议、地址和端口必须与清单匹配，且浏览器必须信任该地址的 HTTPS 证书。未匹配的来源继续使用公开版的传输策略。私有构建会包含清单中的地址，请勿公开分发。

## 部署与更新

1. 为网页准备独立的 HTTPS 站点，将所选 `dist/` **内的文件**部署到网址根目录 `/`，保留 `assets/` 和各文件名。网页清单、图标和 Service Worker 使用根路径，不能直接挂到子目录。
2. 把同一站点的 `/v1/` 原样反向代理给兼容的 PaCore 服务。保留路径、查询参数、请求方法、`Authorization` 和 `Origin`，并让服务端允许该网页来源。关闭 API 缓存和登录重定向，给事件长轮询留足响应时间。若使用 Cloudflare，避免将 API 加入整站缓存。只部署静态文件可显示登录页，无法完成账号和设备操作。
3. 让 `manifest.webmanifest` 返回 `application/manifest+json`，让 JavaScript 文件使用正确的脚本类型。首页和 `sw.js` 每次访问都应重新验证，带内容哈希的资源可长期缓存。建议同时发布整套文件。若必须逐个替换，先上传新资源，再替换首页，最后替换 `sw.js`，并暂时保留上一版哈希资源。
4. 更新后先完成当前传输，关闭该站点的所有旧窗口和主屏幕 App，再重新打开。Service Worker 只缓存版本化静态资源。账号、消息和文件仍需服务端，设备密钥和本地任务另存于浏览器站点存储中。

## 验证

`npm run test:policy` 在内存中检查公开、默认、私有和 WebRTC 实验构建，不需要服务端。浏览器用例还需要独立的测试版 PaCore 可执行文件、已安装的 Chrome 和 Playwright WebKit。测试版服务端需另行准备。下面的测试在本机环回创建临时账号和数据目录。

```powershell
npx playwright install webkit
$env:PACORE_TEST_BIN = Read-Host '测试版 PaCore 可执行文件的绝对路径'
$env:PADESK_TEST_PUBLIC = '1'
$env:PADESK_TEST_BROWSER = 'chrome'
node tests/iphone-install.mjs
$env:PADESK_TEST_BROWSER = 'webkit'
node tests/iphone-install.mjs
Remove-Item Env:PADESK_TEST_BROWSER
npm run test:ui
npm run test:webkit
```

- `PADESK_TEST_PUBLIC=1` 让用例读取 `build:public` 的产物。未设置时默认读取 `web/dist/`。测试前请清空 `PADESK_QA_MODE`，避免混入其他实验环境。
- 安装用例检查图标、清单、六种横竖屏尺寸、设备指纹与批准、重新打开后的登录和收发消息，以及独立浏览器上下文的身份隔离。Playwright 无法替代真实 iPhone 上的添加到主屏幕、锁屏恢复和移动网络测试。
- `test:ui` 包含聊天、云盘、布局、合成语音、设备直传和公网直连失败重试。Windows WebKit 测试环境缺少 WebRTC。若有桌面视频辅助程序和 Qt 运行库，可设置 `PADESK_VIDEO_HELPER` 与 `PADESK_VIDEO_QT` 后执行 `npm run test:all` 额外验证视频。

仅在已授权的部署上执行下面的只读核对。脚本会访问指定站点的登录页和静态文件，核对 Service Worker 及逐文件哈希，不会登录或注册。省略 `--public` 则与 `web/dist/` 比较。

```powershell
$site = Read-Host '已部署站点的 HTTPS 源，不含路径'
node tests/published.mjs --origin $site --public
```
