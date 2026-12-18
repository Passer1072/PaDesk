#!/usr/bin/env bash
set -Eeuo pipefail
umask 077
repo="$(cd "$(dirname "$0")"/.. && pwd)"
work="${PADESK_WORK:-/var/tmp/padesk-build-017}"
arch="$repo/build/dist"
mkdir -p "$work"/{tools,qt,rtc,src-sodium}
cd "$work"
export PATH="$work/tools/bin:$work/tools:$PATH"
if [ ! -e tools/7zz ];then
 tar -xf "$arch/7zz.tar.xz" -C tools
 tar -xf "$arch/cmake.tar.gz" --strip-components=1 -C tools
 tools/7zz x -y "$arch/ninja.zip" -otools >/dev/null
 chmod 755 tools/ninja
fi
if [ ! -f "$work/qt.done" ]; then
 for arc in "$repo"/build/qt/linux-*.7z; do
  echo "Extract SDK $(basename "$arc")"
  if ! tools/7zz x -y "$arc" -oqt >/dev/null 2>"$work/qt-links.txt";then
   python3 - "$work/qt-links.txt" <<'PY'
from pathlib import Path
import re,sys
base=Path("qt").resolve()
msgs=Path(sys.argv[1]).read_text().strip().splitlines()
assert msgs
for msg in msgs:
    match=re.fullmatch(r"ERROR: Dangerous link via another link was ignored : ([a-zA-Z0-9_./+-]+) : ([a-zA-Z0-9_.+-]+)",msg)
    if not match: raise ValueError(msg)
    alias=base/match[1]
    target=alias.parent/match[2]
    assert alias.parent.resolve().is_relative_to(base) and target.resolve().is_relative_to(base) and target.resolve().is_file()
    if not alias.is_symlink() and alias.exists():
        assert alias.is_file() and alias.stat().st_size==0
        alias.unlink()
    if not alias.is_symlink(): alias.symlink_to(match[2])
PY
  fi
 done
 printf '[Paths]\nPrefix=..\n' > qt/bin/qt.conf
 touch "$work/qt.done"
fi
if [ ! -f "$work/rtc/CMakeLists.txt" ]; then
 tools/7zz x -y "$arch/rtc.zip" -ortc >/dev/null
fi
export PKG_CONFIG_PATH="$work/tools/lib/pkgconfig"
cmake --version | head -2
printf 'rtclib\n'
cmake -S rtc -B rtcobj -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$work/tools" -DBUILD_SHARED_LIBS=ON -DNO_EXAMPLES=ON -DNO_TESTS=ON -DNO_MEDIA=OFF -DNO_WEBSOCKET=ON -DUSE_GNUTLS=OFF
cmake --build rtcobj -j6
cmake --install rtcobj
if [ ! -f "$work/tools/lib/libsodium.a" ]; then
 tar -xzf "$arch/sodium.tar.gz" -C src-sodium --strip-components=1
 (cd src-sodium && ./configure --prefix="$work/tools" --disable-shared --with-pic && make -j6 && make install) > "$repo/build/sodium-build.log" 2>&1
fi
for lib in qt/lib/libQt6{Core,Quick,Gui,Network}.so.6 qt/plugins/platforms/libqwayland*.so;do echo "$lib"; ldd "$lib"|grep 'not found' || true;done
echo "Linux SDK ready"
