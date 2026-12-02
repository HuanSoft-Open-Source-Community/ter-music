cmake_minimum_required(VERSION 3.10)
project(ter-music LANGUAGES C VERSION 26.4.1.0)

# Linyaps（如意玲珑）应用 ID：与 scripts/build/build-linyaps.sh 的 APP_ID 保持一致
set(TER_MUSIC_APP_ID "cn.org.huansoft.ter-music")

# 安装前缀：默认遵循 Linyaps 目录规范
#   /opt/apps/cn.org.huansoft.ter-music/files/{bin,share,...}
# 只有用户/打包脚本**没有显式** -DCMAKE_INSTALL_PREFIX 时才改写默认值
# （CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT 由 CMake 在 project() 后设置）：
# 显式 -DCMAKE_INSTALL_PREFIX=/usr 或打包脚本传入的前缀一律尊重。
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "/opt/apps/${TER_MUSIC_APP_ID}/files" CACHE PATH
        "Install prefix (Linyaps layout default)" FORCE)
endif()
message(STATUS "Install prefix: ${CMAKE_INSTALL_PREFIX}")

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# 包版本覆盖：打包脚本用 -DTER_MUSIC_VERSION=<版本> 注入，让二进制内的
# APP_VERSION 与包版本一致；普通开发构建回退到 project() 的 VERSION。
set(TER_MUSIC_VERSION "" CACHE STRING "Package version override for APP_VERSION")
if(NOT TER_MUSIC_VERSION)
    set(TER_MUSIC_VERSION "${PROJECT_VERSION}")
endif()

# ── 内置消音模型（随包数据文件，不提交进 git）────────────────────────
# 9662 模型是 MIT 许可的第三方资产（见 resources/models/NOTICE.md）：
#   - 打包脚本/构建时用 -DTER_MUSIC_BUNDLED_MODEL=<path> 注入下载好的 .onnx；
#   - 安装为数据文件 ${CMAKE_INSTALL_PREFIX}/share/ter-music/models/
#     uvr-mdxnet-3-9662.onnx，运行期只校验大小 + SHA256 后直接使用；
#   - 未提供时给出明确 WARNING 且**不安装占位/坏文件**（不产生坏包），
#     运行期卡拉OK会提示"内置模型缺失"并回退原声；
#   - 构建期校验大小 + SHA256，注入错文件时直接 FAILED（不会静默出包）。
set(TER_MUSIC_BUNDLED_MODEL "" CACHE FILEPATH
    "Path to the bundled ONNX vocal-removal model (uvr-mdxnet-3-9662.onnx)")
set(TER_MUSIC_BUNDLED_MODEL_ID "uvr-mdxnet-3-9662")
set(TER_MUSIC_BUNDLED_MODEL_FILE "uvr-mdxnet-3-9662.onnx")
set(TER_MUSIC_BUNDLED_MODEL_SIZE 29704436)
set(TER_MUSIC_BUNDLED_MODEL_SHA256
    "e02220e80d8253f4c2209f8924298b2b686bbdf2868b788ff5500fb9bd94aadc")

# 静态链接选项（仅将 FFmpeg 库静态链接，其他库动态链接）
# FFmpeg 的 soname 在不同 EL 版本间不同，是跨版本兼容的主要障碍。
# 其他库（ncurses、libcurl、libpng、libjpeg、pulse）的 soname
# 在 EL8/9/10 间稳定，使用动态链接即可。
option(STATIC_LINKING "Statically link FFmpeg only, other libs dynamic" OFF)

# Linyaps（如意玲珑）专用集成文件：systemd 用户单元（常驻后台播放）与
# D-Bus 激活服务（按需拉起后台播放）。这些文件只在 Linyaps 包中安装，
# 因为它们的 Exec/ExecStart 会被 ll-builder 重写为 `ll-cli run <appid> -- ...`，
# 其中包含仅容器内存在的路径；其他打包格式保持原样（默认 OFF）。
option(INSTALL_LINYAPS_INTEGRATION
       "Install Linyaps integration files (systemd user unit, D-Bus activation)" OFF)

if(STATIC_LINKING)
    message(STATUS "静态链接模式已启用（仅 FFmpeg 静态）")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -static-libgcc")
endif()

# 查找必要的库
find_package(PkgConfig REQUIRED)
if(NOT PKG_CONFIG_FOUND)
    message(FATAL_ERROR "pkg-config is required but not found.")
endif()

# ── 内置 ONNX Runtime（静态链接，可选）────────────────────────────────
# 发布矩阵里的 Debian 10/11/12 与 EL7–10 都**没有**系统 libonnxruntime
# （Debian 只有 trixie 13+ 才提供 libonnxruntime1.21），但模型是随包内置的。
# 因此官方包把 ONNX Runtime 静态链接进二进制：装得上就能消音。
#
# 静态库由 scripts/build/build-onnxruntime-static.sh 从 Debian pool 的
# onnxruntime 1.21.0+dfsg 源码构建（PIC，glibc 2.17 符号上限），构建镜像把它
# 放到 /usr/local/lib/onnxruntime-static/：
#   libonnxruntime.a          合并后的 ORT 静态库（含第三方依赖）
#   cxx/libstdc++.a           ORT 是 C++，链接期需要它（不进 DT_NEEDED）
#
# 取值：
#   AUTO（默认）—— 静态库存在就静态链接，否则与 OFF 完全一致（源码构建、
#                  开发机、没有静态库的发行版构建都不受影响）
#   ON          —— 必须静态链接；缺库直接失败（官方出包时显式钉住）
#   OFF         —— 永不静态链接，保持运行期 dlopen 行为
set(TER_MUSIC_ONNXRUNTIME_STATIC "AUTO" CACHE STRING
    "Link ONNX Runtime statically for built-in karaoke (AUTO/ON/OFF)")
set_property(CACHE TER_MUSIC_ONNXRUNTIME_STATIC PROPERTY STRINGS AUTO ON OFF)
set(TER_MUSIC_ONNXRUNTIME_STATIC_DIR "/usr/local/lib/onnxruntime-static" CACHE PATH
    "Directory containing libonnxruntime.a and cxx/libstdc++.a")

string(TOUPPER "${TER_MUSIC_ONNXRUNTIME_STATIC}" TER_MUSIC_ORT_MODE)
set(TER_MUSIC_ORT_STATIC_LIB "${TER_MUSIC_ONNXRUNTIME_STATIC_DIR}/libonnxruntime.a")
set(TER_MUSIC_ORT_CXX_LIB "${TER_MUSIC_ONNXRUNTIME_STATIC_DIR}/cxx/libstdc++.a")
set(TER_MUSIC_ORT_STATIC_ENABLED FALSE)

if(TER_MUSIC_ORT_MODE STREQUAL "ON")
    set(TER_MUSIC_ORT_STATIC_ENABLED TRUE)
elseif(TER_MUSIC_ORT_MODE STREQUAL "AUTO")
    if(EXISTS "${TER_MUSIC_ORT_STATIC_LIB}")
        set(TER_MUSIC_ORT_STATIC_ENABLED TRUE)
    endif()
elseif(NOT TER_MUSIC_ORT_MODE STREQUAL "OFF")
    message(FATAL_ERROR
        "TER_MUSIC_ONNXRUNTIME_STATIC 只接受 AUTO/ON/OFF，当前值：${TER_MUSIC_ONNXRUNTIME_STATIC}")
endif()

if(TER_MUSIC_ORT_STATIC_ENABLED)
    if(NOT EXISTS "${TER_MUSIC_ORT_STATIC_LIB}")
        message(FATAL_ERROR
            "TER_MUSIC_ONNXRUNTIME_STATIC=${TER_MUSIC_ORT_MODE}，但静态库不存在："
            "${TER_MUSIC_ORT_STATIC_LIB}\n"
            "请先运行 scripts/build/build-onnxruntime-static.sh（产物在 "
            ".cache/tools/onnxruntime-static/），或用 -DTER_MUSIC_ONNXRUNTIME_STATIC=OFF "
            "保留运行期 dlopen 模式。")
    endif()
    if(NOT EXISTS "${TER_MUSIC_ORT_CXX_LIB}")
        message(FATAL_ERROR
            "静态 ONNX Runtime 缺少链接期 C++ 运行时归档：${TER_MUSIC_ORT_CXX_LIB}\n"
            "由 scripts/build/build-onnxruntime-static.sh 一起产出（cxx/libstdc++.a）。")
    endif()
    message(STATUS "ONNX Runtime: 静态链接 ${TER_MUSIC_ORT_STATIC_LIB}（内置消音，无需系统 libonnxruntime）")
else()
    message(STATUS "ONNX Runtime: 运行期 dlopen（未启用静态库；无系统 libonnxruntime 时卡拉OK不可用）")
endif()

# FFmpeg 库（静态链接时使用 --static 获取所有传递依赖，并优先查找 .a 文件）
if(STATIC_LINKING)
    set(ENV{PKG_CONFIG_ARGN} "--static")
    # Save original suffixes and prefer .a only for the FFmpeg pkg_check_modules block
    set(_saved_find_library_suffixes "${CMAKE_FIND_LIBRARY_SUFFIXES}")
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
endif()
pkg_check_modules(AVCODEC REQUIRED libavcodec)
pkg_check_modules(AVFORMAT REQUIRED libavformat)
pkg_check_modules(SWRESAMPLE REQUIRED libswresample)
pkg_check_modules(AVUTIL REQUIRED libavutil)
pkg_check_modules(AVFILTER REQUIRED libavfilter)
pkg_check_modules(SWSCALE REQUIRED libswscale)
if(STATIC_LINKING)
    # pkg-config 只给出裸库名（-lavcodec）和 -L 目录，链接器不会默认搜索
    # 非标准 prefix（UAB 的 /project/ter-music/.ffmpeg-static/lib），此前靠
    # 静态库恰好在 /usr/local/lib 才侥幸成功。这里把六个 FFmpeg 静态库解析成
    # 绝对路径：不引入 link_directories（它会额外写入 -Wl,-rpath,<build dir>），
    # 也不依赖较新 CMake 的 IMPORTED_TARGET/LINK_LIBRARIES 变量，兼容 EL7 cmake3。
    # CMAKE_FIND_LIBRARY_SUFFIXES 此刻仍优先 .a，deb/rpm/appimage 的 /usr/local/lib
    # 同样能解析到 .a，三条已成功的链不回归。
    set(_TM_FFMPEG_LIB_DIRS)
    foreach(_prefix AVCODEC AVFORMAT SWRESAMPLE AVUTIL AVFILTER SWSCALE)
        list(APPEND _TM_FFMPEG_LIB_DIRS ${${_prefix}_LIBRARY_DIRS})
    endforeach()
    if(_TM_FFMPEG_LIB_DIRS)
        list(REMOVE_DUPLICATES _TM_FFMPEG_LIB_DIRS)
    endif()
    set(TM_FFMPEG_STATIC_LIBS)
    # 静态链接按“使用者在前、被依赖者在后”排序：avformat/avfilter 引用 avcodec
    # 的解析符号，swscale/swresample 依赖 avutil；顺序错误会留下 undefined
    # reference。此顺序经宿主实测可零错误链接（el7/uab 同一套 GNU ld）。
    foreach(_lib avformat avfilter avcodec swscale swresample avutil)
        string(TOUPPER "${_lib}" _tm_lib_upper)
        unset(_TM_FFMPEG_${_tm_lib_upper}_LIBRARY CACHE)
        find_library(_TM_FFMPEG_${_tm_lib_upper}_LIBRARY
            NAMES ${_lib}
            HINTS ${_TM_FFMPEG_LIB_DIRS}
            NO_DEFAULT_PATH)
        if(NOT _TM_FFMPEG_${_tm_lib_upper}_LIBRARY)
            message(FATAL_ERROR
                "STATIC_LINKING=ON 但找不到静态库 lib${_lib}.a（搜索目录："
                "${_TM_FFMPEG_LIB_DIRS}）；请确认 FFmpeg 静态库已安装到 pkg-config "
                "报告的 libdir。")
        endif()
        list(APPEND TM_FFMPEG_STATIC_LIBS "${_TM_FFMPEG_${_tm_lib_upper}_LIBRARY}")
    endforeach()
    unset(ENV{PKG_CONFIG_ARGN})
    set(CMAKE_FIND_LIBRARY_SUFFIXES "${_saved_find_library_suffixes}")
    unset(_saved_find_library_suffixes)
endif()

# 主链接列表：STATIC_LINKING 时用已解析的绝对路径替代六个裸库名，同时保留
# pkg-config --static 给出的 m/pthread/atomic 等传递依赖；非静态时保持原样。
if(STATIC_LINKING)
    set(TM_FFMPEG_LINK_LIBS
        ${TM_FFMPEG_STATIC_LIBS}
        ${AVCODEC_LIBRARIES} ${AVFORMAT_LIBRARIES} ${SWRESAMPLE_LIBRARIES}
        ${AVUTIL_LIBRARIES} ${AVFILTER_LIBRARIES} ${SWSCALE_LIBRARIES})
    foreach(_lib avcodec avformat swresample avutil avfilter swscale)
        list(REMOVE_ITEM TM_FFMPEG_LINK_LIBS ${_lib})
    endforeach()
else()
    set(TM_FFMPEG_LINK_LIBS
        ${AVCODEC_LIBRARIES} ${AVFORMAT_LIBRARIES} ${SWRESAMPLE_LIBRARIES}
        ${AVUTIL_LIBRARIES} ${AVFILTER_LIBRARIES} ${SWSCALE_LIBRARIES})
endif()
pkg_check_modules(PNG REQUIRED libpng)
pkg_check_modules(JPEG REQUIRED libjpeg)
# PulseAudio 和 ALSA 仅用于获取头文件路径，运行时通过 dlopen 加载
pkg_check_modules(PULSE libpulse)
pkg_check_modules(ALSA alsa)
pkg_check_modules(PIPEWIRE libpipewire-0.3)
pkg_check_modules(DBUS dbus-1)
pkg_check_modules(LIBCURL libcurl)
pkg_check_modules(LIBXML2 REQUIRED libxml-2.0)
# zlib — required for tar.gz language pack extraction
pkg_check_modules(ZLIB REQUIRED zlib)
message(STATUS "Using zlib: ${ZLIB_VERSION}")
# SQLite3 — required dependency
# Install libsqlite3-dev (Debian) or sqlite-devel (RHEL) before building
pkg_check_modules(SQLITE3 REQUIRED sqlite3)
message(STATUS "Found SQLite3: ${SQLITE3_LIBRARIES} (pkg-config)")

if(PULSE_FOUND)
    set(AUDIO_BACKEND_INCLUDE_DIRS ${PULSE_INCLUDE_DIRS})
    set(AUDIO_BACKEND_CFLAGS ${PULSE_CFLAGS_OTHER})
endif()
if(ALSA_FOUND)
    set(AUDIO_BACKEND_INCLUDE_DIRS ${AUDIO_BACKEND_INCLUDE_DIRS} ${ALSA_INCLUDE_DIRS})
    set(AUDIO_BACKEND_CFLAGS ${AUDIO_BACKEND_CFLAGS} ${ALSA_CFLAGS_OTHER})
endif()
if(PIPEWIRE_FOUND)
    set(AUDIO_BACKEND_INCLUDE_DIRS ${AUDIO_BACKEND_INCLUDE_DIRS} ${PIPEWIRE_INCLUDE_DIRS})
    set(AUDIO_BACKEND_CFLAGS ${AUDIO_BACKEND_CFLAGS} ${PIPEWIRE_CFLAGS_OTHER})
endif()

if(PULSE_FOUND AND ALSA_FOUND AND PIPEWIRE_FOUND)
    message(STATUS "Audio backend(s): PulseAudio + ALSA + PipeWire (runtime dlopen)")
elseif(PULSE_FOUND AND ALSA_FOUND)
    message(STATUS "Audio backend(s): PulseAudio + ALSA (runtime dlopen)")
elseif(PULSE_FOUND AND PIPEWIRE_FOUND)
    message(STATUS "Audio backend(s): PulseAudio + PipeWire (runtime dlopen)")
elseif(ALSA_FOUND AND PIPEWIRE_FOUND)
    message(STATUS "Audio backend(s): ALSA + PipeWire (runtime dlopen)")
elseif(PULSE_FOUND)
    message(STATUS "Audio backend(s): PulseAudio (runtime dlopen)")
elseif(ALSA_FOUND)
    message(STATUS "Audio backend(s): ALSA (runtime dlopen)")
elseif(PIPEWIRE_FOUND)
    message(STATUS "Audio backend(s): PipeWire (runtime dlopen)")
else()
    message(STATUS "Audio backend(s): NONE (will probe at runtime)")
endif()
if(DBUS_FOUND)
    message(STATUS "Using system media session backend: MPRIS (D-Bus)")
else()
    message(STATUS "System media session backend: disabled (dbus-1 not found)")
endif()

# 查找ncurses库（优先ncursesw，回退到ncurses）
find_library(NCURSESW_LIBRARY NAMES ncursesw ncurses)
if(NOT NCURSESW_LIBRARY)
    message(FATAL_ERROR "ncurses library not found")
endif()

# 查找pthread库
find_library(PTHREAD_LIBRARY pthread)
if(NOT PTHREAD_LIBRARY)
    message(FATAL_ERROR "pthread library not found")
endif()

# 添加可执行文件
add_executable(${PROJECT_NAME}
    src/cn.org.huansoft.ter-music/main/main.c
    src/cn.org.huansoft.ter-music/core/core.c
    src/cn.org.huansoft.ter-music/player/player.c
    src/cn.org.huansoft.ter-music/player/player_local.c
    src/cn.org.huansoft.ter-music/player/player_remote.c
    src/cn.org.huansoft.ter-music/audio/audio.c
    src/cn.org.huansoft.ter-music/audio/atempo.c
    src/cn.org.huansoft.ter-music/audio/equalizer.c
    src/cn.org.huansoft.ter-music/audio/karaoke_model.c
    src/cn.org.huansoft.ter-music/audio/karaoke_cache.c
    src/cn.org.huansoft.ter-music/audio/karaoke_worker.c
    src/cn.org.huansoft.ter-music/audio/audio_visualizer.c
    src/cn.org.huansoft.ter-music/audio/segment_buffer.c
    src/cn.org.huansoft.ter-music/audio/playback_thread.c
    src/cn.org.huansoft.ter-music/audio/play_queue.c
    src/cn.org.huansoft.ter-music/audio/backend_ops.c
    src/cn.org.huansoft.ter-music/audio/backend/pulse.c
    src/cn.org.huansoft.ter-music/audio/backend/alsa.c
    src/cn.org.huansoft.ter-music/audio/backend/pipewire.c
    src/cn.org.huansoft.ter-music/audio/progress/progress.c
    src/cn.org.huansoft.ter-music/playlist/playlist.c
    src/cn.org.huansoft.ter-music/playlist/playlist_queue.c
    src/cn.org.huansoft.ter-music/queue/backend_queue.c
    src/cn.org.huansoft.ter-music/playlist/cue_parser.c
    src/cn.org.huansoft.ter-music/playlist/encoding.c
    src/cn.org.huansoft.ter-music/playlist/ape_tag.c
    src/cn.org.huansoft.ter-music/search/search.c
    src/cn.org.huansoft.ter-music/library/library.c
    src/cn.org.huansoft.ter-music/library/library_query.c
    src/cn.org.huansoft.ter-music/library/browser/browser.c
    src/cn.org.huansoft.ter-music/ui/ui.c
    src/cn.org.huansoft.ter-music/ui/appearance.c
    src/cn.org.huansoft.ter-music/ui/appearance_portal.c
    src/cn.org.huansoft.ter-music/ui/appearance_terminal.c
    src/cn.org.huansoft.ter-music/ui/appearance_terminal_theme.c
    src/cn.org.huansoft.ter-music/ui/rainbow.c
    src/cn.org.huansoft.ter-music/ui/rainbow_gradient.c
    src/cn.org.huansoft.ter-music/ui/tty_guard.c
    src/cn.org.huansoft.ter-music/ui/tty_guard_policy.c
    src/cn.org.huansoft.ter-music/ui/rainbow_band_policy.c
    src/cn.org.huansoft.ter-music/ui/menu_anim.c
    src/cn.org.huansoft.ter-music/ui/menu_anim_math.c
    src/cn.org.huansoft.ter-music/util/utf8.c
    src/cn.org.huansoft.ter-music/util/utf8_safe.c
    src/cn.org.huansoft.ter-music/ui/dialog.c
    src/cn.org.huansoft.ter-music/ui/file_picker.c
    src/cn.org.huansoft.ter-music/ui/layout.c
    src/cn.org.huansoft.ter-music/ui/layout_spec.c
    src/cn.org.huansoft.ter-music/ui/layout_geometry.c
    src/cn.org.huansoft.ter-music/ui/layout_state.c
    src/cn.org.huansoft.ter-music/ui/layout_editor.c
    src/cn.org.huansoft.ter-music/ui/vinyl.c
    src/cn.org.huansoft.ter-music/ui/info_bar_layout.c
    src/cn.org.huansoft.ter-music/ui/cover_art_cells.c
    src/cn.org.huansoft.ter-music/ui/cover_art.c
    src/cn.org.huansoft.ter-music/ui/visualizer.c
    src/cn.org.huansoft.ter-music/ui/controls.c
    src/cn.org.huansoft.ter-music/ui/progress_ui.c
    src/cn.org.huansoft.ter-music/ui/playlist_render.c
    src/cn.org.huansoft.ter-music/ui/mouse.c
    src/cn.org.huansoft.ter-music/ui/mouse_routing.c
    src/cn.org.huansoft.ter-music/ui/context_menu.c
    src/cn.org.huansoft.ter-music/ui/context_menu_layout.c
    src/cn.org.huansoft.ter-music/ui/context_menu_main.c
    src/cn.org.huansoft.ter-music/ui/util.c
    src/cn.org.huansoft.ter-music/ui/menus.c
    src/cn.org.huansoft.ter-music/ui/settings.c
    src/cn.org.huansoft.ter-music/ui/remote_view.c
    src/cn.org.huansoft.ter-music/ui/history.c
    src/cn.org.huansoft.ter-music/ui/favorites.c
    src/cn.org.huansoft.ter-music/ui/playlist_view.c
    src/cn.org.huansoft.ter-music/ui/info_view.c
    src/cn.org.huansoft.ter-music/ui/help_view.c
    src/cn.org.huansoft.ter-music/ui/language_view.c
    src/cn.org.huansoft.ter-music/i18n/i18n.c
    src/cn.org.huansoft.ter-music/lyrics/lyrics.c
    src/cn.org.huansoft.ter-music/ui/lyrics.c
    src/cn.org.huansoft.ter-music/ui/cover/text_cover.c
    src/cn.org.huansoft.ter-music/ui/cover/cover_image.c
    src/cn.org.huansoft.ter-music/ui/scrollbar.c
    src/cn.org.huansoft.ter-music/media/session.c
    src/cn.org.huansoft.ter-music/media/rpc_common.c
    src/cn.org.huansoft.ter-music/media/rpc_info.c
    src/cn.org.huansoft.ter-music/media/rpc_control.c
    src/cn.org.huansoft.ter-music/media/rpc_lyrics.c
    src/cn.org.huansoft.ter-music/media/rpc_queue.c
    src/cn.org.huansoft.ter-music/media/rpc_config.c
    src/cn.org.huansoft.ter-music/info/info.c
    src/cn.org.huansoft.ter-music/info/info_format.c
    src/cn.org.huansoft.ter-music/cli/cli.c
    src/cn.org.huansoft.ter-music/cli/cli_client.c
    src/cn.org.huansoft.ter-music/cli/help.c
    src/cn.org.huansoft.ter-music/cli/daemon.c
    src/cn.org.huansoft.ter-music/cli/keys.c
    src/cn.org.huansoft.ter-music/cli/lang.c
    src/cn.org.huansoft.ter-music/app/open.c
    src/cn.org.huansoft.ter-music/util/json.c
    src/cn.org.huansoft.ter-music/util/keyname.c
    src/cn.org.huansoft.ter-music/util/xml_compat.c
    src/cn.org.huansoft.ter-music/keymap/actions.c
    src/cn.org.huansoft.ter-music/ui/keymap.c
    src/cn.org.huansoft.ter-music/remote/remote.c
    src/cn.org.huansoft.ter-music/remote/remote_url.c
    src/cn.org.huansoft.ter-music/remote/remote_parse.c
    src/cn.org.huansoft.ter-music/remote/remote_store.c
    src/cn.org.huansoft.ter-music/remote/remote_cache.c
    src/cn.org.huansoft.ter-music/config/config.c
    src/cn.org.huansoft.ter-music/config/appearance.c
    src/cn.org.huansoft.ter-music/config/config_diff.c
    src/cn.org.huansoft.ter-music/config/migration.c
    src/cn.org.huansoft.ter-music/config/crypto.c
    src/cn.org.huansoft.ter-music/config/config_json.c
    src/cn.org.huansoft.ter-music/logger/logger.c
)

# 包含头文件目录
target_include_directories(${PROJECT_NAME} PRIVATE
    include/cn.org.huansoft.ter-music/
    include/cn.org.huansoft.ter-music/i18n/
    ${AVCODEC_INCLUDE_DIRS}
    ${AVFORMAT_INCLUDE_DIRS}
    ${SWRESAMPLE_INCLUDE_DIRS}
    ${AVUTIL_INCLUDE_DIRS}
    ${AVFILTER_INCLUDE_DIRS}
    ${SWSCALE_INCLUDE_DIRS}
    ${AUDIO_BACKEND_INCLUDE_DIRS}
    ${PNG_INCLUDE_DIRS}
    ${JPEG_INCLUDE_DIRS}
    ${LIBXML2_INCLUDE_DIRS}
    ${SQLITE3_INCLUDE_DIRS}
    ${ZLIB_INCLUDE_DIRS}
)

if(DBUS_FOUND)
    target_include_directories(${PROJECT_NAME} PRIVATE ${DBUS_INCLUDE_DIRS})
endif()

if(LIBCURL_FOUND)
    message(STATUS "Using libcurl: ${LIBCURL_VERSION}")
    target_include_directories(${PROJECT_NAME} PRIVATE ${LIBCURL_INCLUDE_DIRS})
    target_link_libraries(${PROJECT_NAME} ${LIBCURL_LIBRARIES})
    target_compile_options(${PROJECT_NAME} PRIVATE ${LIBCURL_CFLAGS_OTHER})
    target_compile_definitions(${PROJECT_NAME} PRIVATE HAVE_LIBCURL=1)
else()
    message(FATAL_ERROR "libcurl is required for remote playback (SMB/SFTP/FTP/WebDAV)")
endif()

# SMB 走外部 smbclient（libcurl 的 SMB 实现与不少 Samba 服务端不兼容）。
# 它是运行期可选依赖：构建期只检测并给出明确提示，运行期缺失时前端会报
# “需要 smbclient”的可操作错误（审计 F-06）。
# 只看运行时 PATH（NO_CMAKE_PATH 避免把宿主机 sysroot 里的二进制误报成可用；
# Linyaps 容器内 PATH 通常没有 smbclient）。缺失只是运行期能力问题，不阻断构建。
find_program(SMBCLIENT_EXECUTABLE smbclient NO_CMAKE_PATH)
if(SMBCLIENT_EXECUTABLE)
    message(STATUS "Using smbclient: ${SMBCLIENT_EXECUTABLE}")
else()
    message(STATUS "smbclient not found in PATH: SMB sources need the samba client at runtime")
endif()

# 链接库
# libxml2 由 util/xml_compat.c 在运行期 dlopen（libxml2.so.2 / libxml2.so.16），
# 这里刻意不链接 ${LIBXML2_LIBRARIES}，避免 DT_NEEDED 写死某个 soname。

# 静态 ONNX Runtime（可选）：归档必须排在它依赖的系统库之前——ORT 静态库
# 引用 zlib/-lm/-ldl/-lpthread 的符号，靠后面的 -lz/-lm/-lpthread/-ldl 解析；
# cxx/libstdc++.a 是 ORT（C++）目标文件需要的链接期运行时归档（静态链接
# libstdc++，否则 Debian 10 的 GLIBCXX_3.4.25 满足不了 GCC 11 的 3.4.29）。
# 这一段必须在下面主 target_link_libraries 之前，才能保证顺序。
if(TER_MUSIC_ORT_STATIC_ENABLED)
    target_link_libraries(${PROJECT_NAME}
        "${TER_MUSIC_ORT_STATIC_LIB}"
        "${TER_MUSIC_ORT_CXX_LIB}"
    )
    target_compile_definitions(${PROJECT_NAME} PRIVATE TER_MUSIC_ONNXRUNTIME_STATIC=1)
endif()

target_link_libraries(${PROJECT_NAME}
    ${TM_FFMPEG_LINK_LIBS}
    ${PNG_LIBRARIES}
    ${JPEG_LIBRARIES}
    ${NCURSESW_LIBRARY}
    ${SQLITE3_LIBRARIES}
    ${ZLIB_LIBRARIES}
    m
    ${PTHREAD_LIBRARY}
    ${CMAKE_DL_LIBS}
)

if(DBUS_FOUND)
    target_link_libraries(${PROJECT_NAME} ${DBUS_LIBRARIES})
endif()

# 添加编译选项
target_compile_options(${PROJECT_NAME} PRIVATE
    ${AVCODEC_CFLAGS_OTHER}
    ${AVFORMAT_CFLAGS_OTHER}
    ${SWRESAMPLE_CFLAGS_OTHER}
    ${AVUTIL_CFLAGS_OTHER}
    ${AVFILTER_CFLAGS_OTHER}
    ${SWSCALE_CFLAGS_OTHER}
    ${AUDIO_BACKEND_CFLAGS}
    ${PNG_CFLAGS_OTHER}
    ${JPEG_CFLAGS_OTHER}
    ${LIBXML2_CFLAGS_OTHER}
    ${SQLITE3_CFLAGS_OTHER}
)

if(DBUS_FOUND)
    target_compile_options(${PROJECT_NAME} PRIVATE ${DBUS_CFLAGS_OTHER})
endif()

if(AVFILTER_FOUND)
    target_compile_definitions(${PROJECT_NAME} PRIVATE HAVE_AVFILTER=1)
endif()

# 添加预处理器定义
set(TER_MUSIC_DATA_DIR "${CMAKE_INSTALL_PREFIX}/share/${PROJECT_NAME}")
target_compile_definitions(${PROJECT_NAME} PRIVATE
    _GNU_SOURCE
    APP_VERSION="v${TER_MUSIC_VERSION}"
    TER_MUSIC_DATA_DIR="${TER_MUSIC_DATA_DIR}"
    TER_MUSIC_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

if(DBUS_FOUND)
    target_compile_definitions(${PROJECT_NAME} PRIVATE HAVE_DBUS=1)
endif()

# 安装规则
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin
)

# 安装 desktop 文件
install(FILES data/applications/${PROJECT_NAME}.desktop
    DESTINATION share/applications
)

# 安装图标
install(FILES resources/icons/hicolor/32x32/apps/${PROJECT_NAME}.png
    DESTINATION share/icons/hicolor/32x32/apps
)
install(FILES resources/icons/hicolor/48x48/apps/${PROJECT_NAME}.png
    DESTINATION share/icons/hicolor/48x48/apps
)
install(FILES resources/icons/hicolor/128x128/apps/${PROJECT_NAME}.png
    DESTINATION share/icons/hicolor/128x128/apps
)
install(FILES resources/icons/hicolor/scalable/apps/${PROJECT_NAME}.svg
    DESTINATION share/icons/hicolor/scalable/apps
)

# 安装帮助文档
install(FILES data/help/help-quickstart-zh_CN.txt data/help/help-quickstart-en_US.txt
             data/help/help-quickstart-zh-PQ.txt
        DESTINATION share/ter-music/help
)

# 安装 JSON 布局预设
install(FILES data/layouts/layouts.json
        DESTINATION share/ter-music/layouts
)

# ── 内置消音模型 + 第三方声明（config v12）──────────────────────────
# 模型：可选注入；未提供时只告警，不安装任何占位文件。
if(TER_MUSIC_BUNDLED_MODEL)
    if(NOT EXISTS "${TER_MUSIC_BUNDLED_MODEL}")
        message(FATAL_ERROR
            "TER_MUSIC_BUNDLED_MODEL 指向的文件不存在：${TER_MUSIC_BUNDLED_MODEL}")
    endif()
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.14")
        file(SIZE "${TER_MUSIC_BUNDLED_MODEL}" TER_MUSIC_BUNDLED_MODEL_ACTUAL_SIZE)
        if(NOT TER_MUSIC_BUNDLED_MODEL_ACTUAL_SIZE EQUAL TER_MUSIC_BUNDLED_MODEL_SIZE)
            message(FATAL_ERROR
                "内置模型大小不符：${TER_MUSIC_BUNDLED_MODEL} 是 "
                "${TER_MUSIC_BUNDLED_MODEL_ACTUAL_SIZE} 字节，期望 "
                "${TER_MUSIC_BUNDLED_MODEL_SIZE} 字节（模型 id "
                "${TER_MUSIC_BUNDLED_MODEL_ID}）。请重新下载官方 "
                "UVR_MDXNET_3_9662.onnx。")
        endif()
    endif()
    file(SHA256 "${TER_MUSIC_BUNDLED_MODEL}" TER_MUSIC_BUNDLED_MODEL_ACTUAL_SHA256)
    if(NOT TER_MUSIC_BUNDLED_MODEL_ACTUAL_SHA256 STREQUAL TER_MUSIC_BUNDLED_MODEL_SHA256)
        message(FATAL_ERROR
            "内置模型 SHA256 不符：${TER_MUSIC_BUNDLED_MODEL} 的 SHA256 是 "
            "${TER_MUSIC_BUNDLED_MODEL_ACTUAL_SHA256}，期望 "
            "${TER_MUSIC_BUNDLED_MODEL_SHA256}。拒绝把错误/损坏的模型打进包里。")
    endif()
    install(FILES "${TER_MUSIC_BUNDLED_MODEL}"
            DESTINATION share/ter-music/models
            RENAME "${TER_MUSIC_BUNDLED_MODEL_FILE}")
    message(STATUS
        "Bundled karaoke model: ${TER_MUSIC_BUNDLED_MODEL} -> "
        "share/ter-music/models/${TER_MUSIC_BUNDLED_MODEL_FILE} "
        "(size=${TER_MUSIC_BUNDLED_MODEL_SIZE}, sha256=${TER_MUSIC_BUNDLED_MODEL_SHA256})")
else()
    message(WARNING
        "TER_MUSIC_BUNDLED_MODEL 未设置：安装包将**不含**内置消音模型 "
        "(share/ter-music/models/${TER_MUSIC_BUNDLED_MODEL_FILE})。不会产生坏包"
        "（不安装占位/坏文件），但运行期卡拉OK会提示\"内置模型缺失\"并回退原声。"
        "打包时请用 -DTER_MUSIC_BUNDLED_MODEL=<下载好的 UVR_MDXNET_3_9662.onnx> 注入。")
endif()
# 第三方声明（MIT 义务）：无论是否带模型都安装，说明来源/署名/许可与运行期行为。
install(FILES resources/models/NOTICE.md
        DESTINATION share/ter-music/models
)

# Linyaps 集成（可选）：systemd 用户单元与 D-Bus 激活服务
if(INSTALL_LINYAPS_INTEGRATION)
    # $PREFIX/lib/systemd/user → 构建时被拷贝到 share/systemd/user 并导出到
    # 宿主 $XDG_DATA_DIRS/systemd/user，ExecStart 被重写为 ll-cli run 形式
    install(FILES data/linyaps/cn.org.huansoft.ter-music.service
            DESTINATION lib/systemd/user
    )
    # $PREFIX/share/dbus-1/services → 被 ll-builder 导出到宿主的
    # /var/lib/linglong/entries/share/dbus-1/services（$XDG_DATA_DIRS/dbus-1/services），
    # 使 org.mpris.MediaPlayer2.ter_music 可按需 D-Bus 激活。
    # 注意：必须是 share/dbus-1/services，Linyaps 只导出该目录下的会话服务文件
    #（share/services 不会被导出，实测安装后宿主无激活文件）。
    install(FILES data/linyaps/org.mpris.MediaPlayer2.ter_music.service
            DESTINATION share/dbus-1/services
    )
    message(STATUS "Linyaps integration: systemd user unit + D-Bus activation enabled")
endif()

# Install language translation files
install(FILES data/lang/zh_CN.xml data/lang/en_US.xml data/lang/zh-PQ.xml
        DESTINATION share/ter-music/lang
)

# Uninstall target — removes files listed in install_manifest.txt
add_custom_target(uninstall
    COMMAND ${CMAKE_COMMAND} -E echo "Uninstalling ${PROJECT_NAME}..."
    COMMAND sh -c "if [ -f '${CMAKE_BINARY_DIR}/install_manifest.txt' ]; then xargs rm -f < '${CMAKE_BINARY_DIR}/install_manifest.txt'; else echo 'No install manifest. Run make install first.'; exit 1; fi"
    COMMAND ${CMAKE_COMMAND} -E echo "Done."
    VERBATIM
)
