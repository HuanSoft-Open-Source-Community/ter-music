#!/usr/bin/env bash
#
# 一键构建 ter-music 的 deb/rpm/appimage/linyaps（linyaps 产出 UAB + layer）。
# 版本只由 -v 指定；RPM 默认构建 EL7/8/9/10 四包。
# 宿主工具（docker/ll-builder 等）一律按运行期 PATH/DOCKER_HOST 解析，
# 脚本不硬编码宿主路径；构建机可用环境变量注入本机工具位置。

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=common.sh
. "${SCRIPT_DIR}/scripts/build/common.sh"

REPO_ROOT="$SCRIPT_DIR"
VERSION=""
ARCH="amd64"
TYPES=(deb rpm linyaps appimage)
RPM_EL="all"
KEEP_TEMP=false
WITH_SOURCE=true
WITH_DEBUGINFO=true
REBUILD_IMAGES=false
FAIL_FAST=false
LOG_FILE=""
PASS=0
FAIL=0
FAILED_TYPES=()

show_help() {
    cat <<EOF
用法: $0 -v VERSION [选项]

一键构建 ter-music 打包产物。

选项:
  -v, --version VERSION   必填；三段自动补 .0 为四段
  -a, --arch ARCH         仅支持 amd64（默认 amd64）
  -t, --types LIST        deb,rpm,linyaps,appimage（默认全部）
      --rpm-el LIST       7,8,9,10 或 all（默认 all）
  -k, --keep-temp         保留各脚本临时目录
      --with-source       给 deb/rpm 追加源码包（默认开启）
      --without-source    关闭 deb/rpm 源码包（默认开启时可显式关闭）
      --with-debuginfo    给 deb/rpm 追加调试包（默认开启）
      --without-debuginfo 关闭 deb/rpm 调试包（默认开启时可显式关闭）
      --rebuild-images    强制重建所有 Docker 镜像
      --fail-fast         任一类型失败立即停止
  -h, --help              显示帮助

类型说明:
  linyaps  宿主 ll-builder 构建，产出 UAB + layer（build/linyaps/x86_64/）
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        -h|--help) show_help; exit 0 ;;
        -v|--version) VERSION="${2:-}"; shift 2 ;;
        -a|--arch) ARCH="${2:-}"; shift 2 ;;
        -t|--types)
            IFS=',' read -r -a TYPES <<< "${2:-}"
            shift 2
            ;;
        --rpm-el) RPM_EL="${2:-}"; shift 2 ;;
        -k|--keep-temp) KEEP_TEMP=true; shift ;;
        --with-source) WITH_SOURCE=true; shift ;;
        --without-source) WITH_SOURCE=false; shift ;;
        --with-debuginfo) WITH_DEBUGINFO=true; shift ;;
        --without-debuginfo) WITH_DEBUGINFO=false; shift ;;
        --rebuild-images) REBUILD_IMAGES=true; shift ;;
        --fail-fast) FAIL_FAST=true; shift ;;
        *)
            tm_log_error "unknown option: $1"
            show_help
            exit 1
            ;;
    esac
done

VERSION="$(tm_normalize_version_or_die "$VERSION")" || exit 1
if [ "$ARCH" != "amd64" ]; then
    tm_log_error "unsupported architecture: $ARCH (only amd64)"
    exit 1
fi
if [ "${#TYPES[@]}" -eq 0 ]; then
    tm_log_error "no package type selected"
    exit 1
fi
for type in "${TYPES[@]}"; do
    case "$type" in
        deb|rpm|linyaps|appimage) ;;
        *) tm_log_error "unsupported type: $type"; exit 1 ;;
    esac
done

if [ "$WITH_SOURCE" = true ] || [ "$WITH_DEBUGINFO" = true ]; then
    has_deb_rpm=false
    for type in "${TYPES[@]}"; do
        if [ "$type" = "deb" ] || [ "$type" = "rpm" ]; then
            has_deb_rpm=true
        fi
    done
    if [ "$has_deb_rpm" = false ]; then
        # 仅含 appimage/linyaps 时源码/调试包开关不适用，静默忽略：
        # 默认已开启，若此处告警则每次单类型构建都会产生误导性提示。
        WITH_SOURCE=false
        WITH_DEBUGINFO=false
    fi
fi

# 内置消音模型是包内数据：先下载/校验一次到 .tmp/models，后续各类型构建
# 复用同一缓存（容器内 tm_ensure_model 优先 aria2c，宿主回退 curl/wget）。
tm_ensure_model || exit 1

mkdir -p "${REPO_ROOT}/.tmp/logs"
LOG_FILE="${REPO_ROOT}/.tmp/logs/launch-auto-build-$(date +%Y%m%d-%H%M%S).log"
{
    echo "ter-music auto build"
    echo "version: ${VERSION}"
    echo "model: ${TM_MODEL_PATH}"
    echo "arch: ${ARCH}"
    echo "types: ${TYPES[*]}"
    echo "rpm-el: ${RPM_EL}"
    echo "source: ${WITH_SOURCE} debug: ${WITH_DEBUGINFO}"
    echo "start: $(date '+%Y-%m-%d %H:%M:%S')"
} | tee -a "$LOG_FILE"

run_cmd() {
    "$@" 2>&1 | tee -a "$LOG_FILE"
    return "${PIPESTATUS[0]}"
}

# ONNX Runtime 静态库是 deb / rpm / appimage 三方共用的构建前置：集中预构建
# 一次，首次干净构建只编一遍；各包脚本内 docker-build.sh 的 --ensure 保留，
# 此时退化为校验+缓存命中，单独调用某个 build-*.sh 的独立可用性不变。
# linyaps 不依赖该静态库，单类型构建时跳过，避免无谓的 docker 依赖。
# 预构建是优化而非类型成功的硬前提：失败只告警并继续，各类型照常用自身
# --ensure 复核（真实失败照常在汇总里暴露），绝不连坐跳过独立的 linyaps。
need_ort=false
for type in "${TYPES[@]}"; do
    case "$type" in
        deb|rpm|appimage) need_ort=true ;;
    esac
done
ORT_PREP_FAIL=0
if [ "$need_ort" = true ]; then
    if run_cmd "${REPO_ROOT}/scripts/build/build-onnxruntime-static.sh" --ensure; then
        ORT_PREP_FAIL=0
    else
        ORT_PREP_FAIL=1
        tm_log_warn "ONNX static library prebuild failed; deb/rpm/appimage will re-check via their own --ensure, linyaps build continues"
    fi
fi

run_type() {
    local type="$1"
    case "$type" in
        deb)
            local args=(-v "$VERSION" -a amd64)
            [ "$KEEP_TEMP" = true ] && args+=(-k)
            [ "$WITH_SOURCE" = true ] && args+=(--with-source)
            [ "$WITH_DEBUGINFO" = true ] && args+=(--with-debuginfo)
            [ "$REBUILD_IMAGES" = true ] && args+=(--rebuild-image)
            run_cmd "${REPO_ROOT}/scripts/build/build-deb.sh" "${args[@]}"
            ;;
        rpm)
            local args=(-v "$VERSION" -a x86_64 --el "$RPM_EL")
            [ "$KEEP_TEMP" = true ] && args+=(-k)
            [ "$WITH_SOURCE" = true ] && args+=(--with-source)
            [ "$WITH_DEBUGINFO" = true ] && args+=(--with-debuginfo)
            [ "$REBUILD_IMAGES" = true ] && args+=(--rebuild-image)
            run_cmd "${REPO_ROOT}/scripts/build/build-rpm.sh" "${args[@]}"
            ;;
        linyaps)
            local args=(-v "$VERSION" -a x86_64)
            [ "$KEEP_TEMP" = true ] && args+=(-k)
            run_cmd "${REPO_ROOT}/scripts/build/build-linyaps.sh" "${args[@]}"
            ;;
        appimage)
            local args=(-v "$VERSION" -a x86_64)
            [ "$KEEP_TEMP" = true ] && args+=(-k)
            [ "$REBUILD_IMAGES" = true ] && args+=(--rebuild-image)
            run_cmd "${REPO_ROOT}/scripts/build/build-appimage.sh" "${args[@]}"
            ;;
    esac
}

for type in "${TYPES[@]}"; do
    echo ""
    echo "══════ ${type} ══════"
    set +e
    run_type "$type"
    rc=$?
    set -e
    if [ "$rc" -eq 0 ]; then
        PASS=$((PASS + 1))
        echo "✓ ${type}"
    else
        FAIL=$((FAIL + 1))
        FAILED_TYPES+=("$type")
        echo "✗ ${type}"
        if [ "$FAIL_FAST" = true ]; then
            break
        fi
    fi
done

echo ""
echo "=========================================="
echo "构建完成"
echo "=========================================="
echo "版本: ${VERSION}"
echo "成功: ${PASS}  失败: ${FAIL}"
if [ "${#FAILED_TYPES[@]}" -gt 0 ]; then
    echo "失败类型: ${FAILED_TYPES[*]}"
fi
echo "日志: ${LOG_FILE}"
echo "UAB/layer（linyaps 产物）: ${REPO_ROOT}/build/linyaps/x86_64/"
echo "release: ${REPO_ROOT}/build/release/"
ls -lh "${REPO_ROOT}/build/release/" 2>/dev/null || true

[ "$FAIL" -eq 0 ]
