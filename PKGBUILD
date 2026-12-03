# Maintainer: Zeta <zeta@localhost>
# Contributor: HuanSoft Open Source Community - yxzl

pkgname=cn.org.huansoft.ter-music
pkgver=26.4.1.0
pkgrel=1
# 组织迁移：Arch 包名由 ter-music-cn 改为本名。replaces 让 pacman 在安装新包时接管
# 旧包的同名文件（两边都装 /usr/bin/ter-music），不需要先手动 remove；AUR 上的
# 旧包仓库本身要由维护者单独下架，这一步不在本文件的能力范围内。
replaces=('ter-music-cn')
pkgdesc="Terminal based music player"
# MIT 是随包分发的内置消音模型（uvr-mdxnet-3-9662）的上游许可；应用本身 GPL。
license=('GPL-3.0-only' 'MIT')
arch=('x86_64')
url="https://github.com/HuanSoft-Open-Source-Community/ter-music"
depends=('ffmpeg' 'ncurses' 'libxml2' 'libpng' 'libjpeg-turbo' 'curl' 'sqlite' 'zlib')
# 卡拉OK消音运行时：运行期 dlopen libonnxruntime.so.{1.21,1}，不是硬链接依赖。
# Arch 官方 onnxruntime-cpu 提供 usr/lib/libonnxruntime.so.1（Provides: onnxruntime）；
# onnxruntime-cuda/-rocm 等变体同样提供该 soname，用户可任选，故只列 CPU 版作提示。
optdepends=('pulseaudio: PulseAudio audio output'
            'alsa-lib: ALSA audio output'
            'libpipewire: PipeWire audio output'
            'dbus: MPRIS media session integration'
            'smbclient: SMB/CIFS remote music sources'
            'onnxruntime-cpu: karaoke vocal removal (ONNX Runtime; provides libonnxruntime.so.1)')
makedepends=('cmake' 'make' 'gcc' 'git' 'pkgconf')

# 安装布局（与 deb/rpm/appimage/linyaps 统一，遵循 Linyaps 目录规范）：
#   实体文件 -> /opt/apps/$_appid/files/{bin,share,...}
#   /usr/bin、/usr/share/{applications,icons/hicolor} -> 指向实体的相对链接
_appid=cn.org.huansoft.ter-music
_prefix=/opt/apps/$_appid/files

# 源码锚定发布 tag（不是 commit）：分支保护禁止强推，也不允许移动已推送的
# tag，因此 v$pkgver 不可变，天然是可复现的构建锚点。发版只需把 pkgver 提升
# 到已发布的 tag 版本并重新生成 .SRCINFO（makepkg --printsrcinfo > .SRCINFO）。
#
# 发布顺序（tag 必须先行）：
#   1) 在 master 上打并推送 annotated tag v<新版本>；
#   2) 再合入 pkgver=<新版本> 与重新生成的 .SRCINFO；
#   3) 创建/发布 GitHub Release（release-aur.yml 会附带 PKGBUILD/.SRCINFO）。
# 顺序反了的话，pkgver 升版 PR 的 makepkg 门禁会因远端查不到 #tag=v$pkgver
# 而明确失败——这是有意的保护，不是 bug。
# 不要为已发布版本改写配方指向别的树：tag 一动，AUR 构建与历史包就不可复现。
# 内置消音模型（UVR-MDX-NET 3 / 9662）：构建时由 makepkg 下载并按 sha256sums
# 校验；本地验收可把校验过的缓存文件预置到 makepkg 的 SRCDEST 复用
# （makepkg 仍会再做一次 sha256 校验）。
_model=UVR_MDXNET_3_9662.onnx
_model_url=https://github.com/TRvlvr/model_repo/releases/download/all_public_uvr_models/UVR_MDXNET_3_9662.onnx
# CMake 安装后的文件名（install(FILES ... RENAME uvr-mdxnet-3-9662.onnx)）。
_model_installed=uvr-mdxnet-3-9662.onnx

source=("ter-music::git+https://github.com/HuanSoft-Open-Source-Community/ter-music.git#tag=v$pkgver" "$_model::$_model_url")
sha256sums=('SKIP' 'e02220e80d8253f4c2209f8924298b2b686bbdf2868b788ff5500fb9bd94aadc')

prepare() {
  cd "$srcdir/ter-music"
  # Arch ncurses 包把头文件直接装在 /usr/include，无 ncursesw 子目录
  find . \( -name "*.c" -o -name "*.h" \) -exec sed -i 's|ncursesw/||g' {} +
}

build() {
  cd "$srcdir/ter-music"
  mkdir -p build
  cd build
  cmake .. \
    -DCMAKE_INSTALL_PREFIX="$_prefix" \
    -DCMAKE_BUILD_TYPE=Release \
    -DTER_MUSIC_VERSION="$pkgver" \
    -DTER_MUSIC_BUNDLED_MODEL="$srcdir/$_model"
  make
}

check() {
  cd "$srcdir/ter-music"
  ./build/ter-music --help >/dev/null
  ./build/ter-music version | grep -q "$pkgver"
}

package() {
  cd "$srcdir/ter-music"
  DESTDIR="$pkgdir" cmake --install build

  # makepkg 会把非压缩 source（内置模型）以符号链接放进 $srcdir，而 CMake 的
  # install(FILES ...) 默认保留符号链接：直接打包会得到指向构建目录的悬空链接。
  # 这里用真实 source 文件替换，保证包内自带完整模型（真实 source 构建的验收项）。
  local model_installed="$pkgdir$_prefix/share/ter-music/models/$_model_installed"
  if [ -L "$model_installed" ] || [ ! -f "$model_installed" ]; then
    rm -f "$model_installed"
    install -Dm644 "$srcdir/$_model" "$model_installed"
  fi

  # /usr 只放指向 /opt 实体的相对符号链接；pacman 卸载时逐条安全移除。
  install -d "$pkgdir/usr/bin" \
             "$pkgdir/usr/share/applications" \
             "$pkgdir/usr/share/icons/hicolor/32x32/apps" \
             "$pkgdir/usr/share/icons/hicolor/48x48/apps" \
             "$pkgdir/usr/share/icons/hicolor/128x128/apps" \
             "$pkgdir/usr/share/icons/hicolor/scalable/apps"

  ln -sfn "../../../opt/apps/$_appid/files/bin/ter-music" \
      "$pkgdir/usr/bin/ter-music"
  ln -sfn "../../../opt/apps/$_appid/files/share/applications/ter-music.desktop" \
      "$pkgdir/usr/share/applications/ter-music.desktop"
  local icon_base="../../../../../../opt/apps/$_appid/files/share/icons/hicolor"
  ln -sfn "$icon_base/32x32/apps/ter-music.png" \
      "$pkgdir/usr/share/icons/hicolor/32x32/apps/ter-music.png"
  ln -sfn "$icon_base/48x48/apps/ter-music.png" \
      "$pkgdir/usr/share/icons/hicolor/48x48/apps/ter-music.png"
  ln -sfn "$icon_base/128x128/apps/ter-music.png" \
      "$pkgdir/usr/share/icons/hicolor/128x128/apps/ter-music.png"
  ln -sfn "$icon_base/scalable/apps/ter-music.svg" \
      "$pkgdir/usr/share/icons/hicolor/scalable/apps/ter-music.svg"
}
