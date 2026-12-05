# Ter-Music 构建与打包

本文只描述当前仓库的打包系统。Docker 类打包脚本的版本号都由 `-v/--version` 指定，不读取 git tag，也不自动探测 `types.h`；三段版本会自动补 `.0` 为四段。AUR 的 `makepkg` 是例外：配方从发布 tag 取源码（`#tag=v$pkgver`），因此打 tag 必须先于升 `pkgver`（见 §6）。

## 0. 一键构建

```bash
./scripts/build/launch-auto-build.sh -v 26.4.1.0
```

默认构建：

| 类型 | 构建方式 | 产物 |
| --- | --- | --- |
| DEB | Debian 10 容器，仅 FFmpeg 静态 | `build/deb/amd64/*.deb` |
| RPM | EL7/8/9/10 容器，各一个，仅 FFmpeg 静态 | `build/rpm/el<N>/x86_64/*.rpm` |
| AppImage | Debian 10 容器，glibc 2.28 基线 | `build/appimage/x86_64/*.AppImage` |
| Linyaps | 宿主 `ll-builder` 原生构建 | `build/linyaps/x86_64/*.uab` 与 `*.layer` |

> 26.4.1.0 发布**不包含** Linyaps UAB/layer（上游 linyaps-box 2.3.6 已于 2026-11-27 发布且含
> PR #295 修复，但 deepin/linglong 发行源尚未落实，见 [RELEASE.md](RELEASE.md) 第六节）；
> 发布构建请显式传 `-t deb,rpm,appimage`。本脚本不构建 AUR；AUR 由 `makepkg` 验收（见 §6），
> Release 发布后由 `cd-freedesktop` 与 `release-aur` 追加资产（见 §9.5）。

常用选项：

```bash
# 只构建部分类型
./scripts/build/launch-auto-build.sh -v 26.4.1.0 -t deb,rpm

# 只构建部分 EL
./scripts/build/launch-auto-build.sh -v 26.4.1.0 -t rpm --rpm-el 8,9

# DEB/RPM 源码包与调试包默认产出；不需要时关闭
./scripts/build/launch-auto-build.sh -v 26.4.1.0 --without-source --without-debuginfo

# 强制重建 Docker 镜像
./scripts/build/launch-auto-build.sh -v 26.4.1.0 --rebuild-images
```

DEB/RPM 源码包与调试包默认产出；不需要时传入 `--without-source` / `--without-debuginfo` 关闭（底层 `build-deb.sh` / `build-rpm.sh` 仍用 `--with-source` / `--with-debuginfo`，由一键脚本按默认值转发）。

## 1. 版本与构建约定

- `-v` 必填；接受 `26.4.1.0` 或 `26.4.1`（自动补成 `26.4.1.0`），也接受 `v26.4.1.0` 并去掉前缀。
- 二进制内的 `APP_VERSION` 由 CMake 的 `-DTER_MUSIC_VERSION=<V>` 注入，因此 `ter-music version` 与包版本一致。
- Docker 类构建使用工作树（包含未提交修改），不依赖 `git archive` 或 tag；AUR 的 `makepkg` 构建配方锚定的 tag 树（见 §6）。
- 所有脚本只支持 `amd64`/`x86_64`。

### 安装布局（/opt/apps）

五种包（deb/rpm/aur/appimage/linyaps）统一把实体文件装到 `/opt/apps/cn.org.huansoft.ter-music/files/{bin,share,...}`，`/usr` 下只放 6 条符号链接：

| 包内 `/usr` 路径 | 指向（相对） |
| --- | --- |
| `usr/bin/ter-music` | `../../opt/apps/cn.org.huansoft.ter-music/files/bin/ter-music` |
| `usr/share/applications/ter-music.desktop` | `../../../opt/apps/cn.org.huansoft.ter-music/files/share/applications/ter-music.desktop` |
| `usr/share/icons/hicolor/{32x32,48x48,128x128}/apps/ter-music.png` | `../../../../../../opt/apps/cn.org.huansoft.ter-music/files/share/icons/hicolor/<size>/apps/ter-music.png` |
| `usr/share/icons/hicolor/scalable/apps/ter-music.svg` | `../../../../../../opt/apps/cn.org.huansoft.ter-music/files/share/icons/hicolor/scalable/apps/ter-music.svg` |

- CMake 在**未显式**传 `-DCMAKE_INSTALL_PREFIX` 时默认使用该前缀（Linyaps 规范）；显式传入（如 `/usr`）一律尊重。
- deb：`debian/links` 交给 `dh_link`（绝对源 → 相对链接，卸载只删链接）；rpm：`%install` 用 `ln -sfn`，`%files` 同时拥有实体与 `/usr` 链接；AUR：`package()` 用 `cmake --install` + `ln -sfn`；AppImage：AppDir 内同布局，`AppDir/usr` 全为相对链接；linyaps：原 `${PREFIX}` 即 files/ 布局。
- `scripts/test/package-layout-check.sh` 与 `scripts/test/check-package-identity.sh` 校验五条链的前缀、链接目标、模型常量与“`/usr` 无实体文件”一致性。

### 内置消音模型（构建期下载 / 校验 / 注入）

消音模型是构建期注入的数据文件，不从源码编译：

- 缓存：`.tmp/models/UVR_MDXNET_3_9662.onnx`（`TER_MUSIC_MODEL_CACHE_DIR` / `TER_MUSIC_MODEL_URL` 可覆盖，供离线镜像或测试）；命中且大小 `29704436` B、SHA-256 `e02220e8…aadc` 才复用。
- 下载：`aria2c` 优先（构建镜像内已装），失败或缺失回退 `curl`/`wget`；写 `${cache}.part.$$`，校验通过后原子改名；坏缓存先丢弃，下载内容错误（大小或 SHA-256 不符）拒绝且不留 `.part`；网络失败给出可读错误并返回非 0；`flock` 串行化并发构建。
- 注入：`cmake -DTER_MUSIC_BUNDLED_MODEL=<onnx>`；CMake 再次校验存在性、大小与整文件 SHA-256，不符直接 `FATAL_ERROR`，通过后安装为 `<prefix>/share/ter-music/models/uvr-mdxnet-3-9662.onnx`（重命名为小写），并安装 `resources/models/NOTICE.md`。
- `scripts/build/build-{deb,rpm,appimage,linyaps}.sh` 四条链均先 `tm_ensure_model`；`debian/rules`（env 优先 → 源码树 `.tm-bundled-model/` → 源包根/上级目录同名文件，仅 `clean` 免检，缺模型 `$(error)`）、rpm spec（在 `%prep` 调 `tm_stage_bundled_model` 构建期注入，见 §3）、AUR 的 `PKGBUILD`（`source` + `sha256sums`）、`build-appimage.sh`、`linglong/linglong.yaml.in` 各自传参。
- 未注入时 CMake 只 WARNING、不装占位模型：源码构建的 `make install` 产物不含模型，运行期提示“内置模型缺失”并播原声。
- `*.onnx` 与 `/.tmp/models/` 均在 `.gitignore`；`aria2` 只在构建镜像里，不新增运行时依赖。
- DEB 源码包会包含 staging 里的 `.tm-bundled-model/`（体积约 +28 MB），无外部缓存也能重建；RPM 的 EL 中立 src.rpm 不含 `.onnx`，模型改在 `%prep` 构建期下载 + 校验后注入（见 §3）。
- OBS（§11）不跑本仓库构建脚本，且**两种取源方式都要让模型落到 `SOURCES/`**：① 直接上传源包（本次交付即此：源包只有 `.dsc`、`.orig.tar.xz`、`.debian.tar.xz` 与模型文件，OBS 包上没有 `_service`）；② 或用 OBS 服务端保存的 `_service`（`git_deb_tar` + `download_url` + `verify_file`）现场展开，模型以 `_service:download_url:UVR_MDXNET_3_9662.onnx` 出现，OBS 落盘时去掉 `_service:<svc>:` 前缀。两种方式下模型都只在**展开后的源目录**里，**不在** `.dsc` 的 `.orig.tar.xz` / `.debian.tar.xz` 里；obs-build 把源目录全量复制到 `/usr/src/packages/SOURCES/`（`build:877` / `build:1905-1909`），而 `debian/rules` 在 `BUILD/` 里执行（`$(CURDIR)`），所以模型候选必须包含 `$(CURDIR)/../SOURCES/`，否则构建目标直接 `$(error)`。改 git 里的 `_service` 不会同步到 OBS（服务端副本），操作见 §11.1/§11.4。不要改成 `debian/rules` 构建期下载：Debian Policy §4.9 禁止 required targets 联网，OBS 的 chroot 只有 `file:///.build.binaries`，也没有外网。

### ONNX Runtime 静态库（官方包内置消音）

模型虽随包内置，但 Debian 10/11/12 与 EL7–10 都没有 `libonnxruntime`，不静态化就会“装得上、卖点用不了”。因此官方包（DEB、EL7–10 RPM、AppImage）把 ONNX Runtime **静态链接**进 `ter-music`：

- 构建（宿主执行一次）：`./scripts/build/build-onnxruntime-static.sh`（幂等；`--force` 重建、`--clean` 清理、`--flavor debian10` 降级）。源码取 Debian pool 的 `onnxruntime 1.21.0+dfsg`，在 `centos:7` + `devtoolset-11`（gcc 11.2.1）里构建 PIC 静态库，符号上限 **GLIBC_2.17**。
- 产物缓存：`.cache/tools/onnxruntime-static/` 下的 `libonnxruntime.a`、`cxx/libstdc++.a`、`PROVENANCE.txt`、`deps-manifest.txt`、`build.log`（不进 git）。ORT 是 C++，`cxx/libstdc++.a` 只参与链接、不进 `DT_NEEDED`。
- 镜像接入：`Dockerfile.debian10` 与 `Dockerfile.rpm` 把两份归档 `COPY` 到 `/usr/local/lib/onnxruntime-static/`；一键脚本 `launch-auto-build.sh` 在四类构建循环开始前，只要选中 deb/rpm/appimage 中任一种就集中预构建一次（`--ensure`，linyaps-only 跳过），三类共享，首次干净构建只编一遍、不再每类各编一次。单独调用 `build-{deb,rpm,appimage}.sh` 时仍由 `docker-build.sh`（`--ensure`）在镜像需要且产物缺失/无效时按需跑上面的脚本，此时通常只是校验/缓存命中。
- CMake：`-DTER_MUSIC_ONNXRUNTIME_STATIC=AUTO|ON|OFF`（默认 AUTO：静态库存在就静态链接，否则与旧行为完全一致），静态时向源码注入 `-DTER_MUSIC_ONNXRUNTIME_STATIC=1`。源码构建/开发机没有静态库时保持运行期 `dlopen` 路径。
- 验收断言：官方包内 `readelf -d ter-music` 无 `libonnxruntime`、`readelf -V` 最高符号不超过 `GLIBC_2.17`，并在无系统运行库的容器里跑一次真实分离。
- FFmpeg：构建镜像同时启用 FLAC encoder/muxer（`--enable-encoder="flac,pcm_s16le" --enable-muxer="flac,wav"`）。内置消音需要把 `segNNN.inst/soft.flac` 写入会话缓存，缺这两项会在写段时失败。

## 2. DEB（Debian 10 容器）

```bash
./scripts/build/build-deb.sh -v 26.4.1.0
```

选项：

| 选项 | 说明 |
| --- | --- |
| `-v, --version VERSION` | 必填 |
| `-a, --arch ARCH` | 仅 `amd64` |
| `-k, --keep-temp` | 保留 `.tmp/deb` |
| `--with-source` | 额外产出 `.dsc`、`.orig.tar.gz`、`.debian.tar.xz` |
| `--with-debuginfo` | 额外产出 `-dbgsym` deb |
| `--rebuild-image` | 强制重建 Debian 10 镜像 |
| `--no-cache` | `docker build` 不使用缓存 |

产物：

- 二进制：`build/deb/amd64/cn.org.huansoft.ter-music_<V>-1_amd64.deb`
- 源码：`build/deb/source/`（仅 `--with-source`）
- 调试：`build/deb/amd64/*-dbgsym_*.deb`（仅 `--with-debuginfo`）

安装布局：实体在 `/opt/apps/cn.org.huansoft.ter-music/files`，`/usr` 仅 `debian/links` 的 6 条相对链接；模型由 `debian/rules` 经 `TER_MUSIC_BUNDLED_MODEL`（env 优先 → 源码树 `.tm-bundled-model/` → 源包根/上级目录同名文件，仅 `clean` 免检）注入并装入 `share/ter-music/models/`，缺模型直接 `$(error)` 拒绝出坏包。`build-deb.sh` 在 `dpkg-buildpackage` 后额外用 `dpkg-deb -c` 与解包断言校验 opt 实体、`/usr` 全链接、模型大小/SHA-256、NOTICE/lang/help/layouts。

### 跨发行版兼容

- 在 Debian 10（glibc 2.28）中构建，覆盖 Debian 10/11/12/13 与 Ubuntu 20.04/22.04/24.04/26.04。
- 仅 FFmpeg 静态；ncurses、libcurl、libpng、libjpeg、libdbus、sqlite、zlib 动态链接。
- **libxml2 不链接，也不静态**：`util/xml_compat.c` 在运行期依次尝试 `libxml2.so.2`、`libxml2.so.16`，因此同一份二进制可同时用于旧版和新版发行版。
- 因为不再有 `libxml2` 的 `DT_NEEDED`，DEB 显式依赖 `libxml2 | libxml2-16`：
  - Debian 10–13、Ubuntu 20.04–24.04 使用 `libxml2`；
  - Ubuntu 26.04 使用 `libxml2-16`。
- `libjpeg`、`libpng`、`libcurl` 的包名差异仍由 `debian/rules` 的 `A | B` 备选处理（同一个 soname、不同包名）。

验证：

```bash
dpkg-deb -f build/deb/amd64/*.deb Depends | grep 'libxml2 | libxml2-16'
readelf -d <解包后的 usr/bin/ter-music> | grep NEEDED   # 不应出现 libxml2/libav*
TER_MUSIC_XML_DEBUG=1 ter-music help 2>&1 | grep libxml2
```

最后一条在 Ubuntu 26.04 上应显示 `libxml2.so.16`，在 Debian 10 上应显示 `libxml2.so.2`。

## 3. RPM（EL7/8/9/10 容器）

```bash
./scripts/build/build-rpm.sh -v 26.4.1.0
```

选项：

| 选项 | 说明 |
| --- | --- |
| `-v, --version VERSION` | 必填 |
| `-a, --arch ARCH` | 仅 `x86_64` |
| `--el LIST` | `7,8,9,10` 或 `all`，默认 `all` |
| `-k, --keep-temp` | 保留 `.tmp/rpm` |
| `--with-source` | 额外产出一份 EL 中立 `.src.rpm`（`build/rpm/source/`） |
| `--with-debuginfo` | 额外产出 `-debuginfo` / `-debugsource` rpm |
| `--rebuild-image` | 强制重建对应 EL 镜像 |
| `--no-cache` | `docker build` 不使用缓存 |

为什么每个 EL 一个包：

- EL7 的 ncursesw 是 `libncursesw.so.5`、libpng 是 `libpng15.so.15`；
- EL8/9/10 是 `libncursesw.so.6`、`libpng16.so.16`。
- 在“仅 FFmpeg 静态”的前提下，一个 RPM 无法可靠覆盖四代 EL，因此在对应 EL 容器里分别构建。二进制包按 EL 区分；源码包例外——只有一份 EL 中立 `.src.rpm`，不按 EL 分目录。

产物：

- 二进制：`build/rpm/el<N>/x86_64/cn.org.huansoft.ter-music-<V>-1.el<N>.x86_64.rpm`
- 源码：`build/rpm/source/*.src.rpm`（仅 `--with-source`，一份 EL 中立包，可在 EL7/8/9/10 上分别重建）
- 调试：`build/rpm/el<N>/x86_64/*-debuginfo-*.rpm`、`*-debugsource-*.rpm`（仅 `--with-debuginfo`）

安装布局：同 §1，`%install` 建 6 条相对链接，`%files` 同时收录 `/opt/apps/.../files` 实体与 `/usr` 链接。源码 tarball / src.rpm 不含 `.onnx`：spec 在 `%prep` 复用 `scripts/build/common.sh` 的 `tm_stage_bundled_model`（内含 `tm_ensure_model` 的大小 + SHA-256 校验）构建期下载/注入 `./.tm-bundled-model`，`%build` 传 `-DTER_MUSIC_BUNDLED_MODEL`，CMake 再校验一次；缺文件或校验失败即失败。`build-rpm.sh` 把自己的已校验缓存经 `_tm_model_cache` 宏传给 `%prep`。产出后用 `rpm -qpl` / `rpm -qp --queryformat` 断言 opt 实体、6 个 `/usr` 路径、模型大小与 `/usr/bin/ter-music` 必须是符号链接。

spec 位于 `rpm/cn.org.huansoft.ter-music.spec`。libxml2 同样由运行期 `dlopen` 加载，因此 spec 显式声明 `Requires: libxml2`。

EL 中立 src.rpm 用 `rpmbuild -bs --define 'dist %{nil}'` 单独生成，二进制 RPM 恒用 `-bb`，`--with-source` 不会改写二进制构建；中立包只由第一个目标 EL 容器产出一次。src.rpm 的 cpio 内保留原 spec 的 `%if 0%{?rhel}` 分支与 `Release: 1%{?dist}`（spec 副本里的兜底 `_version` 已钉死为本次版本），因此在各 EL 上 `rpmbuild --rebuild <src.rpm>` 会按目标系统重新展开 EL7 的 `cmake3`/devtoolset-11 与 EL8+ 的 `cmake`，`dist` 与 NVR 也随目标 EL 生成。

**实证（EL7/8/9/10 四容器实跑，VERSION=26.4.1.0；证据留存 `/tmp/tm-rpm-evidence/` 与 `/tmp/tm-rpm-evidence/rebuild/`）：** `--with-source` 在 EL7 容器以 `-bs --define 'dist %{nil}'` 生成唯一一份 `cn.org.huansoft.ter-music-26.4.1.0-1.src.rpm`（文件名无 `.elN`）；`rpm2cpio … | cpio -t` 只见 spec + Source0 tarball，锚定匹配确认 src.rpm 及其 tarball 内均无 `.onnx` / `.tm-bundled-model`。该中立 src.rpm 全程不传 `--define _version`，直接在 EL7/8/9/10 四容器 `rpmbuild --rebuild` 均 exit 0，主包 Release 实测展开为 `1.el7`/`1.el8`/`1.el9`/`1.el10`；EL7 构建日志为 `cmake3` + `-DCMAKE_C_COMPILER=/opt/rh/devtoolset-11/root/usr/bin/gcc`，EL8/9/10 均为 `cmake`、无 devtoolset。重建产物解包实测模型大小 `29704436` B、SHA-256 `e02220e80d8253f4c2209f8924298b2b686bbdf2868b788ff5500fb9bd94aadc`，`/opt/apps/cn.org.huansoft.ter-music/files` 布局 13 条必需路径与 6 条相对软链（1×`/usr/bin`、1×`/usr/share/applications`、4×icons，均相对、无绝对目标）齐全。重建时模型经挂载缓存 `/workspace/.tmp/models` 离线提供，无网络下载。

注意：src.rpm 不含模型，`--rebuild`（包括 Koji/Copr 等无网络 buildroot）需在 `%prep` 阶段联网从官方 URL 下载模型，或预置默认缓存；`_tm_model_cache` 命令行宏不会写进 src.rpm，外部重建不继承，但下载后同样经过大小 + SHA-256 校验。**未实证／外部系统限制：** Koji/Copr 类构建系统会比对源 SRPM 的 Release 与重建产物的 NVR，可能拒绝这份 `dist` 留空、Release 未内嵌 `.elN` 的中立 src.rpm；本轮仅在本地 EL7/8/9/10 容器实测重建，未做 Koji/Copr 投递或构建实测，接入此类系统时须另行按其规则处理。

## 4. AppImage（Debian 10 容器）

```bash
./scripts/build/build-appimage.sh -v 26.4.1.0
```

- 在 Debian 10（glibc 2.28）中构建，产物为 `build/appimage/x86_64/ter-music-<V>-x86_64.AppImage`。
- 内部布局与安装包一致：`AppDir/opt/apps/cn.org.huansoft.ter-music/files/...` 为实体，`AppDir/usr/{bin,share/applications,share/icons}` 全部是相对链接（`AppDir/usr` 无实体文件）；`AppRun` 从 `${HERE}/opt/apps/cn.org.huansoft.ter-music/files/bin/ter-music` 启动。
- 仅 FFmpeg 静态；其余动态库（包括 `libxml2.so.2` 及其依赖）复制进 `files/lib`，二进制以 `$ORIGIN/../lib` 的 RPATH 查找，`AppRun` 同时设置 `LD_LIBRARY_PATH`，因此运行期 `dlopen("libxml2.so.2")` 优先命中包内副本。
- `AppRun` 另设 `XDG_DATA_HOME="${FILES}/share"`，使内置消音模型经只读回退命中包内 `files/share/ter-music/models/`；同时把用户原来的 `XDG_DATA_HOME`（或 `$HOME/.local/share`）追加进 `XDG_DATA_DIRS`，保持既有的数据目录查找行为。AppImage 场景下 `$XDG_DATA_HOME/ter-music` 里的旧用户模型不再被读取（包内模型优先）。
- 镜像内工具链固定为：`/opt/appimagetool/squashfs-root/usr/bin/appimagetool` 与 `/opt/appimagetool/runtime-x86_64`；两者都由 `docker-build.sh` 从宿主缓存 `COPY` 进镜像，容器内不再联网下载。
- 不再支持从 RPM 转换；portable 包已移除。

运行：

```bash
chmod +x build/appimage/x86_64/ter-music-*.AppImage
./build/appimage/x86_64/ter-music-*.AppImage --version
```

## 5. Linyaps（宿主原生，UAB + layer）

> 本次 26.4.1.0 发布缓发 UAB/layer；本节构建链原样保留，待 deepin/linglong 发行源落实 linyaps-box 2.3.6（2026-11-27 发布，tag 2.3.6 = 31ddf04）后补发。

```bash
./scripts/build/build-linyaps.sh -v 26.4.1.0
```

前置条件：

- 宿主已安装 `ll-builder`、`ll-box`、`ll-cli`，且 `ll-builder --version` 与 `ll-cli --version` 匹配；
- `cmake`、`make`、`python3`；
- 首次构建会拉取 base/runtime，缓存在 `~/.cache/linglong-builder`。

选项：

| 选项 | 说明 |
| --- | --- |
| `-v, --version VERSION` | 必填 |
| `-a, --arch ARCH` | 仅 `x86_64` |
| `-k, --keep-temp` | 保留 `.tmp/linyaps-temp` |
| `-o, --offline` | 强制离线 |
| `-r, --refresh` | 强制刷新 base/runtime |

产物（**两者都必须成功**）：

- `build/linyaps/x86_64/cn.org.huansoft.ter-music_<V>_x86_64.uab`
- `build/linyaps/x86_64/*_binary.layer`

`linglong/linglong.yaml.in` 是模板；脚本会复制到 `.tmp` 工作目录、替换 `@VERSION@`/`@ARCH@` 后再调用 `ll-builder`。UAB 导出后会校验 `.note.uab.sig`。模型经 staging 源码树的 `bundled-model/` 注入（`ll-builder` 只拷贝源码目录，宿主绝对路径在构建容器内不可见）；`linglong.yaml.in` 在 `make install` 后自检 `share/ter-music/models/` 的模型、NOTICE、大小与 SHA-256，`build-linyaps.sh` 断言日志出现该自检通过标记。

安装/验证：

```bash
ll-cli install build/linyaps/x86_64/*.uab
ll-cli install build/linyaps/x86_64/*.layer
ll-cli run cn.org.huansoft.ter-music -- ter-music version
```

> layer 格式在上游文档中标注为已弃用，但按本项目要求仍作为正式产物保留。

## 6. AUR（Arch 容器验收，tag 锚定，不投递）

配方在 Arch 环境（容器或宿主）中以普通用户 `makepkg` 构建验收；`launch-auto-build.sh` 没有 AUR 目标：

```bash
makepkg
```

- `PKGBUILD` 的 `source` 是 `ter-music::git+<repo>#tag=v$pkgver`：源码固定为发布 tag（不可移动），配方永远构建该 tag 的代码，而不是工作树或任意 commit。升 `pkgver` 前 tag 必须已存在；发布顺序是「先打并推 tag → 再合入 `pkgver` 升版与 `.SRCINFO` → 最后创建并发布 Release」。
- `source` 另有模型官方 URL 与 `sha256sums`（`makepkg` 会下载并校验）；`build()` 传 `-DTER_MUSIC_BUNDLED_MODEL="$srcdir/$_model"`，`package()` 装 opt 实体 + 6 条相对链接。
- 本地验收可把校验过的缓存文件预置到 `makepkg` 的 `SRCDEST` 复用（`makepkg` 仍按 `sha256sums` 再校验一次）。
- 构建后检查仓库 `.SRCINFO` 与 `makepkg --printsrcinfo` 是否逐字节一致，不一致即失败；`scripts/test/check-package-identity.sh` 同时断言配方无 `_commit`、`.SRCINFO` 的 tag 与 `pkgver` 一致。
- CI 的 `aur (makepkg)` 作业在 `archlinux:latest` 中先确认远端 tag 存在，再构建 tag 树并断言版本、`.SRCINFO` 与模型校验值；它在 PR 上也运行，但构建的是已发布 tag，不验证未发布代码。
- 本轮**不投递 AUR**；每次发布由 `release-aur` 把 `PKGBUILD` 与 `.SRCINFO` 附到同一 GitHub Release（见 §9.5）。

产物：`makepkg` 在配方目录生成的 `cn.org.huansoft.ter-music-<V>-1-x86_64.pkg.tar.zst`。

## 7. Docker 镜像与镜像源

| 基础镜像 | 用途 | 源 |
| --- | --- | --- |
| `debian:10` | DEB + AppImage | 阿里 `debian-archive`（归档） |
| `centos:7` | RPM EL7 | 阿里 `centos-vault/7.9.2009` + 阿里 EPEL 7 + 阿里 SCLo（归档） |
| `rockylinux:8/9/10` | RPM EL8/9/10 | USTC `rocky` |
| `archlinux:latest` | AUR 验收（CI 的 `aur (makepkg)` 作业与宿主直接拉取官方镜像，无专用 Dockerfile；配方见 `PKGBUILD`） | Docker Hub 官方 |
| `ubuntu:26.04` | 仅验收 | USTC `ubuntu` |

宿主缓存统一放在 `.cache/`，多个镜像并行构建时同一份资源只下载一次（`flock` 串行下载，校验通过后原子替换）：

| 缓存 | 用途 | 来源 |
| --- | --- | --- |
| `.cache/sources/ffmpeg-8.1.2.tar.gz` | 所有镜像共用 | `ffmpeg.org` |
| `.cache/tools/appimagetool-x86_64.AppImage` | AppImage 打包工具 | GitHub `AppImage/appimagetool` latest |
| `.cache/sources/squashfs-tools-4.7.5.tar.gz` | 镜像内编译 `mksquashfs`（Debian 10 自带的 4.3 不支持 `-mkfs-time`） | GitHub `plougher/squashfs-tools` |
| `.cache/tools/runtime-x86_64` | AppImage type2 runtime | GitHub `AppImage/type2-runtime` latest |
| `.cache/tools/onnxruntime-static/` | 官方包静态链接的 ONNX Runtime（内置消音） | Debian pool `onnxruntime 1.21.0+dfsg` 源码，`build-onnxruntime-static.sh` 构建 |

镜像构建只 `COPY` 上述已校验文件，容器内不再联网下载；只有 `--rebuild-image` 才会重建镜像层。AppImage 固定用 `--comp zstd`：新版 type2 runtime 只内建 zlib/zstd 解压支持，用 xz 打包会解包失败。

两个 Docker 镜像（`Dockerfile.debian10`/`.rpm`）都安装 `aria2` 作为构建期模型下载器；EL8+ 的 aria2 位于 EPEL，先装 `epel-release` 再装 aria2，失败仅告警并由 `tm_ensure_model` 回退 `curl`（镜像里已显式安装 curl）。`aria2` 不是运行时依赖。

## 8. 构建依赖

Docker 类构建只要求宿主机有可用的 Docker：

- DEB：Debian 10 / glibc 2.28，FFmpeg 8.1.2 静态 + ONNX Runtime 1.21 静态（GLIBC_2.17 上限）；
- RPM：EL7 使用 cmake3 + devtoolset-11，EL8/9/10 使用发行版 cmake；ONNX Runtime 静态库与 DEB 同源；
- AppImage：复用 Debian 10 镜像，镜像内已带 appimagetool、squashfs-tools 4.7.5 与 type2 runtime；
- AUR：Arch 镜像内带 base-devel、ffmpeg、ncurses、libxml2 等。

Linyaps 不使用 Docker，要求宿主玲珑工具链。

构建期模型下载另需 `aria2` 或 `curl`/`wget`（宿主直跑打包脚本时）；Docker 类构建已在镜像内备好，缺失时 `tm_ensure_model` 自动回退。

构建依赖里有两点与远程音乐源直接相关：

- **libcurl 是硬依赖**：`CMakeLists.txt` 用 `pkg_check_modules(LIBCURL libcurl)` 检测，缺失时以 `FATAL_ERROR` 终止，不能靠关闭远程功能绕过；Debian/RPM 的 `Build-Depends`/`BuildRequires` 已声明 `libcurl4-openssl-dev`/`libcurl-devel`，Arch 的 `depends` 已含 `curl`。
- **SMB 依赖运行期的外部程序 `smbclient`**（Samba 客户端），libcurl 的 SMB 实现未被使用。打包元数据只作可选/推荐声明：DEB `Recommends: smbclient`、Arch `optdepends`、RPM（非 RHEL7）`Recommends`；Linyaps 清单没有“可选依赖”字段，因此由应用在缺少 `smbclient` 时给出“安装 Samba 客户端”的可操作提示。缺 `smbclient` 不影响构建，只影响 SMB 连接。

## 9. 测试

### 9.1 单元测试

```bash
./scripts/test/run-unit-tests.sh                 # 全部
./scripts/test/run-unit-tests.sh test_remote_url test_remote_listing test_remote_cache
TM_UNIT_STRICT=1 ./scripts/test/run-unit-tests.sh
```

- 远程功能有三组单测：`test_remote_url`（URL 解析/构造/编解码/脱敏）、`test_remote_listing`（FTP MLSD/LIST、WebDAV 命名空间、HTML autoindex、SMB 列格式、路径归一）、`test_remote_cache`（`.part`→rename、缓存命中、LRC、取消/重试、淘汰保护集、线程竞态）。
- 外观功能有两组单测：`test_appearance`（OSC 11 应答解析、COLORFGBG 回退、WCAG 亮度分类与模式→变体、出厂/亮色表与“显式自定义不改写”、7 个内置预设的亮/暗互异性与 8/16/256 色量化、`data/layouts/layouts.json` 暗色值防漂移）与 `test_appearance_terminal`（按终端覆盖文件的 round-trip、非法条目与损坏 JSON、只读版本、原子写）。
- 某些单测需要本机未安装的开发头/库（libavcodec、ncursesw、libxml2）；这类**环境**编译失败输出 `SKIP`，不算测试失败。默认退出码 `0` = 全过或只有环境 SKIP，`1` = 有真实失败；CI 完整环境请设 `TM_UNIT_STRICT=1`，此时 SKIP 也按失败处理。

### 9.2 远程端到端测试

```bash
./scripts/test/remote-frontend-e2e.sh --bin build/ter-music
./scripts/test/remote-frontend-e2e.sh --bin build/ter-music --keep   # 保留工作目录与日志
```

前置工具：`python3`（含 `pyftpdlib`，FTP 夹具需要；可 `pip install pyftpdlib`）、`gdbus`、`dbus-run-session`、`openssl`、`curl`。音频夹具由 python `wave` 生成，**不需要 ffmpeg**。

脚本行为：

- 在私有 `dbus-run-session` 内先以 `daemon foreground` 起核心，再用 pty 驱动 TUI；这样与 Linyaps 容器一致（容器内 TUI 不能自行 fork 脱离的核心），也不会误连宿主上正在播放的实例。
- 本地回环夹具覆盖 HTTP、WebDAV、FTP、TLS/自签名 CA、401 认证、慢速下载、空目录与超过 200 首的截断目录；SMB 用遵循 Samba `process_command_string()` 语义的假 `smbclient`（断言命令注入不执行、密码不进 argv），SFTP 用黑洞监听器验证 known_hosts 缺失时 fail-closed。
- 断言核心队列里的路径全部是缓存中的本地路径、缓存无 `.part`、无残留进程；失败时保留日志并给出可复现命令。
- 退出码：`0` 全部断言通过，`1` 有断言失败，`2` 环境不满足（缺工具/构建产物），不会把环境问题伪装成产品失败。
- 真实 Samba/SFTP 服务端不在默认夹具内：SMB 只验证命令构造与安全语义（脚本注释保留了接入真实 `smbd` 的说明，当前默认运行的仍是假客户端）；SFTP 只验证 fail-closed 保护；FTPS 验证 TLS 握手，数据通道未覆盖。

### 9.3 外观端到端测试

```bash
# 外观模式、OSC 11 应答与回退链、焦点重探、输入安全、deepin-terminal 适配器
TERM=xterm-256color script -qefc \
  "python3 scripts/test/appearance-pty-e2e.py --bin build/ter-music" /dev/null

# XDG desktop portal 的 color-scheme 与 SettingChanged 跟随
dbus-run-session -- script -qefc \
  "python3 scripts/test/appearance-xdg-pty-e2e.py --bin build/ter-music" /dev/null
```

- 两个脚本都用 pty 驱动 TUI；`appearance-pty-e2e.py` 在 stdin 不是终端时会自行 `SKIP`，所以在无终端的 CI/脚本环境中要用 `script`（或真实终端）包一层。`--only 场景名` 只跑一个场景。
- 每个场景使用独立的临时 `HOME`/`XDG_CONFIG_HOME`/`XDG_CACHE_HOME`，不触碰真实用户配置；非 XDG 场景以 `--frontend=local` 启动，不依赖 D-Bus。
- `appearance-xdg-pty-e2e.py` 需在 `dbus-run-session` 内运行；脚本自己启动私有 dbus-daemon 与 `fake-xdg-portal.py` 提供 `org.freedesktop.portal.Settings`，不需要系统 portal。如果宿主当前的 D-Bus 会话里有真实 XDG portal 干扰回退场景，可在运行非 XDG 用例前 `env -u DBUS_SESSION_BUS_ADDRESS`。
- 前置工具：`python3`（仅标准库）、`dbus-daemon`/`dbus-run-session`、util-linux 的 `script`。

### 9.4 打包布局与模型检查

```bash
./scripts/test/package-layout-check.sh
TM_LAYOUT_STATIC_ONLY=1 ./scripts/test/package-layout-check.sh   # 无构建工具时仅静态
./scripts/test/check-package-identity.sh
```

- `package-layout-check.sh`：静态断言五条链的 `/opt/apps` 前缀、`/usr` 链接、模型常量与 `-DTER_MUSIC_BUNDLED_MODEL` 接线；本机有 CMake 时再从零 configure/build、`DESTDIR` 安装、按 `debian/links` 建链、`dpkg-deb` 组装/解包断言，并验证 `tm_ensure_model` 的缓存/下载/坏文件分支。
- `check-package-identity.sh`：应用 ID 与版本跨包一致，以及五条链前缀、链接目标、`common.sh`/`CMakeLists.txt`/NOTICE 模型常量一致、`*.onnx` 未进 git、aria2 不是运行时依赖。
- 需要 docker / `dpkg-buildpackage`(dh) / `rpmbuild` / `makepkg` / `ll-builder` / `mksquashfs` 的**真实包构建**不在该脚本内；`TM_LAYOUT_STATIC_ONLY=1` 会明确打印“未执行本地构建/DESTDIR 安装，不代表构建通过”。

## 9.5 CI 门禁（GitHub Actions）

`.github/workflows/ci.yml` 是发布门禁的唯一来源。作业分工：

| 作业 | 覆盖内容 | 门禁 |
| --- | --- | --- |
| `build (ubuntu/fedora/arch)` | 三发行版编译 + `--help`/CLI 冒烟；Ubuntu 额外跑 daemon/D-Bus 与 PTY 启动冒烟 | required |
| `strict-warnings` | Ubuntu 上 `-Wall -Wextra` 全量告警编译；`-Werror` 仅作用于 6 类真缺陷（隐式函数声明、隐式 int、指针类型不兼容、int 转换、return-type、format-security） | required |
| `build (no D-Bus)` | 屏蔽 `dbus-1.pc` 后从零 configure/build，保证 `!HAVE_DBUS` 分支可编译 | required |
| `shellcheck` | `scripts/build/*.sh`、`scripts/docker/*.sh`、`scripts/test/*.sh`（`-S warning`；SC1111 是全角引号排版误报） | required |
| `gates` | 纯度/配置归属/包身份/i18n/C 字符串字面量门禁、`TM_UNIT_STRICT=1` 单测、打包布局静态断言 | required |
| `e2e` | PTY 端到端：生命周期、配置迁移、D-Bus/RPC、断线重连、远程前端、大曲库、外观/选择器/键位 | required |
| `karaoke (real model)` | 真实模型全量 karaoke e2e（换源/分段/模型） | required |
| `aur (makepkg)` | 在已发布 tag 树上 `makepkg`，断言版本、`.SRCINFO` 与模型校验值 | required |
| `required-checks` | 汇总以上全部必需作业；分支保护只认它 | 汇总 |

`strict-warnings` 不是全量 `-Werror`：它保留 `-Wall -Wextra` 全量告警，但只把 6 类真缺陷提升为错误——`implicit-function-declaration`、`implicit-int`、`incompatible-pointer-types`、`int-conversion`、`return-type`、`format-security`。存量约 264 条告警（约 100 个文件，多为 `missing-braces`、`stringop-truncation` 等风格类）不在本次发布范围，一次性清零不现实。旧写法把 `-DCMAKE_C_FLAGS="-Wall -Wextra -Werror"` 拆在两行 plain scalar 里，YAML 折叠后 `\` 与续行粘成单个参数，CMake 实际拿到空的 `CMAKE_C_FLAGS`，门禁从未真正生效。本地复现全量告警计数：

```bash
cmake -B /tmp/w -S . -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS="-Wall -Wextra"
cmake --build /tmp/w -j4 2>&1 | grep -c "warning:"
```

CI 中同样可从 `strict-warnings` 作业的 Build 步骤日志直接看到全部告警（`-Werror` 只对其中的 6 类判红）；后续另开任务逐批收敛，再评估恢复全量 `-Werror`。

`e2e` 曾因托管 runner 的非交互 shell 没有 `TERM` 而红：ncurses `initscr()` 初始化失败，核心未启动，`--attach-only`/`show --json` 断言随之失败。根因修复在 `scripts/test/lifecycle-driver.py` 与 `scripts/test/offline-reconnect-e2e.sh`（缺 `TERM` 时补 `xterm-256color`），不是放宽门禁。

### 无 D-Bus 构建

D-Bus 在 CMake 里由 `pkg_check_modules(DBUS dbus-1)` 探测，找不到时 `HAVE_DBUS` 不定义，portal/MPRIS 走 stub 分支。CI 的做法：

1. 把系统 pkg-config 目录（`/usr/lib/x86_64-linux-gnu/pkgconfig`、`/usr/share/pkgconfig`）里除 `dbus-1.pc` 外的 `.pc` 全部软链到 `/tmp/pc-nodbus`；
2. 用 `PKG_CONFIG_LIBDIR=/tmp/pc-nodbus`（并清空 `PKG_CONFIG_PATH`）配置构建，让 `pkg_check_modules` 找不到 `dbus-1`；
3. 用 `compile_commands.json` 断言没有 `-DHAVE_DBUS`，再完整构建 + `--help` 冒烟；
   configure 额外加 `-DCMAKE_C_FLAGS="-Werror=implicit-function-declaration"`，
   这样 GCC 13（Ubuntu 24.04）也会和 GCC 14（Debian 13）一样，把“原型落在
   `HAVE_DBUS` guard 内、无 D-Bus 分支却在调用”的隐式声明直接判红。

本机复现：

```bash
mkdir -p /tmp/pc-nodbus
for d in /usr/lib/x86_64-linux-gnu/pkgconfig /usr/share/pkgconfig; do
    for f in "$d"/*.pc; do
        [ "$(basename "$f")" = dbus-1.pc ] && continue
        ln -sf "$f" /tmp/pc-nodbus/
    done
done
env -u PKG_CONFIG_PATH PKG_CONFIG_LIBDIR=/tmp/pc-nodbus \
    cmake -B build-no-dbus -DCMAKE_BUILD_TYPE=Release \
          -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
          -DCMAKE_C_FLAGS="-Werror=implicit-function-declaration"
cmake --build build-no-dbus -j2
```

### CI 里的卡拉OK素材与运行库

- **模型**：`UVR_MDXNET_3_9662.onnx` 不进 git；CI 从项目 README 记录的 URL 下载，并强制校验大小 `29,704,436 B` 与 SHA-256 `e02220e8…aadc`，校验失败即红。
- **推理运行库**：官方 GitHub release 资产已 404，CI 改用 Debian trixie 的 `libonnxruntime1.21_1.21.0+dfsg-1_amd64.deb`（`soname` 为 `libonnxruntime.so.1.21`，应用的 `dlopen` 依次尝试 `.so.1.21`/`.so.1`/`.so`），并解包它动态依赖的 `libonnx1t64`、`libprotobuf32t64`、`libpthreadpool0`、`libcpuinfo0`、`libre2-11`、`libxnnpack0.20241108`、`libabsl20240722` 到 `/usr/local/lib` 后 `ldconfig`。这些库只要求 `glibc <= 2.38`，Ubuntu 24.04 runner 满足；`ldd` 出现 `not found` 即红。
- **曲目素材**：托管 runner 没有音乐文件，CI 用 `ffmpeg` 合成 150 秒立体声夹具（80 Hz 低音 + 440 Hz 中置占位 + 左右不同侧向音）并附 `.lrc`，作为 `karaoke-model-e2e.sh`/`karaoke-segments-e2e.sh` 的 `--track`。夹具必须 `-sample_fmt s16`（16-bit FLAC）：v1 整曲缓存校验要求 16-bit，24-bit 夹具会把“v1 命中”断言假红。内置模型先于 configure 下载并 `-DTER_MUSIC_BUNDLED_MODEL` 注入，`karaoke-model-e2e.sh` 用 `TERMUSIC_BUNDLE_BUILD=build` 真跑“cmake --install 树里模型大小+SHA256 命中”的断言。
- **虚拟声卡**：托管 runner 没有 `/dev/snd`，CI 启动 PulseAudio null sink 作为输出设备（`XDG_RUNTIME_DIR` 经 `GITHUB_ENV` 传给后续步骤）；否则核心的 `audio_backend=0`（AUTO）选不到后端，播放位置不会推进。
- **单元测试**：`gates` 作业设 `TM_UNIT_STRICT=1`，环境缺依赖导致的 `SKIP` 按失败处理；开发包缺一不可。
- **打包布局**：`gates` 用 `TM_LAYOUT_STATIC_ONLY=1` 跑 `package-layout-check.sh`（静态只读，不构建、不装 DESTDIR）。

`appearance-pty-e2e.py` 需要 stdin 是终端，CI 用 `script -qefc …` 包一层；`appearance-xdg-pty-e2e.py` 再套 `dbus-run-session`（脚本自带私有 `fake-xdg-portal.py`，不依赖系统 portal）。该脚本里“适配器失效回退不冻结输入”的 pty 时延断言（<0.10s 增量）对调度敏感：CI 用 `TERMUSIC_E2E_STRICT_LATENCY=0` 显式 SKIP 该条、其余 portal 行为断言照常执行，本机不设该变量时仍会跑时延断言。

### 未接入 CI 的测试与原因

- `audit-build-artifacts.sh`：审计 build/ 下**已构建的** DEB/RPM/AppImage/Linyaps/AUR 产物。CI 不构建软件包，五个目标只会全部 `[SKIP]`，接入不会产生门禁信号；它在发布机重建成产物后执行。
- `alsa-backend-e2e.sh`：托管 runner 没有 `/dev/snd`，脚本按设计整体 `SKIP` 并退出 0。CI 保留该步骤以验证“无设备 → 可读 SKIP、不伪装通过”的契约；真实 ALSA 断言（暂停不写设备、位置不推进等）需在带声卡的发布机上跑。
- `pipewire-*`/`perf-check --report` 等包含环境依赖或只记录实测值的步骤保持原策略：缺依赖时明确 SKIP，共享 runner 的抖动值不作阈值判定。

### 发布类工作流

Release 创建并发布后，两个工作流在 `release: published` 上追加资产，也都支持 `workflow_dispatch`（`tag` 输入可空，空时回退到最新 Release 的 tag）：

- `cd-freedesktop`（`ubuntu-latest`，动态链接）：checkout 该 tag，以 `-DSTATIC_LINKING=OFF -DTER_MUSIC_ONNXRUNTIME_STATIC=OFF` 构建，断言两项 CMakeCache 为 OFF、`ldd` 的六个 FFmpeg 库为动态、`ter-music version` 含该 tag；产出 `dist/ter-music-<tag>-freedesktop-x86_64.tar.gz`（内含 `ter-music`、`LICENSE`、`README.md`）并 `gh release upload --clobber`。构建失败则工作流红、不产生资产。
- `release-aur`（`archlinux:latest`，默认分支）：断言 `pkgver` 等于 tag 去 `v`、`source` 为 `#tag=v$pkgver` 且无 `#commit=`、远端 tag 存在；重新生成 `.SRCINFO` 并与仓库版本 diff，再把 `PKGBUILD` 与 `.SRCINFO` 上传到同一 Release。默认分支的配方版本与 tag 不一致时直接失败，不会上传错版本。

两者默认由 `release: published` 触发，也可用 `workflow_dispatch` 对同一 tag 手动补跑（资产都在 Release 创建之后追加），因此发布顺序是「构建 → 验收 → 打 tag → 合入升版 → 创建并发布 Release → 确认 18 个构建资产 + 2 个配方资产 + 1 个 freedesktop 资产（异步）」。v26.4.1.0 实际为 19 个（18 个构建产物 + 1 个 CD 生成的 freedesktop 包），`release-aur` 自下一个 Release 起生效。

## 10. 故障排除

- **`libxml2 runtime not found`**：运行期既没有 `libxml2.so.2` 也没有 `libxml2.so.16`。安装对应发行版的 `libxml2`/`libxml2-16`。
- **`libxml2 (...) missing symbol ...`**：运行库版本与项目使用的 API 不匹配；把完整报错保留下来，便于定位 ABI 差异。
- **DEB 源码包失败**：检查 `.orig.tar.gz` 是否为 `<pkg>_<V>.orig.tar.gz`，且不包含 `debian/`。
- **RPM debuginfo 为空**：确认 EL7 的 `debugedit` 可用；build-rpm 会以 `RelWithDebInfo` + `$RPM_OPT_FLAGS` 构建。
- **Linyaps UAB 签名校验失败**：`ll-builder` 版本过旧或缺少 `cn.org.linyaps.builder.utils ≥ 0.0.4.0`；脚本会直接失败，不会再用 layer 降级掩盖。
- **镜像源超时/404**：构建会打印具体 URL；归档镜像（Debian 10、EL7）使用阿里归档源属预期。
- **AppImage 工具下载失败（`curl: (56)` / `Failed to download runtime file`）**：GitHub 不通或宿主缓存缺失。可手工把 `runtime-x86_64` 放进 `.cache/tools/`、把 `squashfs-tools-4.7.5.tar.gz` 放进 `.cache/sources/` 后重试。
- **AppImage 解包失败（`--appimage-extract` 返回 1）**：runtime 不认该压缩算法；构建脚本已固定 `--comp zstd`，不要改回 xz。
- **模型下载失败 / 校验失败**：`tm_ensure_model` 会打印 URL 与期望的大小/SHA-256；网络不通可手工把 `UVR_MDXNET_3_9662.onnx` 放进 `.tmp/models/` 后重试，坏文件会先被丢弃。`-DTER_MUSIC_BUNDLED_MODEL` 指向的文件不符时 CMake 直接 `FATAL_ERROR`，不会产出缺模型或带坏模型的包。
- **EL7 报 `CURLOPT_XFERINFOFUNCTION` 未声明 / ncurses 字段缺失**：源码已按 libcurl < 7.32、ncurses 5.x 做条件编译兼容；报错说明构建用的不是最新源码。
- **OBS 构建失败**：先查 §11.7 排错表。典型：`找不到内置模型`（模型不在 `SOURCES/`，或 rules 缺 `../SOURCES/` 候选）；`have choice for libncursesw5-dev | libncurses-dev`（项目 prjconf `Prefer: libncurses-dev`）；`unwanted binary file: debian/onnxruntime/...`（源树里放了软链，或 `*.so` 实体没改名 `.so.1.21` 且没列进 `debian/source/include-binaries`）；`STATIC_LINKING=ON` 找不到静态 FFmpeg（仅本地静态链会出现：确认镜像 `/usr/local` 有静态库、`build-deb.sh` 已导出 static-ffmpeg profile）；loong64 构建 4 秒失败 `chroot: failed to run command 'dpkg'`（worker init 缓存损坏，不是包内问题）。

## 11. OBS 构建（obs22.odata.cc）

OBS 实例 `https://obs22.odata.cc` 上的 `home:Admin:app/ter-music` 是**独立的社区构建路径**，与 §0–§6 的发布链互不影响，也不是官方发布渠道。2026-12-05 的实际交付中，非 amd64 三个目标格已经在演练项目 `home:yxzl666xx` 构建成功（Deepin_25/aarch64、Deepin_25/loong64、Deepin_23/loong64），产物与校验记录在交付目录的 `debs-2026-12-05/MANIFEST.md`（交付时随桌面目录提供，不在仓库内）；`uos1070/aarch64` 被上游 DoD 下载阻塞，未出包。本节只写已在 OBS 上实测过的机制与当前状态，未验证的内容单独标注。

### 11.1 OBS 如何取源，模型为什么必须从 `SOURCES/` 取

OBS 的源有两种给法，本次交付用的是第二种：

1. **服务端 `_service` 现场生成**：OBS 包上保存一份 `_service`（`git_deb_tar` 拉代码，`obs-service-download_url` + `obs-service-verify_file` 取并校验模型）。模型以 `_service:download_url:UVR_MDXNET_3_9662.onnx` 的形式出现在**展开后的源包**里。注意 `_service` 是 OBS 服务端的副本，改 git 仓库里的 `_service` 不会同步过去。
2. **直接上传源码包**（本次交付，源 rev34 只有 4 个文件）：`cn.org.huansoft.ter-music_26.4.1.0-1.dsc`、`.orig.tar.xz`、`.debian.tar.xz`，外加把 `UVR_MDXNET_3_9662.onnx` 作为**普通文件**上传到同一个 OBS 包。源包里没有 `_service`。

两种方式下模型的落点相同：

- 提交/展开后，OBS 把源目录的**全部文件**复制进构建根的 `/usr/src/packages/SOURCES/`（obs-build `build:877`、`build:1905-1909`），并去掉 `_service:<service>:` 前缀（所以 `_service` 方式落盘也是裸名 `UVR_MDXNET_3_9662.onnx`）；
- `dpkg-source -x` 只把 `.dsc` 里的 `.orig.tar.xz` / `.debian.tar.xz` 解到 `/usr/src/packages/BUILD/`（即 `debian/rules` 的 `$(CURDIR)`）；**`.dsc` 的 `Files:` 不列模型，模型不会进 `BUILD/`**；
- 因此 `debian/rules` 的模型候选必须包含 `$(CURDIR)/../SOURCES/$(TER_MUSIC_MODEL_FILE)`。仓库现版依次查找：显式 `TER_MUSIC_BUNDLED_MODEL` → `.tm-bundled-model/` → `$(CURDIR)/` → `$(CURDIR)/../SOURCES/` → `$(CURDIR)/../SOURCES/_service:download_url:` → `$(CURDIR)/../`；`override_dh_auto_configure` 找不到时 `test -f` 失败并提示查找规则与 `TER_MUSIC_BUNDLED_MODEL`，不会静默产出坏包。

实测证据（Deepin_23/x86_64 构建日志）：

- `-DTER_MUSIC_BUNDLED_MODEL=/usr/src/packages/BUILD/../SOURCES/UVR_MDXNET_3_9662.onnx`
- `-- Bundled karaoke model: … sha256=e02220e80d8253f4c2209f8924298b2b686bbdf2868b788ff5500fb9bd94aadc`

**不要改成构建期下载**：Debian Policy §4.9 禁止 required targets 联网，OBS 的构建 chroot 只有 `file:///.build.binaries`，无外网；`build/.tm-bundled-model` 之类的构建期缓存/下载方案在 OBS 上必然失败。

### 11.2 依赖：ncurses、FFmpeg、ONNX Runtime

#### ncurses：`libncursesw5-dev | libncurses-dev`

uos1070 的仓库里 `libncurses-dev` 与 `libncursesw5-dev` 同时存在且相互提供/同版本，备选写法可能让依赖求解器报：

```
have choice for libncursesw5-dev | libncurses-dev: libncurses-dev libncursesw5-dev
```

处理方式：

- **仓库保留备选写法**（Debian 10 官方镜像只装 `libncurses-dev` 时也能解析；本地 `build-deb.sh` 实测可构建）；
- **OBS 侧**：项目 prjconf 加 `Prefer: libncurses-dev`。本次实测项目 prjconf 同时保留 `Prefer: make`，用于消除 `dpkg-dev` 传递引入的 `make`/`make-guile` 歧义。

#### FFmpeg：OBS 用发行版动态，发布链用镜像内静态（构建 profile 切换）

`debian/control` 的六个 FFmpeg 开发包带构建 profile 守卫：

```
libavcodec-dev <!pkg.cn.org.huansoft.ter-music.static-ffmpeg>,
libavfilter-dev <!pkg.cn.org.huansoft.ter-music.static-ffmpeg>,
…（avformat/avutil/swresample/swscale 同理）
```

`debian/rules` 据此决定 `-DSTATIC_LINKING`：

```make
TM_STATIC_FFMPEG := $(if $(filter pkg.cn.org.huansoft.ter-music.static-ffmpeg,$(DEB_BUILD_PROFILES)),ON,OFF)
```

- **OBS（不带该 profile，本次交付实测）**：OBS 按 `Build-Depends` 用 dpkg/apt 自动安装发行版 `libav*-dev`（Deepin_25/23 为 FFmpeg 7:6.1.5、uos1070 为 4.4.2），`-DSTATIC_LINKING=OFF`，产物的 `NEEDED` 是系统 `libav*`，运行时由目标系统提供。**不要在 OBS 上自建 `ffmpeg-static`**：自建包不能随仓库发布，还会引入 DoD/依赖解析等额外基础设施问题（2026-12-04 实测走过这段弯路）。
- **官方发布链（`scripts/build/build-deb.sh`，Dockerfile.debian10 镜像）**：脚本导出 `DEB_BUILD_PROFILES=…pkg.cn.org.huansoft.ter-music.static-ffmpeg`，上述守卫失效 → CMake 用镜像内 `/usr/local` 的 FFmpeg 8.1.2 静态库，`-DSTATIC_LINKING=ON`；rules 在 profile 下把 `/usr/local/lib/pkgconfig`、ORT 的 `.pc` 前置到 `PKG_CONFIG_PATH`。2026-12-05 在宿主 docker 实测 `build-deb.sh` exit 0，产物无 `libav*` 的 `NEEDED`。

两种模式共用同一份 `debian/control` 与 `debian/rules`，靠 `DEB_BUILD_PROFILES` 切换，**不再混写 `ffmpeg-static` 依赖**。

#### ONNX Runtime：本地静态、OBS 动态回退、deb 自带运行库

发行版不提供可静态链接的 ORT：Deepin_25 的 `libonnxruntime-dev` 只有头文件/`.pc` 与运行时 `libonnxruntime1.21`，没有 `libonnxruntime.a`；uos1070 连运行库都没有。因此：

- **本地发布链**：镜像内 `/usr/local/lib/onnxruntime-static/libonnxruntime.a` 存在，CMake 默认 `TER_MUSIC_ONNXRUNTIME_STATIC=AUTO` 自动静态链接（`debian/rules` **不再**传 `OFF`），二进制自包含；
- **OBS**：没有静态库，AUTO 退回运行期 `dlopen`（`karaoke_model.c` 候选链 `.so.1.21` → `.so.1` → `.so`）；deb 按架构自带动态运行库；
- payload 放在 `debian/onnxruntime/<DEB_HOST_ARCH>/`（本次只有 `arm64`；amd64 走静态，loong64 暂无）；
- `override_dh_auto_install` 把它装到 `/usr/lib/<DEB_HOST_MULTIARCH>/`，补齐 dlopen 候补链软链；缺 payload 的架构打印一行说明后跳过——**deb 照常构建安装，只是卡拉OK消音不可用，不影响播放**；
- payload 的来源、版本与 SHA-256 见 `debian/onnxruntime/README.md` 与交付清单。

三个已经踩过、会直接导致源包构建失败的坑（写在这里省下一次排查）：

1. **目录名必须是 `DEB_HOST_ARCH`**：aarch64 的 `DEB_HOST_ARCH` 是 `arm64`；写成 `aarch64` 时 `override_dh_auto_install` 找不到 payload，日志只有一句“无自带 ONNX Runtime 运行库，跳过”，包能成功但功能缺失（OBS 实测）。
2. **源树里只能放实体文件，不能放软链**：OBS 在 `dh_auto_configure` 前后会跑 `dpkg-source -b`，软链会被判成 `unwanted binary file: debian/onnxruntime/...` 直接失败。软链必须由 `override_dh_auto_install` 在安装阶段创建。
3. **名为 `*.so` 的实体会被 dpkg-source 默认 tar-ignore 静默丢弃**（即使写进 `debian/source/include-binaries` 也不进 `debian.tar.xz`）。实体必须改名 `libonnxruntime.so.1.21` 并列入 `debian/source/include-binaries`；安装时再按架构建 `.so`/`.so.1` 软链。

### 11.3 权限边界（2026-12-04/05 实测）

| 操作 | 需要什么权限 | 实测结果 |
| --- | --- | --- |
| 改 `ter-music` 包内文件、上传 dsc/orig/debian.tar.xz/模型、`?cmd=runservice` | 该包的 maintainer | ✅ yxzl666xx 是 `ter-music` 包 maintainer |
| 触发单包构建 `POST /build/<prj>/<repo>/<arch>/<pkg>?cmd=rebuild` | 项目 maintainer | ❌ 非项目 maintainer：403 `execute_cmd_no_permission`（“Upload of binaries is only permitted for administrators”） |
| 在项目下**新建包**（如 `ffmpeg-static`） | 项目 maintainer | ❌ 实测 `PUT /source/home:Admin:app/<newpkg>/_meta` → 403 `update_project_not_authorized` |
| 改项目 meta：repo path、架构开关、prjconf（`Prefer:`/`Preinstall:`） | 项目 maintainer | ❌ 需 Admin 账号 |
| 删除包内 `_service`、改 OBS 侧 `_service` | 该包的 maintainer | ✅ 有包内写权限即可 |

结论：**新建依赖包、改仓库 path/架构、改 prjconf 必须由项目管理员（Admin）执行**；包级 maintainer 只能改已有包的内容并靠源包提交触发构建。

### 11.4 上传、触发与结果判定

直接上传（等价于 `osc` 的提交，纯 HTTP）：

```bash
P=home:Admin:app; K=ter-music
for f in *.dsc *.orig.tar.* *.debian.tar.* UVR_MDXNET_3_9662.onnx; do
  curl -fsS --netrc-file ~/.netrc -T "$f" "https://obs22.odata.cc/source/$P/$K/$f"
done
curl -fsS --netrc-file ~/.netrc -X POST "https://obs22.odata.cc/source/$P/$K?cmd=commit"
```

判定构建结果时注意：

- `_result` 的**外层** `code="published"` 可能只是历史产物，必须看 `<status package="…" code="…">` 内层与日志时间；
- 大日志不要整份拉：HTTP Range 不被支持，用 `?start=<字节偏移>&end=<结束偏移>` 切片（`start` 超出文件大小时返回 400 `start out of range`）；
- 构建 `scheduled` 长期不动通常是 worker 排队（某架构只有一台 worker），`blocked` 是依赖未解析，`downloading N dod packages` 是 DoD 拉包停滞。

### 11.5 验证清单（装包前后都能查）

```bash
dpkg-deb -I pkg.deb            # Architecture / Version / Depends 合理，无 onnxruntime-static
dpkg-deb -c pkg.deb | grep -E 'libonnxruntime|\.onnx|bin/ter-music'
# 模型：29,704,436 B，sha256 e02220e80d8253f4c2209f8924298b2b686bbdf2868b788ff5500fb9bd94aadc
readelf -d …/bin/ter-music | grep NEEDED   # OBS 包：系统 libav*、无 libonnxruntime；发布链包：无 libav*、无 libonnxruntime
./ter-music --version                       # ter-music v26.4.1.0
```

已交付的三份 deb（aarch64/loong64）的 sha256、模型哈希与断言见交付目录的 `debs-2026-12-05/MANIFEST.md`（不在仓库内）。

### 11.6 对本地构建链的影响

- `debian/control`、`debian/rules` 的改动由构建 profile 切换，**官方发布链的产物形态不变**：`scripts/build/build-deb.sh` 仍 `tm_ensure_model` → 导出 `TER_MUSIC_BUNDLED_MODEL` → staging `.tm-bundled-model/`；脚本新增一行导出 `DEB_BUILD_PROFILES=…pkg.cn.org.huansoft.ter-music.static-ffmpeg`，让 `debian/control` 的 FFmpeg 守卫失效、CMake 用镜像内 `/usr/local` 静态库。
- 2026-12-05 在宿主 docker 用现有 `ter-music-debian10` 镜像重跑 `build-deb.sh`（`-v 26.4.1.0` 与 `--with-source` 两轮）均 exit 0：产物 `cn.org.huansoft.ter-music_26.4.1.0-1_amd64.deb` 34,644,224 B，`NEEDED` 无 `libav*`/`libonnxruntime`，`-DTER_MUSIC_ONNXRUNTIME_STATIC=1`，模型 SHA-256 正确，`--version` 输出 `ter-music v26.4.1.0`。
- OBS 侧不带 profile，`libav*-dev` 由 OBS 的 dpkg/apt 自动安装；仓库不用再出现 `ffmpeg-static` 之类自建依赖。
### 11.7 排错

| 现象 | 处理 |
| --- | --- |
| `内置模型文件不存在` / `找不到内置模型` | 确认模型在 OBS 源目录顶层（直接上传）或 `_service` 展开成功；`override_dh_auto_configure` 的 `test -f` 会打印查找规则与 `TER_MUSIC_BUNDLED_MODEL`。不要改成构建期下载。 |
| `have choice`（ncurses 依赖歧义） | 仓库侧改单名 `libncurses-dev`；或项目 prjconf `Prefer: libncurses-dev`。 |
| `have choice for make needed by dpkg-dev: make make-guile` | 项目 prjconf `Prefer: make`（uos1070/Deepin 都适用）。 |
| `unwanted binary file: debian/onnxruntime/...` | 源树里别放软链；实体改名 `.so.1.21` 并列进 `debian/source/include-binaries`。 |
| 包构建成功但卡拉OK不可用（日志“无自带 ONNX Runtime 运行库，跳过”） | payload 目录名不是 `DEB_HOST_ARCH`（aarch64→`arm64`）；或该架构（loong64）尚无 payload。 |
| `STATIC_LINKING=ON 但找不到静态库 libav*.a` | 只应出现在本地静态链：确认镜像内 `/usr/local/lib/libav*.a` 存在、`build-deb.sh` 已导出 `pkg.cn.org.huansoft.ter-music.static-ffmpeg` profile（rules 才会把 `/usr/local/lib/pkgconfig` 前置到 `PKG_CONFIG_PATH`）。OBS 侧不应出现：没有该 profile 时用发行版 `libav*-dev` 动态链接。 |
| loong64 构建 4 秒失败：`chroot: failed to run command 'dpkg'` | 该 worker 的 init 缓存损坏（初始化日志里没有 `preinstalling`），需管理员清 build root；不是包内问题。 |
| `blocked — downloading N dod packages`（uos1070） | 上游 `pools.uniontech.com` 不可达（公共 DNS NXDOMAIN，DoD 自 2026-04-21 未成功拉包），需管理员补可达镜像或换源。 |
| 上传后仍用旧的 `_service:git_deb_tar:…dsc` | OBS 包里还留着 `_service`；删除它并确认源目录只剩 dsc/tarball/模型。 |

完整报错：`have choice for libncursesw5-dev | libncurses-dev: libncurses-dev libncursesw5-dev`。

### 11.8 未决问题

1. `uos1070/aarch64` 仍被 DoD 下载阻塞（`pools.uniontech.com` 公共 DNS NXDOMAIN，DoD 缓存自 2026-04-21 起未再更新），需实例管理员或上游修复。
2. `loong64` 只有一台 worker（`localhost.localdomain:loong64`），与其他项目排队共享；长时间 `scheduled` 不等于失败。
3. 交付源包（rev34）与仓库 `debian/` 现已对齐：`control` 逐字节相同；`rules` 仅多一段 `TM_STATIC_FFMPEG=ON` 时才生效的 `PKG_CONFIG_PATH` 导出（OBS 不带该 profile，不触发）；payload 同为 `debian/onnxruntime/arm64/libonnxruntime.so.1.21`。本地静态链由 `build-deb.sh` 的 profile 导出恢复。
