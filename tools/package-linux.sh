#!/usr/bin/env bash
# Package only a public build, without the development sysroot or system libraries.
set -Eeuo pipefail
repo="$(cd "$(dirname "$0")"/.. && pwd)"
work="${PADESK_WORK:-/var/tmp/padesk-build-017}"
cd "$work"
export PATH="$work/tools/bin:$work/tools:$PATH"
arch="$work/sysroot/usr/lib/x86_64-linux-gnu"
build=public-native
dest="${PADESK_PUBLISH_DIR:-$repo/build/public-linux}"
cache="$build/CMakeCache.txt"
[[ -f "$cache" && ! -L "$build" && ! -L "$dest" ]] || { echo "Run tools/build-linux.sh first" >&2; exit 1; }
grep -Fxq "CMAKE_HOME_DIRECTORY:INTERNAL=$repo/desktop" "$cache" || { echo "Unexpected build tree" >&2; exit 1; }
for key in PUBLIC_URL LAN_URL WIFI_URL KNOWN_HOSTS_FILE LAB_LOCAL_IPV4 LAB_PEER_IPV4 LAN_CERT_SHA256; do
  grep -Eq "^PADESK_${key}:(STRING|FILEPATH)=$" "$cache" || { echo "Non-public setting: PADESK_$key" >&2; exit 1; }
done
grep -Fxq 'PADESK_LOCAL_BOOTSTRAP:BOOL=OFF' "$cache" || { echo "Private bootstrap enabled" >&2; exit 1; }
grep -Fxq 'PADESK_RTC:BOOL=ON' "$cache" || { echo "Public build requires WebRTC" >&2; exit 1; }
grep -Fxq 'PADESK_REQUIRE_ACCOUNT:BOOL=ON' "$cache" || { echo "Public build requires the account engine" >&2; exit 1; }
[[ -s "$repo/desktop/licenses/account-rust.txt" ]] || { echo "Missing Rust component notices" >&2; exit 1; }
if [[ -f "$build/.qt/rcc/qrc_ui.cpp" && -n "$(find "$repo/desktop/qml" -name '*.qml' -newer "$build/.qt/rcc/qrc_ui.cpp" -print -quit)" ]]; then
  echo "Desktop UI changed after compilation. Rebuild before packaging." >&2
  exit 1
fi
stamp="$(sed -n -E 's/^CMAKE_PROJECT_VERSION:STATIC=([0-9.]+)$/\1/p' "$build/CMakeCache.txt")"
[[ "$stamp" =~ ^[0-9]+[.][0-9]+[.][0-9]+$ ]]
name="PaDesk-Linux-$stamp"
base="$(mktemp -d "$work/portable.XXXXXX")"
out="$base/$name"
echo "Assembling $out"
cmake --install "$build" --prefix "$out"
test -x "$out/bin/PaDesk"
if readelf -d "$out/bin/PaDesk"|grep -Fq "$work";then echo "Build-only RPATH" >&2;exit 1;fi
cat > "$out/bin/qt.conf" <<'INI'
[Paths]
Prefix=..
Plugins=plugins
QmlImports=qml
Libraries=lib
Translations=translations
INI
cat > "$out/PaDesk" <<'SH'
#!/bin/sh
set -eu
p="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)"
umask 077
export LD_LIBRARY_PATH="$p/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$p/plugins"
export QML_IMPORT_PATH="$p/qml"
exec "$p/bin/PaDesk" "$@"
SH
chmod 755 "$out/PaDesk"
mkdir -p "$out"/{lib,qml,translations,plugins}
install -m644 "$repo/desktop/assets/padesk.svg" "$out/"
install -m644 "$repo/LICENSE" "$out/LICENSE"
cp -r "$repo/desktop/licenses" "$out/"
for sub in iconengines imageformats multimedia networkinformation platforminputcontexts platformthemes tls wayland-decoration-client wayland-graphics-integration-client wayland-shell-integration xcbglintegrations;do
  if [[ -d "qt/plugins/$sub" ]];then cp -rL "qt/plugins/$sub" "$out/plugins/";fi
done
mkdir -p "$out/plugins/"{platforms,sqldrivers}
install -m644 qt/plugins/platforms/libq{offscreen,minimal,wayland,xcb}.so "$out/plugins/platforms/"
install -m644 qt/plugins/sqldrivers/libqsqlite.so "$out/plugins/sqldrivers/"
for sub in QtCore QtMultimedia QtNetwork QtQml QtQml/Models QtQml/WorkerScript QtQuick QtQuick/Window QtQuick/Controls QtQuick/Controls/Basic QtQuick/Controls/Basic/impl QtQuick/Controls/impl QtQuick/Layouts QtQuick/Shapes QtQuick/Templates QtQuick/Effects;do
  [[ -d qt/qml/"$sub" ]] || continue
  mkdir -p "$out/qml/$sub"
  find -L qt/qml/"$sub" -maxdepth 1 -type f \( -name '*.so' -o -name '*.qml' -o -name '*.js' -o -name 'qmldir' \) -exec install -m644 -t "$out/qml/$sub" {} +
done
install -m644 qt/translations/{qtbase,qtdeclarative,qtmultimedia}_zh_CN.qm "$out/translations/"
# Follow DT_NEEDED entries recursively, resolving only the pinned Qt and RTC
# prefixes. The host provides OpenSSL, C/C++ runtime, GL, audio and desktop APIs.
python3 - "$out" "$work" <<'PY'
from pathlib import Path
import sys,re,subprocess,shutil
out,work=map(Path,sys.argv[1:])
queue=[out/'bin/PaDesk',*out.rglob('*.so')]
done=set()
while queue:
    path=queue.pop()
    for dep in re.findall(r'\(NEEDED\).+?\[([^]]+)\]',subprocess.check_output(['readelf','-d',path],text=True)):
        if dep in done:continue
        done.add(dep)
        if not re.fullmatch(r'lib(Qt6|icu|avcodec|avfilter|avformat|avutil|swscale|swresample|datachannel)[\w.-]+',dep):continue
        source=next((p/dep for p in [work/'qt/lib',work/'tools/lib'] if (p/dep).is_file()),None)
        if not source:raise RuntimeError(dep)
        dest=out/'lib'/dep
        shutil.copyfile(source,dest)
        queue.append(dest)
PY
find "$out" -type d -exec chmod 755 {} +
find "$out" -type f ! -name PaDesk -exec chmod 644 {} +
strip -s "$out/bin/PaDesk"
cat > "$out/README.txt" <<'DOC'
PaDesk Linux 公开版 · Ubuntu x86_64
解压到独立目录，运行 ./PaDesk，输入自己信任的 PaCore HTTPS 地址。
本版不预设任何服务器、内网证书或注册材料。文件优先通过 WebRTC 传输。
聊天附件先在本机暂存。按 Enter 或点发送后，新版核心先发邀请。点接收仅同意本次文件直连，双方可能看到彼此网络地址。
对方离线、选择立即发送或直连失败时自动转云。容量足够时，直传成功也会留一份云端副本。超额仅直连。独立云盘上传在选择后开始。
WebRTC 建链失败时，支持备用通道的核心可用 HTTPS 传输不超过 2 MB 的加密非视频文件。
存储管理可分别查看和清理本机、云端聊天记录。导出加密备份不包含附件原件、待发文件和草稿。
首次登录时请用已授权设备核对设备名与指纹。请勿将账号密码、私钥和剩余邀请码发给其他人。
./PaDesk --self-check 只做本机运行库自检，不会注册账号。
运行需要 Ubuntu 图形会话、OpenSSL 3、PulseAudio 兼容库、Qt 支持的 X11 或 Wayland 环境。
请保留整个目录、lib、LICENSE 与 licenses。无需 sudo 启动。Linux 版支持作为桌面查看端。
PaDesk 的许可详见 LICENSE，第三方组件及源码说明见 licenses/README.md。
DOC
export LD_LIBRARY_PATH="$arch:$arch/pulseaudio"
export QT_LOGGING_RULES="qt.multimedia.symbolsresolver.warning=false"
mkdir -p "$base/check"
( cd "$base/check";export XDG_DATA_HOME="$PWD/data" XDG_CONFIG_HOME="$PWD/config" XDG_CACHE_HOME="$PWD/cache"
  unshare --net "$out/PaDesk" --self-check )
du -sh "$out"
mkdir -p "$dest"
tar -C "$base" --owner=0 --group=0 --numeric-owner -czf "$base/$name.tar.gz" "$name"
install -m644 "$base/$name.tar.gz" "$dest/$name.tar.gz"
sha256sum "$dest/$name.tar.gz"
