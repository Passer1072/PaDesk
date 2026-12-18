# PaDesk · 连接 PaCore 的 SSH 终端

## 在 Windows 上使用

公开版没有绑定服务器身份，PaCore 专用通道默认停用。下文适用于编译时配置了受信服务器和主机公钥的专用构建。

1. 在 Windows 10 或 11 中安装系统 OpenSSH 客户端和 Windows Terminal。从 PaDesk 预设的有线、家庭 Wi-Fi 或公网入口，用所有者账号登录。新 Windows 设备须先在已受信设备批准。
2. 点头像，选择「SSH 终端」和「PaCore」。填写 **Ubuntu 用户名**，再按「连接 PaCore」。不需要填写 Ubuntu 地址或公网端口。
3. 在打开的 Windows Terminal 中完成正常的 SSH 身份验证。PaDesk 不接收 Ubuntu 密码。首选个人 SSH 密钥。关闭终端或退出 PaDesk 会断开连接。
4. 出现指纹变动或主机验证错误时，停止连接。通过主机控制台核对 Ed25519 主机公钥，确认是否发生过主机重装或密钥轮换。重新分发经核实的绑定配置，保持严格校验。

「自定义主机」由本机 Windows OpenSSH 直接连接指定地址。该入口沿用系统 SSH 配置和已知主机列表。第一次连接要独立确认主机指纹。PaCore 不替它建立网络路由。

## 信任边界

- 专用入口只对已登录、已激活的 Windows 所有者设备生效。网页端、普通成员、待审批设备均不可申请。平台名称来自设备注册，真正的控制点是账号角色、登录会话、设备审批和对应私钥。
- PaDesk 获取一次性票据，解开仅本设备能读的密封信封，发起具备子协议 `padesk.ssh.v1` 的 WSS 连接。票据在请求头传递，禁止放在 URL 里。每次申请仅有效 25 秒。同一台设备的新申请替换旧票据。全服同时最多 2 个活跃通道。
- Windows 仅在回环口短暂等待经进程路径核验的系统 OpenSSH 客户端。该检查不能防御已取得本机高权限的恶意程序。客户端使用专用临时 known_hosts 和固定的 Ed25519 主机公钥，拒绝自动更换主机密钥，关闭代理转发、端口转发和本地命令。
- PaCore 在 Ubuntu 的 Docker 中使用主机网络，目标固定为 `127.0.0.1:22`。不接受目标地址、命令或密码字段。SSH 加密发生在系统 OpenSSH 和 Ubuntu sshd 之间。公网 WSS 的外层 TLS 由 Cloudflare 终止，连接时间、地址和流量特征仍可能被观察。
- 会话每 2 秒复核登录和设备权限。无流量 180 秒会断开，OpenSSH 每 30 秒发送保活。单次最长 2 小时。授权撤销、系统休眠或 Cloudflare WebSocket 重连后须手动重开，避免命令意外重放。
- 服务端项目默认关闭此可选功能。启用时只在 PaCore 的本地环境文件设置 `PACORE_OWNER_SSH=1` 并重建 API 容器。无须设置路由器端口转发，不需要给网页或好友开放 SSH。不要把 SSH 凭据写入 Compose、日志或客户端配置。
- 独立握手实验已覆盖一次性授权、拒绝无关本机进程、Windows 参数解析、通过 WSS 协商 SSH 主机密钥，以及退出后中断。实验没有代用户在新通道输入 Ubuntu 密码或执行命令。

参考 [OpenSSH 客户端配置说明](https://man.openbsd.org/ssh_config.5) 和 [Cloudflare WebSockets 文档](https://developers.cloudflare.com/network/websockets/)。
