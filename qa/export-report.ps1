#requires -Version 7.0
# Exports the complete five-scale run. Reject incomplete, failed or stale evidence.
[CmdletBinding()]
param(
    [switch]$ValidateOnly,
    [switch]$BeforeFileInvitations,
    [switch]$BeforePhotoAttachments,
    [string]$OfferBuildDirectory,
    [string]$BuildDirectory = (Join-Path $PSScriptRoot '..\build\qa-029\full')
)
$ErrorActionPreference = 'Stop'
$dir = [IO.Path]::GetFullPath($BuildDirectory)
$suite = Get-Item -LiteralPath (Join-Path $dir 'Release\padesk_ui_qa.exe')
$scales = [ordered]@{ '1' = '1.00'; '1.25' = '1.25'; '1.5' = '1.50'; '1.75' = '1.75'; '2' = '2.00' }
$cases = [ordered]@{
    'login' = '登录校验、记住我、自动登录与开机自启'
    'session' = '双端授权、收发与回复'
    'responsive' = '4 种布局、4 套配色、20 种窗口'
    'physicalScreens' = '1080p、2K、4K 与六种窄屏和横屏尺寸'
    'attachmentQueue' = '文字、图片与文件粘贴，暂存、移除、重登和发送'
    'cloudAndLocal' = '已读状态、预留容量、云端清理与本机草稿'
    'deviceSafety' = '账号安全、下线、删除授权与重新申请'
    'offlineFolder' = '离线文件夹、续传、哈希与清理'
    'namesAndPrivacy' = '同名设备、好友会话同步、已读回执与解绑'
    'inlineFriends' = '好友身份、汇总未读、原地展开、触摸与解绑回退'
    'accountFriendSync' = '好友同步、离线选择、审批与单机直连授权'
    'retractedReply' = '撤回、引用与草稿保护'
    'localFeedback' = '搜索开关连续 100 次本地响应'
    'driveViewport' = '云盘布局、拖放、滚动与勾选'
    'driveReserve' = '未完成上传、预留与满额'
    'drivePages' = '分页、跨尺寸定位和清理范围'
    'historyPages' = '聊天按需加载与搜索更早消息'
    'narrowPanels' = '窄窗背景、设备选择、传输卡与会话文件'
    'ownerSshModes' = '所有者 SSH 模式、端口与表单重置'
    'noticeTransitions' = '弹层切换时清除临时反馈并保留错误'
    'memberQuotas' = '成员权限、精确配额、零额度与恢复默认'
    'memberQuotaUsage' = '已用与预留、临界容量与断点续传'
    'memberQuotaConflict' = '两端修改同一配额、冲突保护与重试'
}
if (!$BeforeFileInvitations) {
    $cases['fileInvitations'] = '接收、拒绝、取消、立即发送和超额直连'
}
$photos = !$BeforeFileInvitations -and !$BeforePhotoAttachments
if ($photos) { $cases['photoAttachments'] = '图片缩略图、单击接收和放大、菜单、缩放关闭与原图校验' }
$offerNote = ''
$offerTimes = @{}
if ($OfferBuildDirectory) {
    if ($BeforeFileInvitations) { throw 'Supplemental offer evidence cannot be used with the previous suite.' }
    $supplement = [IO.Path]::GetFullPath($OfferBuildDirectory)
    $extraSuite = Get-Item -LiteralPath (Join-Path $supplement 'Release\padesk_ui_qa.exe')
    $extraHash = (Get-FileHash -LiteralPath $extraSuite.FullName -Algorithm SHA256).Hash
    $mainCore = (Get-FileHash -LiteralPath (Join-Path $dir 'qa-pacore.exe') -Algorithm SHA256).Hash
    $extraCore = (Get-FileHash -LiteralPath (Join-Path $supplement 'qa-pacore.exe') -Algorithm SHA256).Hash
    if ($extraCore -ne $mainCore) { throw 'Offer recheck used another test server binary' }
    $offerNote = "<p>另在五档缩放下复测邀请。拒收和仅直连的三张截图取自复测，等待会话完成滚动并核对目标卡片文件名和状态都完整可见。复测不重复计入总数。</p><small style='overflow-wrap:anywhere'>邀请复测程序 · SHA-256 · $extraHash</small>"
}
$results = [ordered]@{}
$timerWarnings = 0
foreach ($scale in $scales.Keys) {
    $file = Get-Item -LiteralPath (Join-Path $dir "ui-$scale.txt")
    $text = [IO.File]::ReadAllText($file.FullName)
    $timerWarnings += [regex]::Matches($text,'QWARN\s+.*QUnifiedTimer::stopAnimationDriver: driver is not running').Count
    if ($file.LastWriteTimeUtc -lt $suite.LastWriteTimeUtc -or
        $text -notmatch 'Totals: (\d+) passed, 0 failed, 0 skipped, 0 blacklisted, (\d+)ms' -or
        [int]$Matches[1] -ne $cases.Count + 2) { throw "Incomplete test run at scale $scale" }
    $elapsed = [int]$Matches[2]
    if (!$BeforeFileInvitations) {
        $extraText = ''
        if ($OfferBuildDirectory) {
            $extraFile = Get-Item -LiteralPath (Join-Path $supplement "ui-$scale.txt")
            $extraText = [IO.File]::ReadAllText($extraFile.FullName)
            if ($extraFile.LastWriteTimeUtc -lt $extraSuite.LastWriteTimeUtc -or
                !$extraText.Contains('PASS   : Interaction::fileInvitations()') -or
                $extraText -notmatch 'Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, (\d+)ms') {
                throw "Missing complete offer recheck at scale $scale"
            }
            $offerTimes[$scale] = @{
                start = $extraFile.LastWriteTimeUtc.AddMilliseconds(-[int]$Matches[1])
                end = $extraFile.LastWriteTimeUtc
            }
        }
        foreach ($path in 'direct" payload 48017 verified direct 48017','immediate" payload 48017 verified direct 0',
                          'quota" payload 2500001 verified direct 2500001') {
            if (!$text.Contains('offer "'+$path)) { throw "Missing verified offer route $path for $scale" }
            if ($OfferBuildDirectory -and !$extraText.Contains('offer "'+$path)) { throw "Missing route $path in recheck" }
        }
    }
    foreach ($case in $cases.Keys) {
        if (!$text.Contains("PASS   : Interaction::$case()")) { throw "Missing $case at scale $scale" }
    }
    if ($text -notmatch 'n=100, P50 ([\d.]+) ms, P95 ([\d.]+) ms, max ([\d.]+) ms') {
        throw "Missing timings at scale $scale"
    }
    $results[$scale] = @{
        start = $file.LastWriteTimeUtc.AddMilliseconds(-$elapsed)
        end = $file.LastWriteTimeUtc
        time = [math]::Round($elapsed/1000,2)
        median = $Matches[1]; p95 = $Matches[2]; max = $Matches[3]
    }
}
function Get-CaptureFile([string]$Scale,[string]$Name) {
    $base = $dir
    $run = $results[$Scale]
    if ($OfferBuildDirectory -and $Name -in 'offer-refused','offer-quota-waiting','offer-quota-delivered') {
        $base = $supplement
        $run = $offerTimes[$Scale]
    }
    $file = Get-Item -LiteralPath (Join-Path $base "Release\evidence-$($scales[$Scale])\$Name.png")
    if ($file.LastWriteTimeUtc -lt $run.start.AddSeconds(-2) -or
        $file.LastWriteTimeUtc -gt $run.end.AddSeconds(2)) { throw "Stale capture $Name at scale $Scale" }
    return $file
}
# PNG IHDR dimensions prove the requested screen scale reached the renderer.
foreach ($scale in $scales.Keys) {
    if (!$BeforeFileInvitations) {
        foreach ($card in 'offer-refused','offer-quota-waiting','offer-quota-delivered') {
            $null = Get-CaptureFile $scale $card
        }
    }
    foreach ($height in 294,480) {
        $panels = @('drive-normal','narrow-quotas','login-options','draft')
        if ($photos) { $panels += @('photo-before','photo-open') }
        if (!$BeforeFileInvitations) { $panels += @('offer-receiving','offer-sending','offer-transfer') }
        foreach ($panel in $panels) {
            $file = Get-CaptureFile $scale "$panel-360x$height"
            $bytes = [IO.File]::ReadAllBytes($file.FullName)
            $widthPx = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($bytes,16))
            $heightPx = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($bytes,20))
            if ($widthPx -ne 360 * [double]$scale -or [math]::Abs($heightPx - $height * [double]$scale) -gt .5) {
                throw "Unexpected frame size $widthPx x $heightPx for $($file.Name) at scale $scale"
            }
        }
    }
    foreach ($target in '1920x1080','2560x1440','3840x2160') {
        $file = Get-CaptureFile $scale "monitor-$target"
        $bytes = [IO.File]::ReadAllBytes($file.FullName)
        $widthPx = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($bytes,16))
        $heightPx = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($bytes,20))
        $w,$h = $target.Split('x')
        if ([math]::Abs($widthPx - [int]$w) -gt 1 -or [math]::Abs($heightPx - [int]$h) -gt 1) {
            throw "Wrong physical frame $widthPx x $heightPx for $target at scale $scale"
        }
    }
}
function Get-EvidenceCard([string]$Scale,[string]$Name,[string]$Caption) {
    $file = Get-CaptureFile $Scale $Name
    $data = [Convert]::ToBase64String([IO.File]::ReadAllBytes($file.FullName))
    "<figure><img alt='$Caption' src='data:image/png;base64,$data'><figcaption>$Caption<span>屏幕缩放 $([double]$Scale * 100)%</span></figcaption></figure>"
}
$signin = @(
    Get-EvidenceCard 1 'login' '三个选项默认关闭'
    Get-EvidenceCard 1.25 'login-options-360x480' '键盘开启自动登录，同时勾选记住我'
    Get-EvidenceCard 1.75 'login-options-360x294' '模拟触摸独立勾选开机自启'
    Get-EvidenceCard 2 'login-registration' '注册页隐藏登录选项'
)
$mobile = @(
    Get-EvidenceCard 1 'draft-360x294' '360 × 294，单项待发和文字'
    Get-EvidenceCard 1.25 'draft-360x480' '360 × 480，移除与发送入口'
    Get-EvidenceCard 1.5 'draft-844x390' '844 × 390，横屏'
    Get-EvidenceCard 1.25 'draft-375x667' '375 × 667，单列设备会话'
    Get-EvidenceCard 1.75 'draft-390x844' '390 × 844，保留输入与附件'
    Get-EvidenceCard 2 'draft-430x932' '430 × 932，长文件名保留后缀'
)
$desktop = @(
    Get-EvidenceCard 1 'monitor-1920x1080' '1080p · 1920 × 1080'
    Get-EvidenceCard 1.25 'monitor-2560x1440' '2K · 2560 × 1440'
    Get-EvidenceCard 1.75 'monitor-3840x2160' '4K · 3840 × 2160'
)
$drafts = @(
    Get-EvidenceCard 1 'draft-mixed' '粘贴图片与文件，重复拖入后仍为三项'
    Get-EvidenceCard 1 'draft-end' '缩小窗口后滚动至末项'
    Get-EvidenceCard 1.25 'draft-start' '移除末项，返回首项预览'
    Get-EvidenceCard 1.5 'drop-identity' '核对同名设备的账号与编号后缀'
    Get-EvidenceCard 1 'draft-restored' '重新登录后恢复未提交的附件和文字'
    Get-EvidenceCard 1 'draft-received' '点发送后，对方只收到保留的两项和文字'
)
$photoCards = @()
$photoSection = ''
if ($photos) {
    $photoCards = @(
        Get-EvidenceCard 1.25 'photo-before-360x294' '最小窗口，保留图片和接收按钮'
        Get-EvidenceCard 1.5 'photo-before-360x480' '仅显示缩略图，尚未接收原图'
        Get-EvidenceCard 1 'photo-before-menu' '右键或长按打开文件操作'
        Get-EvidenceCard 1.75 'photo-open-360x294' '小窗放大查看，关闭按钮始终可见'
        Get-EvidenceCard 1 'photo-open-1280x720' '校验本机图片后查看大图'
        Get-EvidenceCard 1.25 'photo-local-only' '清理云端副本并重新登录后，本机缩略图仍在'
        Get-EvidenceCard 1.75 'photo-local-after-cleanup' '删除云端副本后仍可放大本机原图'
        Get-EvidenceCard 2 'photo-rejected' '本机副本被改动，拒绝显示'
    )
    $photoSection = @"
<h2>图片预览</h2>
<p>仅在明确点击时接收原图。收取后再次点击查看，长按和右键打开菜单。检查放大、适应窗口、关闭按钮与 Esc。删除云端副本并重新登录后，本机图片仍可放大。篡改文件后，程序拒绝显示。</p>
<div class="gallery">$($photoCards -join [Environment]::NewLine)</div>
"@
}
$invitations = @()
$offerSection = ''
if (!$BeforeFileInvitations) {
    $invitations = @(
        Get-EvidenceCard 1 'offer-sending-360x294' '等待接收时可立即发送'
        Get-EvidenceCard 1.5 'offer-receiving-360x294' '原设备点接收或拒绝'
        Get-EvidenceCard 1.75 'offer-transfer-360x294' '最小窗口传输记录'
        Get-EvidenceCard 1.25 'offer-received-hosted' '收到后自动保留云端副本'
        Get-EvidenceCard 1.5 'offer-cloud-unopened' '已归档，仍须手动接收'
        Get-EvidenceCard 1.25 'offer-refused' '拒收后无下载任务'
        Get-EvidenceCard 2 'offer-quota-waiting' '文件超额时仅允许直连'
        Get-EvidenceCard 1.5 'offer-quota-delivered' '仅直连成功，不占用文件配额'
        Get-EvidenceCard 1 'offer-projected-waiting' '另一台设备可看记录，不能代为接收'
        Get-EvidenceCard 1 'offer-projected-cloud' '归档后可自行下载，无自动传输'
        Get-EvidenceCard 1 'offer-offline-folder' '离线文件夹，登录后等待接收'
    )
    $offerSection = @"
<h2>文件邀请</h2>
<p>两个账号、三台隔离设备，未开启长期直连。双方在线时，读消息和同步记录都未触发下载。发送方可提前归档，接收方仍需点「接收」。另验证了拒绝、取消以及离线取件。</p>
<p>每档用回环 WebRTC 直传 48,017 字节并自动归档，再对同样大小的另一份文件点击立即发送，验证直连字节为零。最后直传超过文件配额的 2,500,001 字节。接收后核对文件 SHA-256、消息编号和已送达状态。</p>
<div class="gallery">$($invitations -join [Environment]::NewLine)</div>
$offerNote
"@
}
$history = @(
    Get-EvidenceCard 1 'status-sent' '已发送并同步云端，对方尚未查看'
    Get-EvidenceCard 1.25 'status-read' '接收窗口打开会话后标为已读'
    Get-EvidenceCard 1.5 'status-local' '清理云端后标为仅本机，保留草稿'
    Get-EvidenceCard 1 'drive-mixed-360x294' '云盘中的聊天记录用量和文件'
    Get-EvidenceCard 1.25 'narrow-storage-cloud' '本账号云端用量按类型列出'
    Get-EvidenceCard 1.5 'narrow-storage-limit-confirm' '预留容量精确到字节，提交前可取消'
    Get-EvidenceCard 1 'narrow-stored-cloud' '按当前会话与本机可读文字筛选'
    Get-EvidenceCard 1.25 'narrow-stored-cloud-confirm' '清理前确认范围、数量和字节'
    Get-EvidenceCard 1.75 'narrow-storage-backup' '切换本机存储后，备份入口不被提示遮挡'
    Get-EvidenceCard 1 'narrow-stored-local-confirm' '本机删除单独确认，本次取消'
    Get-EvidenceCard 1 'storage-local' '本机分类与加密备份入口'
)
$security = @(
    Get-EvidenceCard 1 'narrow-security' '密码输入与保护，关闭后清空'
    Get-EvidenceCard 1.25 'narrow-logout-device' '让设备下线，保留授权和本机草稿'
    Get-EvidenceCard 1.5 'narrow-revoke-device' '删除授权，重新登录需要再次批准'
    Get-EvidenceCard 2 'narrow-recovery-confirm' '新设备提交恢复申请前提示影响，本次取消'
)
$captures = @(
    Get-EvidenceCard 1 'drive-full-360x480' '360 × 480，满额状态显示四个完整文件行'
    Get-EvidenceCard 1 'drive-full-360x294' '360 × 294，满额状态保留一个完整文件行'
    Get-EvidenceCard 1 'drive-marked-360x294' '360 × 294，已选文件及操作栏'
    Get-EvidenceCard 1 'drive-normal-360x480' '360 × 480，65,536 字节显示 65.5 KB'
    Get-EvidenceCard 1.25 'drive-marked-360x294' '360 × 294，保留已选末行'
    Get-EvidenceCard 1.5 'drive-all-360x294' '勾选时禁用两处按范围清理入口'
    Get-EvidenceCard 1.75 'drive-multi-confirm-360x294' '仅删除所选 7 项，确认前核对字节'
    Get-EvidenceCard 1.5 'drive-full-360x294' '满额后上传入口禁用'
    Get-EvidenceCard 1.75 'drive-reserved-360x294' '未完成上传与预留量'
    Get-EvidenceCard 2 'drive-long-name-confirm-360x294' '长文件名与删除确认'
    Get-EvidenceCard 1.25 'drive-zoom-150' '540 × 441，应用内另设 150%'
    Get-EvidenceCard 1.5 'drive-filter-no-match-360x294' '当前页无结果，仍能翻页'
    Get-EvidenceCard 1 'drive-preview-all-pages' '按范围清理预览，包含 45 项'
    Get-EvidenceCard 1 'drive-preview-loaded-only' '只勾选已加载的 40 项'
    Get-EvidenceCard 2 'search-loaded-older' '搜索已加载到第 2 页的消息'
)
$resize = @(
    Get-EvidenceCard 1 'drive-scrolled-mid' '先在 360 × 480 滚动两格'
    Get-EvidenceCard 1 'drive-scrolled-360x650-update' '拉高至 360 × 650 后触发更新'
    Get-EvidenceCard 1 'drive-scrolled-360x294-update' '缩回 360 × 294 后再次更新'
    Get-EvidenceCard 1.25 'drive-scrolled-649x543-update' '649 × 543，紧凑高度'
    Get-EvidenceCard 1.25 'drive-scrolled-649x544-update' '增高 1 像素，改用标准行高'
    Get-EvidenceCard 1.25 'drive-scrolled-648x544-update' '减宽 1 像素，切换至窄版'
)
$more = @(
    Get-EvidenceCard 1 'inline-friends-narrow-0' '夜航 641 × 294，好友与两台设备原地展开'
    Get-EvidenceCard 1.75 'inline-friends-narrow-1' '书房 641 × 294，当前设备与未读数'
    Get-EvidenceCard 1.25 'inline-friends-2' '画册顶部设备栏保留好友会话'
    Get-EvidenceCard 2 'inline-friends-narrow-3' '随行 360 × 480，底部展开好友设备'
    Get-EvidenceCard 1 'friend-account-sync' '同账号另一台设备同步好友、备注、置顶和上次打开的设备'
    Get-EvidenceCard 1 'friend-shared-history' '在另一台已批准的设备打开同一好友会话'
    Get-EvidenceCard 1.5 'friend-account-unlink' '解绑前确认将断开本账号的全部设备，并保留其他好友设备'
    Get-EvidenceCard 1 'archive-confirm' '聊天中清理已归档的文件夹'
    Get-EvidenceCard 1 'friend-renamed' '为好友设置仅自己可见的备注'
)
$compact = @(
    Get-EvidenceCard 1.25 'narrow-chooser-360x294' '长名称设备与邀请按钮'
    Get-EvidenceCard 1.5 'narrow-transfer-row-5' '单格滚轮逐张查看传输记录'
    Get-EvidenceCard 1.75 'narrow-files-empty' '空会话文件与发送入口'
    Get-EvidenceCard 2 'narrow-files-match' '按长文件名中的编号查找'
    Get-EvidenceCard 1 'narrow-ssh-core' '所有者的 PaCore 模式'
    Get-EvidenceCard 1.25 'narrow-ssh-direct' '自定义主机与端口'
    Get-EvidenceCard 1 'narrow-just-pinned' '刚置顶后可直接点击邀请入口'
    Get-EvidenceCard 1.25 'narrow-notice-chooser' '打开选择器后，上次成功提示消失'
    Get-EvidenceCard 1.75 'notice-error-over-sheet' '模拟无效好友码，错误保留至手动关闭'
    Get-EvidenceCard 2 'narrow-notice-focus-restored' '关闭错误后，无需重新点击即可输入'
)
$quota = @(
    Get-EvidenceCard 1 'narrow-quotas-360x294' '成员容量与剩余可分'
    Get-EvidenceCard 1.25 'narrow-quota-confirm' '确认页保留 2,147,483,648 字节'
    Get-EvidenceCard 1.5 'narrow-quotas-usage' '已用与上传预留'
    Get-EvidenceCard 1.75 'narrow-quota-below-usage' '少 1 字节，禁止提交'
    Get-EvidenceCard 1.25 'narrow-quota-member-zero' '未分配容量时禁用上传'
    Get-EvidenceCard 2 'narrow-quota-conflict' '另一端已修改，保留输入'
)
$timings = foreach ($scale in $scales.Keys) {
    $r = $results[$scale]
    "<tr><th>$([double]$scale * 100)%</th><td>$($r.time) 秒</td><td>$($r.median) ms</td><td>$($r.p95) ms</td><td>$($r.max) ms</td></tr>"
}
$matrix = foreach ($case in $cases.Keys) {
    $cells = '<td class="ok">通过</td>' * $scales.Count
    "<tr><th>$($cases[$case])<small>$case</small></th>$cells</tr>"
}
$finished = ($results.Values | Sort-Object -Property { $_.end } | Select-Object -Last 1).end
$completed = $finished.ToLocalTime().ToString('yyyy-MM-dd HH:mm')
$parallel = 1
foreach ($run in $results.Values) {
    $instant = $run.start.AddSeconds(1)
    $running = @($results.Values | Where-Object { $_.start -le $instant -and $_.end -ge $instant })
    $parallel = [Math]::Max($parallel,$running.Count)
}
$method = if ($parallel -gt 1) { "本轮最多 $parallel 个缩放进程并行，耗时包含机器负载影响。" } else { '五档依次运行。' }
$warningNote = if ($timerWarnings) {
    "<p>主套件日志有 $timerWarnings 条 Qt 动画计时器警告，提示停止时驱动未运行。对应流程的控件和文件状态断言通过，未触发 QML 引擎警告。</p>"
} else { '' }
$total = $cases.Count * $scales.Count
$suiteHash = (Get-FileHash -LiteralPath $suite.FullName -Algorithm SHA256).Hash
$coreHash = (Get-FileHash -LiteralPath (Join-Path $dir 'qa-pacore.exe') -Algorithm SHA256).Hash
$buildLabel = 'PaDesk'
$project = Join-Path $dir 'app\PaDesk.vcxproj'
if ((Test-Path -LiteralPath $project -PathType Leaf) -and
    [IO.File]::ReadAllText($project) -match 'PADESK_VERSION="(\d+\.\d+\.\d+)"') {
    $buildLabel += " $($Matches[1])"
}
$scopeNote = if ($BeforeFileInvitations) {
    '<p><b>历史验收记录</b>　此版本的聊天文件先归档后发送。本次结果不包含后续新增的在线接收邀请、同意后直连和失败转云。</p>'
} else { '' }
$html = @"
<!DOCTYPE html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>$buildLabel · 桌面交互回归</title>
<style>
:root{color-scheme:light;--ink:#15253a;--soft:#58677d;--line:#d9e1ea;--accent:#126443}
*{box-sizing:border-box}body{margin:0;color:var(--ink);background:#f5f8fb;font:15px/1.6 'Microsoft YaHei UI',sans-serif}
main{max-width:1100px;margin:auto;padding:32px 22px 68px}header{padding:30px;background:#142237;color:#f9fcff;border-radius:20px}
b{color:#89dcbd;letter-spacing:.04em}h1{font-size:clamp(22px,4vw,32px);margin:10px 0 12px}header p{color:#caddf3;margin:6px 0}
h2{font-size:22px;margin:30px 0 8px}p{color:var(--soft);max-width:80ch}small{display:block;color:var(--soft);font-weight:400}
section{border:1px solid var(--line);border-radius:14px;overflow:auto;background:white}table{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}
th,td{text-align:center;padding:9px 10px;white-space:nowrap;border-bottom:1px solid var(--line)}thead th{background:#eaf1f8;font-size:13px}
th:first-child{text-align:left}tr:last-child>*{border:0}td.ok{color:var(--accent);font-weight:600}
.gallery{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,336px),1fr));gap:16px}
figure{display:flex;flex-direction:column;justify-content:space-between;background:#101826;color:white;margin:0;border-radius:12px;overflow:hidden;break-inside:avoid}
img{display:block;align-self:center;margin:auto;max-width:100%;height:auto}figcaption{display:flex;justify-content:space-between;gap:6px;padding:12px 15px;background:white;color:var(--ink);font-size:14px;flex-wrap:wrap}
figcaption span{font-size:13px;color:var(--soft)}@media print{main{padding:0}body{font-size:12px;background:white}.gallery{grid-template-columns:1fr 1fr}section{overflow:visible}tr{break-inside:avoid}th,td{padding:4px 6px}}
</style></head><body><main>
<header><b>$buildLabel / Windows 桌面端</b>
<h1>交互回归 · $total 项通过</h1>
$scopeNote
<p>$($cases.Count) 条交互流程 × $($scales.Count) 档屏幕缩放 · $completed 完成</p>
<p>Windows 11 · Qt Quick 离屏软件渲染 · 本机独立 PaCore · 合成账号与文件</p></header>
$photoSection
$offerSection
<h2>会话待发区</h2>
<p>文件、文件夹与图片在点发送前只保存在当前设备、当前会话。测试使用 Qt 离屏剪贴板和合成图片。另核对源文件在待发期间变化时保留草稿。</p>
<div class="gallery">$($drafts -join [Environment]::NewLine)</div>
<h2>窄屏与桌面</h2>
<p>手机尺寸使用桌面 Qt 窄窗，未连接真机。每档同时核验三种物理分辨率，Qt 整数逻辑坐标在非整数缩放时可能相差一像素。图像均取自实际离屏帧。</p>
<div class="gallery">$($mobile -join [Environment]::NewLine)</div>
<details><summary>展开 1080p、2K、4K 桌面原图</summary>$($desktop -join [Environment]::NewLine)</details>
<h2>云端与本机记录</h2>
<p>用 12 MB 的合成账号核对默认预留 4 MB、调整与恢复。清空云端聊天记录后核对独立文件仍在，再重新登录确认本机文字和草稿仍在。备份按钮只验证可达性，未打开系统文件选择器。</p>
<div class="gallery">$($history -join [Environment]::NewLine)</div>
<h2>设备授权与账号安全</h2>
<p>使用两个临时身份实际执行下线和撤销。密码修改与应急码只到确认页，未生成或展示应急码。</p>
<div class="gallery">$($security -join [Environment]::NewLine)</div>
<h2>Windows 登录</h2>
<p>核对默认状态、鼠标点击、键盘操作和模拟触摸。取消记住我会关闭自动登录，开机自启可单独选择。测试使用临时目录模拟系统自启项，未修改真实账户的启动设置。</p>
<div class="gallery">$($signin -join [Environment]::NewLine)</div>
<h2>小窗口云盘与聊天</h2>
<p>宽高以 Qt 逻辑像素计。以下图像来自实际渲染帧。小容量是为触发满额提醒设置的测试数据。</p>
<div class="gallery">$($captures -join [Environment]::NewLine)</div>
<h2>滚动后调整窗口</h2>
<p>打开两页共 45 个文件，滚动后连续切换 6 种尺寸。每次调整后再触发一次传输更新信号，核对首行文件编号、列表边界和图标像素。各档缩放使用独立文件库。</p>
<div class="gallery">$($resize -join [Environment]::NewLine)</div>
<h2>成员容量</h2>
<div class="gallery">$($quota -join [Environment]::NewLine)</div>
<h2>好友与设备</h2>
<p>好友主行以个人备注或用户名标识。核对折叠、展开和筛选时的合计未读与设备各自的未读。另用独立控件依次模拟两台设备共 111 条未读、剩余 7 条和全部已读，检查 99+ 角标与状态点、名称的间距。</p>
<p>用两个账号和四台独立测试设备核对好友同步。新设备批准前没有好友列表，批准后自动获得联系人。另一台设备切换会话时，当前聊天和草稿保持不变。暂停测试核心后手选设备，离线重开仍沿用本机选择。恢复后，新设备清单重新采用账号记录。长期直连仍须逐台授权。单独解绑后，用新好友码恢复，再验证整组删除。</p>
<details><summary style="margin:16px 0;cursor:pointer">查看四种布局、跨设备同步和解绑确认</summary>
<div class="gallery">$($more -join [Environment]::NewLine)</div></details>
<h2>360 × 294 窄窗口</h2>
<p>检查屏幕四边、长设备名与文件名、滚轮单步移动、文件定位和底部操作。新弹层会清除上次成功提示。错误需手动关闭，关闭后继续验证输入、Tab、Shift+Tab 与 Esc。SSH 仅验证所有者入口、模式切换、字段校验与关闭重置。测试未启动终端，也未建立 SSH 连接。</p>
<div class="gallery">$($compact -join [Environment]::NewLine)</div>
<h2>完整用例</h2>
<p>设备审批逐步等待目标按钮可用、完整进入视口并提交布局帧，确认前核对设备指纹和取消入口。云盘与成员容量的按钮像素检查，直接使用下方测试表对应流程保存的截图。</p>
<p>每个流程都在隔离环境里启动。判定包含输入与点击、控件几何、图标上下笔画像素、数据状态和 QML 警告。全选仅影响已加载文件。勾选时点击一键清理和更多选项，核对没有提交请求。清空勾选后，两处入口恢复可用。</p>
<section><table><thead><tr><th>操作流程</th><th>100%</th><th>125%</th><th>150%</th><th>175%</th><th>200%</th></tr></thead>
<tbody>$($matrix -join [Environment]::NewLine)</tbody></table></section>
<h2>本地界面反馈</h2>
<p>${method}连续开关搜索框，每档预热后采集 100 次。计时从注入鼠标点击到 Qt 发出首个 frameSwapped 信号，范围止于排队呈现。整轮耗时包含注册、设备绑定、上传、清理和等待后台同步。</p>
<section><table><thead><tr><th>屏幕缩放</th><th>整轮耗时</th><th>中位数</th><th>P95</th><th>最大值</th></tr></thead>
<tbody>$($timings -join [Environment]::NewLine)</tbody></table></section>
<h2>适用范围</h2>
$warningNote
<p>测试程序将桌面端 C++ 逻辑与 QML 编入同一个 Qt Test 进程，再连接本地回环网络上的 PaCore。设备为独立临时身份，未使用真实账号或生产服务器。安装包、显卡渲染、跨屏 DPI、触摸、系统输入法和系统文件对话框仍需实机验证。远控、真实公网、Ubuntu、iOS 和网页端需单独验收。</p>
<small style="overflow-wrap:anywhere">测试程序 padesk_ui_qa.exe · SHA-256 · $suiteHash</small>
<small style="overflow-wrap:anywhere">本机测试核心 qa-pacore.exe · SHA-256 · $coreHash</small>
</main></body></html>
"@
$target = Join-Path $dir 'PaDesk-QA.html'
$pictures = [regex]::Matches($html,'<img ').Count
if ($pictures -ne $signin.Count + $captures.Count + $more.Count + $compact.Count + $quota.Count + $resize.Count +
    $drafts.Count + $mobile.Count + $desktop.Count + $history.Count + $security.Count + $invitations.Count + $photoCards.Count -or
    [regex]::Matches($html,'class="ok"').Count -ne $total -or
    $html -match 'https?://|<script') { throw 'Unexpected report contents' }
if ($ValidateOnly) {
    [pscustomobject]@{ Build = $buildLabel; Cases = $cases.Count; Scales = $scales.Count; Passed = $total; Pictures = $pictures; Suite = $suiteHash }
    return
}
[IO.File]::WriteAllText($target,$html,[Text.UTF8Encoding]::new($false))
Get-Item -LiteralPath $target
