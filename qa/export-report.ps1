#requires -Version 7.0
# Exports the complete five-scale run. Reject incomplete, failed or stale evidence.
[CmdletBinding()]
param([switch]$ValidateOnly)
$ErrorActionPreference = 'Stop'
$dir = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\build\qa'))
$suite = Get-Item -LiteralPath (Join-Path $dir 'Release\padesk_ui_qa.exe')
$scales = [ordered]@{ '1' = '1.00'; '1.25' = '1.25'; '1.5' = '1.50'; '1.75' = '1.75'; '2' = '2.00' }
$cases = [ordered]@{
    'login' = '登录校验与焦点'
    'session' = '双端授权、收发与回复'
    'responsive' = '4 种布局、4 套配色、20 种窗口'
    'offlineFolder' = '离线文件夹、续传、哈希与清理'
    'namesAndPrivacy' = '同名设备、好友备注与解绑'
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
$results = [ordered]@{}
foreach ($scale in $scales.Keys) {
    $file = Get-Item -LiteralPath (Join-Path $dir "ui-$scale.txt")
    $text = [IO.File]::ReadAllText($file.FullName)
    if ($file.LastWriteTimeUtc -lt $suite.LastWriteTimeUtc -or
        $text -notmatch 'Totals: (\d+) passed, 0 failed, 0 skipped, 0 blacklisted, (\d+)ms' -or
        [int]$Matches[1] -ne $cases.Count + 2) { throw "Incomplete test run at scale $scale" }
    $elapsed = [int]$Matches[2]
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
    $file = Get-Item -LiteralPath (Join-Path $dir "Release\evidence-$($scales[$Scale])\$Name.png")
    $run = $results[$Scale]
    if ($file.LastWriteTimeUtc -lt $run.start.AddSeconds(-2) -or
        $file.LastWriteTimeUtc -gt $run.end.AddSeconds(2)) { throw "Stale capture $Name at scale $Scale" }
    return $file
}
# PNG IHDR dimensions prove the requested screen scale reached the renderer.
foreach ($scale in $scales.Keys) {
    foreach ($height in 294,480) {
        foreach ($panel in 'drive-normal','narrow-quotas') {
            $file = Get-CaptureFile $scale "$panel-360x$height"
            $bytes = [IO.File]::ReadAllBytes($file.FullName)
            $widthPx = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($bytes,16))
            $heightPx = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($bytes,20))
            if ($widthPx -ne 360 * [double]$scale -or [math]::Abs($heightPx - $height * [double]$scale) -gt .5) {
                throw "Unexpected frame size $widthPx x $heightPx for $($file.Name) at scale $scale"
            }
        }
    }
}
function Get-EvidenceCard([string]$Scale,[string]$Name,[string]$Caption) {
    $file = Get-CaptureFile $Scale $Name
    $data = [Convert]::ToBase64String([IO.File]::ReadAllBytes($file.FullName))
    "<figure><img alt='$Caption' src='data:image/png;base64,$data'><figcaption>$Caption<span>屏幕缩放 $([double]$Scale * 100)%</span></figcaption></figure>"
}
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
$total = $cases.Count * $scales.Count
$suiteHash = (Get-FileHash -LiteralPath $suite.FullName -Algorithm SHA256).Hash
$buildLabel = 'PaDesk'
$project = Join-Path $dir 'app\PaDesk.vcxproj'
if ((Test-Path -LiteralPath $project -PathType Leaf) -and
    [IO.File]::ReadAllText($project) -match 'PADESK_VERSION="(\d+\.\d+\.\d+)"') {
    $buildLabel += " $($Matches[1])"
}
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
<p>$($cases.Count) 条交互流程 × $($scales.Count) 档屏幕缩放 · $completed 完成</p>
<p>Windows 11 · Qt Quick 离屏软件渲染 · 本机独立 PaCore · 合成账号与文件</p></header>
<h2>小窗口云盘与聊天</h2>
<p>宽高以 Qt 逻辑像素计。以下图像来自实际渲染帧。小容量是为触发满额提醒设置的测试数据。</p>
<div class="gallery">$($captures -join [Environment]::NewLine)</div>
<h2>滚动后调整窗口</h2>
<p>打开两页共 45 个文件，滚动后连续切换 6 种尺寸。每次调整后再触发一次传输更新信号，核对首行文件编号、列表边界和图标像素。各档缩放使用独立文件库。</p>
<div class="gallery">$($resize -join [Environment]::NewLine)</div>
<h2>成员容量</h2>
<div class="gallery">$($quota -join [Environment]::NewLine)</div>
<details><summary style="margin:16px 0;cursor:pointer">查看宽窗口里的会话归档和好友备注</summary>
<div class="gallery">$($more -join [Environment]::NewLine)</div></details>
<h2>360 × 294 窄窗口</h2>
<p>检查屏幕四边、长设备名与文件名、滚轮单步移动、文件定位和底部操作。新弹层会清除上次成功提示。错误需手动关闭，关闭后继续验证输入、Tab、Shift+Tab 与 Esc。SSH 仅验证所有者入口、模式切换、字段校验与关闭重置。测试未启动终端，也未建立 SSH 连接。</p>
<div class="gallery">$($compact -join [Environment]::NewLine)</div>
<h2>完整用例</h2>
<p>每个流程都在隔离环境里启动。判定包含输入与点击、控件几何、图标上下笔画像素、数据状态和 QML 警告。全选仅影响已加载文件。勾选时点击一键清理和更多选项，核对没有提交请求。清空勾选后，两处入口恢复可用。</p>
<section><table><thead><tr><th>操作流程</th><th>100%</th><th>125%</th><th>150%</th><th>175%</th><th>200%</th></tr></thead>
<tbody>$($matrix -join [Environment]::NewLine)</tbody></table></section>
<h2>本地界面反馈</h2>
<p>${method}连续开关搜索框，每档预热后采集 100 次。计时从注入鼠标点击到 Qt 发出首个 frameSwapped 信号，范围止于排队呈现。整轮耗时包含注册、设备绑定、上传、清理和等待后台同步。</p>
<section><table><thead><tr><th>屏幕缩放</th><th>整轮耗时</th><th>中位数</th><th>P95</th><th>最大值</th></tr></thead>
<tbody>$($timings -join [Environment]::NewLine)</tbody></table></section>
<h2>适用范围</h2>
<p>测试程序将桌面端 C++ 逻辑与 QML 编入同一个 Qt Test 进程，再连接本地回环网络上的 PaCore。设备为独立临时身份，未使用真实账号或生产服务器。安装包、显卡渲染、跨屏 DPI、触摸、系统输入法和系统文件对话框仍需实机验证。远控、真实公网、Ubuntu、iOS 和网页端需单独验收。</p>
<small style="overflow-wrap:anywhere">测试程序 padesk_ui_qa.exe · SHA-256 · $suiteHash</small>
</main></body></html>
"@
$target = Join-Path $dir 'PaDesk-QA.html'
$pictures = [regex]::Matches($html,'<img ').Count
if ($pictures -ne $captures.Count + $more.Count + $compact.Count + $quota.Count + $resize.Count -or
    [regex]::Matches($html,'class="ok"').Count -ne $total -or
    $html -match 'https?://|<script') { throw 'Unexpected report contents' }
if ($ValidateOnly) {
    [pscustomobject]@{ Build = $buildLabel; Cases = $cases.Count; Scales = $scales.Count; Passed = $total; Pictures = $pictures; Suite = $suiteHash }
    return
}
[IO.File]::WriteAllText($target,$html,[Text.UTF8Encoding]::new($false))
Get-Item -LiteralPath $target
