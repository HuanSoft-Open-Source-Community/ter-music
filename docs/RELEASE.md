# Ter-Music 发布与验收流程

本流程只使用仓库内的打包系统。Docker 类打包脚本的版本号由 `-v/--version` 指定（必填），不读取 git tag，
也不自动探测 `types.h`；AUR 的 `makepkg` 例外，配方以 `#tag=v$pkgver` 从发布 tag 取源码。
默认产出源码包与调试包；不需要时传入 `--without-source` / `--without-debuginfo` 关闭。

## 〇、本次发布决定（26.4.1.0）

| 项 | 决定 |
| --- | --- |
| 版本 | 应用 `26.4.1.0`（`APP_VERSION` = `v26.4.1.0`），包版本 `26.4.1.0-1` |
| tag 名 | `v26.4.1.0`（annotated；打在 `master` 的发布合并提交 `a30e367` 上，不可移动；AUR 配方以它锚定源码） |
| 发布产物 | 18 个构建产物（1 DEB、1 dbgsym、3 Debian 源码文件、4 RPM、1 个 EL 中立 src.rpm、4 debuginfo、3 debugsource、1 AppImage）；发布后 `release-aur` 追加 `PKGBUILD`/`.SRCINFO`，`cd-freedesktop` 异步追加 freedesktop tar.gz。**但 v26.4.1.0 发布于 `release-aur` 上线之前，该版本实际为 19 个资产（18 个构建产物 + 1 个 CD 生成的 freedesktop 包），`release-aur` 自下一个 Release 起才附 `PKGBUILD`/`.SRCINFO`** |
| UAB / layer | **本次缓发**：上游 linyaps-box 2.3.6 已于 2026-11-27 发布并含 PR #295 修复，但 deepin/linglong 发行源尚未落实，待其落实后再发布（ll-box ≤ 2.3.5 冷启动重放问题） |
| AUR | 配方以 `#tag=v$pkgver` 锚定发布 tag，本轮只做本地验收，**不投递**；Release 附 `PKGBUILD` 与 `.SRCINFO` |
| GitHub Release | 人工创建并发布（自动创建 Release 的 workflow 已于 2026-08-17 移除）；发布后 `cd-freedesktop` 与 `release-aur` 追加资产 |
| 合并 | `testing` 与 `master` 通过 PR + Create a merge commit 同步，保留合并痕迹 |
| 执行人 | 文档：docs-release；构建：build-release；独立验收：verifier；提交/tag/Release：captain 按人工确认执行 |

发布顺序固定为：**代码与文档收口 → 提交 → 全矩阵重建 → 独立验收 → 打 annotated tag →
合入 tag 锚定的 AUR 配方（`pkgver` + `.SRCINFO`）→ 创建并发布 GitHub Release →
确认资产（18 个构建产物 + 2 个配方资产 + 1 个 freedesktop 资产，异步；v26.4.1.0 实际 19 个，`release-aur` 自下一个 Release 起生效）→（可选）AUR 投递**。
任何一步失败都停在上一步，不得用旧产物补位。

## 一、准备版本

```bash
./scripts/build/launch-auto-build.sh -v 26.4.1.0 -t deb,rpm,appimage
```

- 版本格式为 `<yy>.<q>.<x>.<y>`（年、季、线、修正）；三段会自动补 `.0`，也接受 `v` 前缀。
- 二进制 `APP_VERSION` 由 CMake 的 `-DTER_MUSIC_VERSION=<V>` 注入，与包版本一致。
- `types.h`、`CMakeLists.txt`、`PKGBUILD pkgver`、`debian/changelog` 顶部、RPM spec 默认
  `_version` 保持同一个开发默认值；打包时以 `-v` 为准，构建脚本会在临时副本里重写
  `debian/changelog` 与 `PKGBUILD` 的版本。
- `PKGBUILD` 的 `source` 是 `#tag=v$pkgver`：打 tag 必须先于 `pkgver` 升版与 `.SRCINFO` 合入，升版后要能在远端解析到该 tag。
- 本次发布**不构建 UAB**：`launch-auto-build.sh` 的默认类型仍含 `linyaps`，发布构建请显式传
  `-t deb,rpm,appimage`；`build-linyaps.sh` 保留在仓库中，留待 deepin/linglong 发行源落实 linyaps-box 2.3.6 后使用。

## 二、默认产物

| 类型 | 数量 | 路径 |
| --- | --- | --- |
| DEB | 1 | `build/deb/amd64/cn.org.huansoft.ter-music_<V>-1_amd64.deb` |
| RPM | 4 | `build/rpm/el7\|8\|9\|10/x86_64/cn.org.huansoft.ter-music-<V>-1.el<N>.x86_64.rpm` |
| AppImage | 1 | `build/appimage/x86_64/ter-music-<V>-x86_64.AppImage` |
| AUR | 1（本地验收，不上传） | `makepkg` 输出目录下的 `cn.org.huansoft.ter-music-<V>-1-x86_64.pkg.tar.zst` |
| ~~Linyaps UAB~~ | 0 | 本次缓发，不在 `build/release/` 清单内 |
| ~~Linyaps layer~~ | 0 | 本次缓发，不在 `build/release/` 清单内 |

deb/rpm/appimage（以及构建 linyaps 时的 UAB/layer）产物同时复制到 `build/release/`；AUR 包由 `makepkg` 自行输出，不进入该目录。Release 上传的是 `build/release/` 中除 uab/layer 外的 18 个文件。

- DEB 在 Debian 10（glibc 2.28）中构建，覆盖 Debian 10/11/12/13 与 Ubuntu
  20.04/22.04/24.04/26.04。
- 仅 FFmpeg 静态；构建镜像已启用 FFmpeg 的 FLAC encoder/muxer（内置消音写 `.flac` 分段必需，缺了会在写段时失败）。
- libxml2 不链接，由 `util/xml_compat.c` 在运行期 `dlopen` `.so.2`/`.so.16`。
- RPM 每个 EL 一个：EL7 的 ncursesw/libpng soname 与 EL8+ 不同，单包无法在仅 FFmpeg 静态下
  可靠覆盖。
- AppImage 自带 `libxml2.so.2` 及其依赖。
- AUR 在 Arch 容器内 `makepkg` + `pacman -U` 安装验收，本轮不投递；Release 附 `PKGBUILD`/`.SRCINFO`。
- Debian 源码包若在 OBS 上构建，模型有两种给法：与 `.dsc` 一起作为普通文件上传，或由 OBS 服务端 `_service`（`obs-service-download_url` + `obs-service-verify_file`）展开；两种方式下 OBS 都把源目录复制进构建根 `SOURCES/`，而 `.dsc` 本身不含模型，因此 `debian/rules` 需有 `$(CURDIR)/../SOURCES/` 候选（机制与实测见 `docs/BUILD_GUIDE.md` §11）。Debian Policy §4.9 禁止构建期联网。
- 所有包统一安装到 `/opt/apps/cn.org.huansoft.ter-music/files`，`/usr` 下只有符号链接
  （`/usr/bin/ter-music`、desktop 与 4 个图标）；AppImage 内部同布局，`AppDir/usr` 全为相对
  链接。
- 所有包都内置消音模型 `share/ter-music/models/uvr-mdxnet-3-9662.onnx`（29,704,436 B，
  SHA-256 `e02220e8…aadc`）与 `models/NOTICE.md`；构建期由 `tm_ensure_model` 下载/校验后注入，
  缺模型或坏模型直接失败。DEB 源码包同样自包含（体积约 +28 MB）；RPM 的 EL 中立 src.rpm 不含
  `.onnx`，模型在构建期下载 + 校验后注入，二进制 RPM 仍内置已校验的模型。
- **ONNX Runtime 交付**：发布包（DEB / 4 个 RPM / AppImage）静态链接 ONNX Runtime 1.21（由 Debian
  pool 的 `onnxruntime 1.21.0+dfsg` 源码构建），安装后不依赖系统 `libonnxruntime`，`readelf -d`
  无 `libonnxruntime`；静态库符号上限 GLIBC_2.17（centos:7 + devtoolset-11），同一份库覆盖
  EL7–10 与 Debian 10+；AppImage 内层二进制保持 Debian 10（glibc 2.28）基线。源码构建保留
  运行期 `dlopen` 系统库的兼容路径（AUR 包即此路径，需 `onnxruntime-cpu` optdepends）。

## 三、源码包 / 调试包（默认产出）

一键构建默认产出 DEB/RPM 的源码包与调试包，无需额外选项；不需要时用 `--without-source` / `--without-debuginfo` 关闭：

```bash
# 默认即产出源码包与调试包
./scripts/build/launch-auto-build.sh -v 26.4.1.0

# 不产出源码包
./scripts/build/launch-auto-build.sh -v 26.4.1.0 --without-source

# 不产出调试包
./scripts/build/launch-auto-build.sh -v 26.4.1.0 --without-debuginfo

# 两者都不产出
./scripts/build/launch-auto-build.sh -v 26.4.1.0 --without-source --without-debuginfo
```

| 类型 | DEB | RPM |
| --- | --- | --- |
| 源码包（默认产出） | `build/deb/source/*.dsc`、`*.orig.tar.gz`、`*.debian.tar.xz` | `build/rpm/source/*.src.rpm`（单份 EL 中立，不含 ONNX） |
| 调试包（默认产出） | `build/deb/amd64/*-dbgsym_*.deb` | `build/rpm/el<N>/x86_64/*-debuginfo-*.rpm`、`*-debugsource-*.rpm` |

底层 `build-deb.sh` / `build-rpm.sh` 的选项名仍是 `--with-source` / `--with-debuginfo`（底层默认关闭）；一键脚本默认开启，仅在传入 `--without-*` 时不向下传递。

说明：

- DEB 源码包通过 `dpkg-buildpackage -S` 生成，`.orig.tar.gz` 会排除 `debian/`。
- DEB 调试包由 debhelper 的 `dh_strip` 自动生成；默认用 `noautodbgsym` 抑制，请求时移除。
- RPM 二进制包恒用 `rpmbuild -bb`；EL 中立源码包单独用 `rpmbuild -bs --define 'dist %{nil}'` 生成一份到 `build/rpm/source/`，不按 EL 分目录。spec 副本里的兜底 `_version` 已钉死为本次版本，`dist` 留空，`%if 0%{?rhel}` 与 `Release: 1%{?dist}` 原样保留，各 EL 上 `--rebuild` 时按目标系统重新展开。
- RPM src.rpm 不含 ONNX 模型：`--rebuild` 时 spec `%prep` 调 `tm_stage_bundled_model` 下载 + 大小/SHA-256 校验后注入，CMake 再复核；无网络 buildroot 需预置模型缓存（`_tm_model_cache` 不会写进 src.rpm）。
- **已实证（EL7/8/9/10 四容器实跑，VERSION=26.4.1.0；证据 `/tmp/tm-rpm-evidence/`、`/tmp/tm-rpm-evidence/rebuild/`）：** 中立 src.rpm 唯一一份、文件名无 `.elN`，`rpm2cpio … | cpio -t` 确认 src.rpm 内无 `.onnx`；全程不传 `--define _version` 直接在四容器 `rpmbuild --rebuild` 均 exit 0，主包 Release 实测为 `1.el7`/`1.el8`/`1.el9`/`1.el10`（EL7 为 `cmake3` + devtoolset-11，EL8/9/10 为 `cmake`）；重建产物模型 29,704,436 B、SHA-256 `e02220e80d8253f4c2209f8924298b2b686bbdf2868b788ff5500fb9bd94aadc`，`/opt` 布局与 6 条相对软链齐全。Koji/Copr 类系统会比对源 SRPM Release 与重建产物 NVR、可能拒绝中立 src.rpm，属外部系统限制，本轮未做 Koji/Copr 实测。
- RPM 默认传 `debug_package %{nil}`；请求调试包时不传，并使用 `RelWithDebInfo` + `$RPM_OPT_FLAGS`。
- 这些选项只对 deb/rpm 生效；其他类型会忽略并给出警告。

CI 的 `e2e`、`karaoke (real model)`、`aur (makepkg)` 都是必需门禁，任一红即阻断合并（见 `docs/BUILD_GUIDE.md` §9.5）；发布验收仍以本节矩阵与发布机实跑为准。

## 四、验收矩阵

### 1. DEB

在 Debian 10/11/12/13、Ubuntu 20.04/22.04/24.04/26.04 容器中：

```bash
apt-get install -y /pkg/*.deb
ter-music --help
ter-music version
```

额外断言：

```bash
dpkg-deb -f /pkg/*.deb Depends | grep 'libxml2 | libxml2-16'
readelf -d /opt/apps/cn.org.huansoft.ter-music/files/bin/ter-music | grep NEEDED
# 不应有 libxml2/libav*/libonnxruntime（发布包静态链接 ONNX Runtime）
dpkg-deb -c /pkg/*.deb | grep 'opt/apps/cn.org.huansoft.ter-music/files/bin/ter-music'  # opt 实体
dpkg-deb -c /pkg/*.deb | grep 'usr/bin/ter-music ->'                                    # /usr 仅链接
sha256sum /opt/apps/cn.org.huansoft.ter-music/files/share/ter-music/models/uvr-mdxnet-3-9662.onnx
# 期望 e02220e80d8253f4c2209f8924298b2b686bbdf2868b788ff5500fb9bd94aadc
```

Ubuntu 26.04 上再执行：

```bash
TER_MUSIC_XML_DEBUG=1 ter-music help 2>&1 | grep libxml2.so.16
```

Debian 10 上应显示 `libxml2.so.2`。

### 2. RPM

在 EL7/8/9/10 容器中：

```bash
dnf install -y /pkg/*.rpm
ter-music --help
ter-music version
rpm -qpR /pkg/*.rpm | grep libxml2
rpm -qpR /pkg/*.rpm | grep libav || true    # 不应有 libav*
rpm -qpR /pkg/*.rpm | grep libonnxruntime || true   # 发布包静态链接，不应动态依赖
rpm -qpl /pkg/*.rpm | grep 'opt/apps/cn.org.huansoft.ter-music/files/bin/ter-music'
rpm -qpl /pkg/*.rpm | grep 'usr/bin/ter-music'   # 必须是符号链接
```

### 3. AppImage

在 Debian 10 与 Ubuntu 24.04/26.04 容器中：

```bash
./ter-music-*.AppImage --appimage-extract-and-run --version
./ter-music-*.AppImage --appimage-extract-and-run help >/dev/null
./ter-music-*.AppImage --appimage-extract
# 解包树断言：opt/apps/cn.org.huansoft.ter-music/files/bin/ter-music 为实体，
# usr/bin/ter-music 等为相对链接，files/share/ter-music/models/ 有模型与 NOTICE
```

### 4. AUR（只验收，不投递）

在 Arch 环境（容器或宿主）按仓库 `PKGBUILD` 配方直接构建验收（无专用一键脚本）：

```bash
makepkg
```

成功标准：

- `makepkg` 产出 `.pkg.tar.zst`；
- `pacman -U` 安装成功；
- `ter-music --help` 与 `ter-music version` 通过；
- 仓库 `.SRCINFO` 与 `makepkg --printsrcinfo` 一致；
- `source` 为 `ter-music::git+…#tag=v$pkgver`，配方无 `_commit`，且该 tag 已在远端存在、可解析（升版后不能指向旧 tag）。
- AUR 包由源码构建，走 `dlopen` 路径：容器/宿主机需装 Arch 的 `onnxruntime-cpu`（PKGBUILD 的
  optdepends）才能真实分离；未装时验收应记录"原声 + 可读原因"，不得记作静态交付通过。
- 本版 `v26.4.1.0` 的 Release 不含 `PKGBUILD`/`.SRCINFO`：`release-aur` 在该版本发布之后才上线，自下一个 Release 起生效，不回溯上传；这不影响本节 AUR 验收结论。

### 5. ONNX 真实分离（必测，不是只校验模型文件）

发布验收必须在一个**没有系统 `libonnxruntime`** 的容器里安装官方包，并跑一次真实模型分离；
只 `sha256sum` 模型文件不算通过。可直接复用 `scripts/test/karaoke-segments-e2e.sh`：

```bash
# 至少两处：Debian 10 容器（已安装 DEB，且容器内没有 libonnxruntime）与 centos:7 容器（EL7 RPM）
scripts/test/karaoke-segments-e2e.sh \
  --bin /opt/apps/cn.org.huansoft.ter-music/files/bin/ter-music \
  --model /opt/apps/cn.org.huansoft.ter-music/files/share/ter-music/models/uvr-mdxnet-3-9662.onnx
```

- 该脚本覆盖：会话分段缓存生命周期、首段起播等待、seek 优先、同曲二次播放不重跑模型、
  退出清理、旧版整曲缓存只读优先、预取与 CUE 子曲目守卫；需要 `dbus-run-session`、`python3`、
  `ffmpeg`/`ffprobe`（缺工具时脚本明确 `SKIP`，不得记为 PASS）。
- 另外断言静态交付：

```bash
readelf -d /opt/apps/cn.org.huansoft.ter-music/files/bin/ter-music | grep libonnxruntime \
  && echo '意外：二进制仍动态依赖 ONNX Runtime' || echo 'OK：已静态链接'
ldconfig -p | grep onnxruntime || echo 'OK：容器内没有系统 ONNX Runtime'
```

- EL7–10 也已静态可用：静态库在 centos:7 + devtoolset-11 上构建，符号上限 GLIBC_2.17；验收需
  在 `centos:7` 容器里确认 `readelf` 无 `libonnxruntime`、最高符号为 `GLIBC_2.17` 且真实分离通过。
- 分段 e2e 必须真的写出 `segNNN.inst.flac`/`segNNN.soft.flac`；若写段失败，先查构建镜像是否
  缺 FFmpeg 的 FLAC encoder/muxer（见 `docs/BUILD_GUIDE.md`）。

### 6. 验收矩阵总表

| 目标 | DEB | RPM | AppImage | AUR |
| --- | --- | --- | --- | --- |
| Debian 10/11/12/13、Ubuntu 20.04–26.04 | 安装 + version + libxml2 dlopen 断言 | — | 运行 + 解包断言 | — |
| EL7/8/9/10 | — | 安装 + version + `/usr` 链接 + 静态 ONNX Runtime（`readelf`、GLIBC_2.17）断言 | — | — |
| Arch Linux | — | — | — | `makepkg` + `pacman -U` + version |
| 卡拉 OK 真实分离（至少 Debian 10 + EL7） | `karaoke-segments-e2e.sh` + 无动态 ONNX Runtime + FLAC 分段落盘 | 同左 | 解包后同左 | `dlopen` + `onnxruntime-cpu` |

## 五、发布检查清单

按顺序执行；每项都要留下命令与 exit code。

1. [ ] **口径**：版本 `26.4.1.0`、tag `v26.4.1.0`（annotated，指向 `a30e367`）、UAB 缓发、AUR 不投递（配方 tag 锚定），与 `docs/README.md` / `docs/RELEASE.md` 两处一致。
2. [ ] **文档**（docs-release）：`debian/changelog` 顶部条目、三语 README、`docs/RELEASE.md`、API 文档、`debian/copyright` 完成并与代码事实一致。
3. [ ] **提交**（captain）：按仓库规矩建临时分支提交，经 PR 合入 `testing`；`testing` 与 `master` 通过 PR + Create a merge commit 同步，保留合并痕迹。
4. [ ] **构建**（build-release）：从最终提交执行 `./scripts/build/launch-auto-build.sh -v 26.4.1.0 -t deb,rpm,appimage`（源码包与调试包默认产出）；记录 `build/release/` 清单、大小与 SHA-256。
5. [ ] `scripts/test/check-package-identity.sh` 通过。
6. [ ] `scripts/test/package-layout-check.sh` 通过（无构建工具的机器可用 `TM_LAYOUT_STATIC_ONLY=1` 只跑静态断言，不能替代真实包验收）。
7. [ ] DEB 在 8 个目标发行版完成安装/启动验收；Ubuntu 26.04 显示 `libxml2.so.16`。
8. [ ] RPM 在 EL7/8/9/10 完成安装/启动验收；至少 EL7 额外断言 `readelf` 无 `libonnxruntime` 且最高符号为 `GLIBC_2.17`。
9. [ ] AppImage 在 Debian 10 与 Ubuntu 24.04/26.04 可运行，解包后 `/opt` 为实体、`/usr` 全为链接、模型与 NOTICE 在位。
10. [ ] 卡拉 OK 真实分离在无系统 ONNX Runtime 的容器里通过（至少 Debian 10 与 centos:7 两处；`karaoke-segments-e2e.sh` + 静态链接断言 + FLAC 分段落盘断言）。
11. [ ] AUR 本地验收通过：配方锚定已发布的 `v26.4.1.0`、远端 tag 可解析、`.SRCINFO` 一致；仍不投递。
12. [ ] 独立验收（verifier）出具 `.tmp/verify/REPORT.md`，逐项给出证据；FAIL 项不得进入下一步。
13. [ ] **打 tag**（captain）：在最终发布提交上创建 annotated `v26.4.1.0` 并推送（本轮已打：tag `0d35e0a` → `a30e367`）；tag 是 AUR 配方的锚点，必须先于 `pkgver` 升版。
14. [ ] **创建 GitHub Release**：人工发布，上传 `build/release/` 中除 uab/layer 外的 18 个构建产物；发布后确认 `cd-freedesktop` 异步附上 `ter-music-v26.4.1.0-freedesktop-x86_64.tar.gz`——v26.4.1.0 发布于 `release-aur` 上线之前，该版本为 19 个资产（18 个构建产物 + 1 个 CD 生成的 freedesktop 包），不回溯上传 `PKGBUILD`/`.SRCINFO`；自下一个 Release 起 `release-aur` 会再附上两者（最终 21 个资产）；发布文案基于 `v2.1.0..v26.4.1.0` 的 diff 与 commit。
15. [ ] **AUR 投递**（仅在决定投递时）：升 `pkgver` 并合入 `.SRCINFO`（tag 必须已存在）→ Arch 环境内 `makepkg --printsrcinfo > .SRCINFO` → `makepkg` 完成最后一次本地验收 → 推送 `PKGBUILD`/`.SRCINFO` 到 AUR 仓库。
16. [ ] **收尾**：按版本核对 Release 资产——本次 `v26.4.1.0` 为 19（18 个构建产物 + 1 个 CD 生成的 freedesktop 包，`release-aur` 自下一版起生效故无 `PKGBUILD`/`.SRCINFO`）；自下一版起为 21（另含 2 个配方资产）；且与 `build/release/` 的 18 个构建产物一致；在发布记录中写明版本、tag、资产 SHA-256、UAB 缓发原因与 AUR 状态。

## 六、UAB 缓发说明（本次不发布）

- 现象：ll-box ≤ 2.3.5 的冷启动转发在终端队列满时重放已写字节，把重复输出拼进 TUI。
- 上游：linyaps-box PR #295 已合入 `release/2.3`（merge commit `31ddf04`，2026-11-20）；上游 2.3.6 已于 2026-11-27 发布（tag `2.3.6` = `31ddf04`，即 PR #295 的合并提交），该修复已在上游释出，但上游 `master` 未带上，deepin/linglong 发行源也尚未落实 2.3.6。
- 决定：ter-music 26.4.1.0 不发布 UAB/layer；待发行源落实 2.3.6 后，再按本流程补发
  Linyaps 产物（届时需要 `ll-builder` 环境与 `-t linyaps`）。
- 应用内的容器侧守卫只做损害限制，不改变上述上游结论。

## 七、未来投递 AUR（本轮不执行）

需要投递时，人工执行：

1. 确认 `PKGBUILD` 的 `pkgver` 对应的 annotated tag 已推送且不可移动（`source` 为 `#tag=v$pkgver`）；
2. 在 Arch 容器或本机执行 `makepkg --printsrcinfo > .SRCINFO`；
3. 在 Arch 环境按 `PKGBUILD` 配方运行 `makepkg` 完成最后一次本地验收；
4. 再把 `PKGBUILD`/`.SRCINFO` 推送到 AUR 仓库（Release 已由 `release-aur` 附上同版本两份资产，可直接取用）。

tag 是配方的源码锚点，必须先于 `pkgver` 升版存在；顺序反了时 `makepkg` 与 CI 的 `aur (makepkg)` 作业都会明确失败。
