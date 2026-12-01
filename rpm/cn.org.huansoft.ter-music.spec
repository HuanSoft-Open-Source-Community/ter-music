# ter-music RPM spec
#
# 版本由构建脚本通过 --define "_version <V>" 注入；这里的默认值只用于
# 手工 rpmbuild 的兜底。调试包由 build-rpm.sh 控制：
#   - 默认传 --define "debug_package %%{nil}"，不产 debuginfo/debugsource；
#   - --with-debuginfo 时不传该宏，并传 --define "_tm_build_type RelWithDebInfo"。
#
# 安装布局（与 deb/aur/appimage/linyaps 统一，遵循 Linyaps 目录规范）：
#   - 实体文件：/opt/apps/cn.org.huansoft.ter-music/files/{bin,share,...}
#   - /usr/bin、/usr/share/applications、/usr/share/icons/hicolor 下只放
#     指向 /opt 实体的相对符号链接（可由 rpm 在卸载时安全移除）。
#
# 内置消音模型：源码 tarball / EL 中立 src.rpm 不含 .onnx；%prep 复用
# scripts/build/common.sh 的 tm_stage_bundled_model（内含 tm_ensure_model 的
# 大小 + SHA256 校验）在构建期注入，%build 用 -DTER_MUSIC_BUNDLED_MODEL 传入，
# CMake 再校验一次大小 + SHA256 才安装。build-rpm.sh 通过 _tm_model_cache
# 宏把宿主已校验的缓存目录传给 %prep；外部 --rebuild 不带该宏时回退到默认
# 缓存并从官方 URL 下载，同样经大小 + SHA256 校验。
#
# 版本：这里的默认值只用于手工 rpmbuild；build-rpm.sh 生成 src.rpm 时会把
# SPECS 副本里的兜底版本钉死为实际版本，保证不带 --define 直接 --rebuild 成功。

%{!?_version:%global _version 26.4.1.0}
%{!?_tm_build_type:%global _tm_build_type Release}

%if 0%{?rhel} == 7
%global _tm_cmake cmake3
%global _tm_cmake_cc -DCMAKE_C_COMPILER=/opt/rh/devtoolset-11/root/usr/bin/gcc
%else
%global _tm_cmake cmake
%global _tm_cmake_cc %{nil}
%endif

%global binname ter-music

Name:           cn.org.huansoft.ter-music
Version:        %{_version}
Release:        1%{?dist}
Summary:        A terminal-based music player with ncurses interface
License:        GPL-3.0-only AND MIT
URL:            https://github.com/HuanSoft-Open-Source-Community/ter-music
Source0:        %{name}-%{_version}.tar.gz
ExclusiveArch:  x86_64

# 安装布局与模型路径（在 Name/Version 之后展开，避免宏定义顺序问题）：
#   - 实体：/opt/apps/<name>/files
#   - 模型：rpmbuild 的 BUILD 目录里 staged 的 .tm-bundled-model/
%global tm_prefix /opt/apps/%{name}/files
%global tm_model_file %{_builddir}/%{name}-%{_version}/.tm-bundled-model/UVR_MDXNET_3_9662.onnx

Provides:       ter-music = %{version}-%{release}
Obsoletes:      ter-music < 26.4.1.0

BuildRequires:  gcc, make, pkgconfig
BuildRequires:  ncurses-devel
BuildRequires:  libcurl-devel
BuildRequires:  libpng-devel
BuildRequires:  libjpeg-turbo-devel
BuildRequires:  libxml2-devel
BuildRequires:  dbus-devel
BuildRequires:  sqlite-devel
BuildRequires:  zlib-devel
%if 0%{?rhel} == 7
BuildRequires:  cmake3
%else
BuildRequires:  cmake
%endif

# libxml2 由运行期 dlopen 加载（.so.2 / .so.16），不会由 rpmbuild 从
# ELF NEEDED 自动生成依赖，因此这里显式声明。
Requires:       libxml2
# SMB/CIFS 远程音乐源是可选能力：运行时调用 smbclient（F-06/R-05）。
# RHEL7 的 rpm 不支持弱依赖，故仅在新版本声明 Recommends。
%if 0%{?rhel} != 7
Recommends:     smbclient
%endif

%description
Ter-Music is a lightweight terminal-based music player for Linux systems.
It uses FFmpeg for audio decoding, PulseAudio, PipeWire or ALSA for audio
output, and ncursesw for the text user interface.

%prep
%setup -q -n %{name}-%{_version}

# 构建期注入内置消音模型：源码包里没有 .onnx，这里复用仓库脚本的下载 +
# 大小/SHA256 校验链路（tm_ensure_model），把通过校验的模型复制进
# ./.tm-bundled-model，供下方 -DTER_MUSIC_BUNDLED_MODEL 使用。
# build-rpm.sh 传 _tm_model_cache 时复用宿主已校验缓存，避免重复下载；
# 外部 --rebuild 未传该宏时用默认缓存（缺失则按官方 URL 下载）。
%{?_tm_model_cache:export TER_MUSIC_MODEL_CACHE_DIR="%{_tm_model_cache}"}
bash -c '
    set -e
    . ./scripts/build/common.sh
    tm_stage_bundled_model .tm-bundled-model
'

%build
mkdir -p build
cd build
test -f "%{tm_model_file}" || {
    echo "missing bundled karaoke model: %{tm_model_file}" >&2
    echo "build with scripts/build/build-rpm.sh (tm_ensure_model downloads/verifies it)" >&2
    exit 1
}
CMAKE_CC_ARGS="%{_tm_cmake_cc}"
%{_tm_cmake} .. \
    -DCMAKE_BUILD_TYPE=%{_tm_build_type} \
    -DCMAKE_INSTALL_PREFIX=%{tm_prefix} \
    -DCMAKE_C_FLAGS="$RPM_OPT_FLAGS" \
    -DSTATIC_LINKING=ON \
    -DTER_MUSIC_VERSION=%{_version} \
    -DTER_MUSIC_BUNDLED_MODEL="%{tm_model_file}" \
    ${CMAKE_CC_ARGS}
make %{?_smp_mflags}

%install
cd build
make install DESTDIR=%{buildroot}

# /usr 下只建指向 /opt 实体的相对符号链接（rpm 卸载时逐条安全移除）。
install -d %{buildroot}/usr/bin
install -d %{buildroot}/usr/share/applications
install -d %{buildroot}/usr/share/icons/hicolor/32x32/apps
install -d %{buildroot}/usr/share/icons/hicolor/48x48/apps
install -d %{buildroot}/usr/share/icons/hicolor/128x128/apps
install -d %{buildroot}/usr/share/icons/hicolor/scalable/apps

ln -sfn ../../opt/apps/%{name}/files/bin/%{binname} \
    %{buildroot}/usr/bin/%{binname}
ln -sfn ../../../opt/apps/%{name}/files/share/applications/%{binname}.desktop \
    %{buildroot}/usr/share/applications/%{binname}.desktop
link_base=../../../../../../opt/apps/%{name}/files/share/icons/hicolor
ln -sfn ${link_base}/32x32/apps/%{binname}.png \
    %{buildroot}/usr/share/icons/hicolor/32x32/apps/%{binname}.png
ln -sfn ${link_base}/48x48/apps/%{binname}.png \
    %{buildroot}/usr/share/icons/hicolor/48x48/apps/%{binname}.png
ln -sfn ${link_base}/128x128/apps/%{binname}.png \
    %{buildroot}/usr/share/icons/hicolor/128x128/apps/%{binname}.png
ln -sfn ${link_base}/scalable/apps/%{binname}.svg \
    %{buildroot}/usr/share/icons/hicolor/scalable/apps/%{binname}.svg

%files
%{tm_prefix}
/usr/bin/%{binname}
%{_datadir}/applications/%{binname}.desktop
%{_datadir}/icons/hicolor/*/apps/%{binname}.*
%license LICENSE
