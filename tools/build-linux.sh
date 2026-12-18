#!/usr/bin/env bash
# Public Linux build. Never reuse a private CMake cache or provisioned endpoint.
set -Eeuo pipefail
repo="$(cd "$(dirname "$0")"/.. && pwd)"
work="${PADESK_WORK:-/var/tmp/padesk-build-017}"
account="${PADESK_ACCOUNT_LIBRARY:-$repo/build/account/release/libpadesk_account.a}"
[[ -s "$account" && -f "$repo/account/include/padesk_account.h" ]] || {
  echo "Build account/Cargo.toml --release --lib first (see desktop/README.md)" >&2
  exit 1
}
account="$(realpath -e "$account")"
cd "$work"
build=public-native
[[ ! -L "$build" ]] || { echo "Expected a separate public-native build directory" >&2; exit 1; }
for icu in qt/libicu*.so.73;do
 if [[ -e "$icu" && ! -e "qt/lib/${icu##*/}" ]];then cp -L "$icu" "qt/lib/"; fi
done
arch="$work/sysroot/usr/lib/x86_64-linux-gnu"
export PATH="$work/tools/bin:$work/tools:$work/sysroot/usr/bin:$PATH"
export LD_LIBRARY_PATH="$work/qt/lib:$work/tools/lib:$arch:$arch/pulseaudio"
export PKG_CONFIG_SYSROOT_DIR="$work/sysroot"
export PKG_CONFIG_LIBDIR="$arch/pkgconfig:$work/sysroot/usr/share/pkgconfig"
export CPATH="$work/sysroot/usr/include:$work/sysroot/usr/include/x86_64-linux-gnu"
export LIBRARY_PATH="$arch"
export QT_QPA_PLATFORM=offscreen
export CXXFLAGS="${CXXFLAGS:-} -ffile-prefix-map=$repo=. -ffile-prefix-map=$work=."
if [ ! -x tools/pkg-config ]; then ln -s "$work/sysroot/usr/bin/pkgconf" tools/pkg-config ;fi
cmake -S "$repo/desktop" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DSODIUM_ROOT="$work/tools" -DCMAKE_PREFIX_PATH="$work/qt;$work/sysroot/usr;$work/tools" \
  -DCMAKE_LIBRARY_PATH="$arch" -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,$arch -Wl,-rpath-link,$arch/pulseaudio" \
  -DPADESK_PUBLIC_URL= -DPADESK_LAN_URL= -DPADESK_WIFI_URL= -DPADESK_LAN_CERT_SHA256= \
  -DPADESK_KNOWN_HOSTS_FILE= -DPADESK_LOCAL_BOOTSTRAP=OFF -DPADESK_LAB_LOCAL_IPV4= -DPADESK_LAB_PEER_IPV4= \
  -DPADESK_REQUIRE_ACCOUNT=ON -DPADESK_ACCOUNT_LIBRARY="$account" -DPADESK_ACCOUNT_INCLUDE_DIR="$repo/account/include" \
  -DPADESK_RTC_ROOT="$work/tools" -DPADESK_RTC=ON -DPADESK_FFMPEG=ON -DBUILD_TESTING=ON
cmake --build "$build" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
unshare --net bash -ec 'ip link set lo up; ctest --test-dir "$1" --output-on-failure --no-tests=error' _ "$build"

