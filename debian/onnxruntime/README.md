# 内置 ONNX Runtime 运行库（OBS 动态回退）

两条构建路径共用 CMake 的 `TER_MUSIC_ONNXRUNTIME_STATIC=AUTO`（默认）：

- **官方发布链（`scripts/build/*.sh`，Debian 10 Docker 镜像）**：镜像内
  `/usr/local/lib/onnxruntime-static/libonnxruntime.a` 存在，CMake 自动静态链接，
  二进制自包含，不需要本目录（见 `scripts/docker/Dockerfile.debian10:99-137`）。
- **OBS**：发行版仓库没有 `libonnxruntime`（Debian/Deepin/UOS 均无），CMake 退回
  运行期 `dlopen`；`src/cn.org.huansoft.ter-music/audio/karaoke_model.c` 依次尝试
  `libonnxruntime.so.1.21` → `libonnxruntime.so.1` → `libonnxruntime.so`。
  为了让目标机也能用内置消音，`debian/rules` 的 `override_dh_auto_install` 会把
  本目录下与 `DEB_HOST_ARCH` 匹配的运行库装进 deb 的
  `/usr/lib/$(DEB_HOST_MULTIARCH)/`，`ldconfig` 后 `dlopen` 即可命中。

`debian/rules` 不再给 CMake 传 `-DTER_MUSIC_ONNXRUNTIME_STATIC=OFF`：本地静态链
必须有 ORT 静态库，OBS 侧有没有 payload 都不影响构建。

## payload 布局

```
debian/onnxruntime/<DEB_HOST_ARCH>/
    libonnxruntime.so.1.21       # 实体；SONAME/文件名按下面规则补齐
```

- `<DEB_HOST_ARCH>` 必须与 `dpkg-architecture -qDEB_HOST_ARCH` 一致：aarch64 目标机
  是 `arm64`，loong64 是 `loong64`。**写成 `aarch64` 会找不到 payload 而静默跳过**
  （OBS 实测）。
- 当前只登记 `arm64`（ONNX Runtime 官方 1.21.0 glibc2.28 运行库，大小 18,959,424 B，
  SHA-256 见 `../docs/` 中的交付清单）。amd64 走静态链接，不需要 payload；
  loong64 暂无可用运行库，构建会自动跳过（消音不可用，不影响播放）。

> **实体为什么命名 `libonnxruntime.so.1.21`**：`dpkg-source` 默认 `tar-ignore` 会
> 静默丢弃所有 `*.so`（即使写进 `debian/source/include-binaries`），源包里会只剩
> 悬空软链。因此实体一律用带版本号的 `.so.1.21`，安装时再补 `libonnxruntime.so`
>、`libonnxruntime.so.1` 两个相对软链。二进制 payload 必须同时登记在
> `debian/source/include-binaries`，否则 OBS 源包不带它。

## 当前 payload

| 架构 | 文件 | 大小 | SHA-256 | 来源 |
| --- | --- | --- | --- | --- |
| arm64 | `debian/onnxruntime/arm64/libonnxruntime.so.1.21` | 18,959,424 B | `a3fb1a61dbe7627c151dc75561784d5554a7610e9d9fd0c92878b803a5f5ee75` | ONNX Runtime 1.21.0，官方 `onnxruntime-linux-aarch64-glibc2_28` Release 构建（`lib/libonnxruntime.so`），经 `hf-mirror.com` 的 `csukuangfj/onnxruntime-libs` 镜像取得；SONAME `libonnxruntime.so`，要求 GLIBC_2.27 / GLIBCXX_3.4.22 / CXXABI_1.3.11 |

> amd64 不需要 payload（静态链接）；loong64 暂无可用运行库，构建时自动跳过。

## 维护

替换/新增 payload 时：

1. 文件放入 `debian/onnxruntime/<DEB_HOST_ARCH>/libonnxruntime.so.1.21`；
2. 在 `debian/source/include-binaries` 追加对应路径；
3. 记录来源、版本与 SHA-256（发布清单与 `docs/RELEASE.md`）。
