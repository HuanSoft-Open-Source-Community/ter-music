#!/usr/bin/env bash
#
# 信息窗格 ↔ 信息显示设置 端到端回归
#
# 验证主页信息窗格确实读取 g_app_config.info_fields / info_show_cover：
#   T1 只开 state+title：窗格只显示这两行，不显示模式/音频；
#   T2 只开 format：窗格只有 4 行音频，不显示状态；
#   T3 全量：5 行元数据 + 4 行音频；
#   T4 封面双开关：两者都开 => cover_requested=1；任一关 => 0；
#   T5 窄而高 + 开封面：auto 隐藏封面、长文本省略为 …、文字行不被压没；
#   T6 宽而矮(200x14)：触发 compact 回退（info+controls 上下分区），info 铺满整宽；
#   T6b 宽而矮(200x22)：不触发 compact，classic 几何下元数据 2 子列、音频 1 子列
#       （classic info 内容区仅 4 行，音频块 4 行正好占满一列，这是可读下限的
#       预期结果，不代表音频多列能力失效）；
#   T6c 自定义 pw 布局(200x20)：不触发 compact，info 满宽且内容区 3 行，
#       元数据与音频各 2 子列（cols=2/2），补回原 T6 的音频多列覆盖；
#   T7 info_cover_priority 三态：auto/text-first 隐藏封面，cover-first 保留封面并裁文字；
#   T8 高度不足(100x20)：触发 compact 回退，5+4 行全部可见；
#   T8b 高度不足(100x21)：不触发 compact，按优先级裁剪（状态>标题>艺术家>模式>专辑；
#       采样率>位深>比特率>编码）。
#
# 判定依据：
#   · 画面事实：lifecycle-driver.py 把 pty 原始字节写入 out 文件，vt_grid.py
#     还原字符网格后断言标签在不在；
#   · 渲染事实：--debug 日志里的 [info_bar] 行给出 mask/metadata/audio/
#     cover_requested/cover_drawn。
#
# 用法：scripts/test/info-pane-e2e.sh [--bin <ter-music>] [--keep]
# 环境：ffmpeg、python3；本地前端模式，不需要会话总线/音频设备。

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

TM_BIN="${TM_BIN:-$REPO_ROOT/build/ter-music}"
KEEP=0
WORK_DIR=""

usage() { sed -n '2,26p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }

while [ $# -gt 0 ]; do
    case "$1" in
        --bin) TM_BIN="$2"; shift 2 ;;
        --keep) KEEP=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "未知参数: $1" >&2; usage; exit 2 ;;
    esac
done

PASS=0
FAIL=0
CASE_COLS=100
CASE_ROWS=30
ok()   { PASS=$((PASS + 1)); printf '  ok   %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf '  FAIL %s\n' "$1"; }
info() { printf -- '--- %s\n' "$1"; }

cleanup() {
    if [ "$KEEP" -eq 0 ] && [ -n "$WORK_DIR" ] && [ -d "$WORK_DIR" ]; then
        rm -rf "$WORK_DIR"
    fi
}
trap cleanup EXIT

[ -x "$TM_BIN" ] || { echo "错误：找不到可执行文件 $TM_BIN（用 --bin 指定）" >&2; exit 2; }
command -v ffmpeg >/dev/null 2>&1 || { echo "错误：需要 ffmpeg 造素材" >&2; exit 2; }
command -v python3 >/dev/null 2>&1 || { echo "错误：需要 python3" >&2; exit 2; }
[ -f "$SCRIPT_DIR/lifecycle-driver.py" ] || { echo "错误：缺少 lifecycle-driver.py" >&2; exit 2; }
[ -f "$SCRIPT_DIR/vt_grid.py" ] || { echo "错误：缺少 vt_grid.py" >&2; exit 2; }

DRIVER="$SCRIPT_DIR/lifecycle-driver.py"
VT="$SCRIPT_DIR/vt_grid.py"

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/tm-info-pane-XXXXXX")"
export HOME="$WORK_DIR/home"
export XDG_CONFIG_HOME="$HOME/.config"
export XDG_CACHE_HOME="$HOME/.cache"
export TER_MUSIC_LOG_DIR="$WORK_DIR/log"
export TER_MUSIC_SANDBOX=0
mkdir -p "$XDG_CONFIG_HOME/ter-music" "$XDG_CACHE_HOME" "$TER_MUSIC_LOG_DIR" "$WORK_DIR/music"

CONFIG="$XDG_CONFIG_HOME/ter-music/config.xml"
MUSIC="$WORK_DIR/music"

info "造素材"
ffmpeg -hide_banner -loglevel error -f lavfi \
    -i "sine=frequency=440:duration=1.2" \
    -metadata title="Info Pane E2E" -metadata artist="E2E Artist" \
    -metadata album="E2E Album" -c:a pcm_s16le -y "$MUSIC/e2e.wav" 2>/dev/null || {
    echo "错误：ffmpeg 造素材失败" >&2
    exit 2
}

# 封面/长文本素材：FLAC + 内嵌 PNG（attached_pic），标题/艺术家/专辑故意超长，
# 用来在窄窗格里触发尾部省略（…）。播放一次后 player_cover_path() 才有封面。
COVER_MUSIC="$WORK_DIR/cover-music"
mkdir -p "$COVER_MUSIC"
ffmpeg -hide_banner -loglevel error -f lavfi \
    -i "color=c=red:s=120x120:d=1" -frames:v 1 -y "$WORK_DIR/cover.png" 2>/dev/null || {
    echo "错误：ffmpeg 造封面素材失败" >&2
    exit 2
}
ffmpeg -hide_banner -loglevel error -f lavfi \
    -i "sine=frequency=440:duration=8" -i "$WORK_DIR/cover.png" \
    -map 0:a -map 1:v -c:a flac -c:v png -disposition:v attached_pic \
    -metadata title="A Very Long Track Title That Cannot Fit In A Narrow Pane 1234567890" \
    -metadata artist="A Very Long Artist Name For Ellipsis Testing 0987654321" \
    -metadata album="A Very Long Album Name For Ellipsis Testing ABCDEFGHIJ" \
    -y "$COVER_MUSIC/cover.flac" 2>/dev/null || {
    echo "错误：ffmpeg 造封面音轨失败" >&2
    exit 2
}
# BMP 内嵌封面：验证无扩展名临时文件不再让 image2 系 demuxer 选错格式。
BMP_COVER_MUSIC="$WORK_DIR/bmp-cover-music"
mkdir -p "$BMP_COVER_MUSIC"
ffmpeg -hide_banner -loglevel error -f lavfi \
    -i "color=c=blue:s=96x96:d=1" -frames:v 1 -c:v bmp -y "$WORK_DIR/cover.bmp" 2>/dev/null || {
    echo "错误：ffmpeg 造 BMP 封面素材失败" >&2
    exit 2
}
ffmpeg -hide_banner -loglevel error -f lavfi \
    -i "sine=frequency=440:duration=8" -i "$WORK_DIR/cover.bmp" \
    -map 0:a -map 1:v -c:a flac -c:v copy -disposition:v attached_pic \
    -metadata title="BMP Cover Track" -metadata artist="Cover Artist" \
    -y "$BMP_COVER_MUSIC/cover.flac" 2>/dev/null || {
    echo "错误：ffmpeg 造 BMP 内嵌封面音轨失败" >&2
    exit 2
}

# WebP 目录封面：FLAC 的 attached_pic 不认 image/webp MIME，因此用目录封面
# cover.webp 走 find_directory_cover -> cache_cover_source_file 的同一解码路径。
WEBP_COVER_MUSIC="$WORK_DIR/webp-cover-music"
mkdir -p "$WEBP_COVER_MUSIC"
ffmpeg -hide_banner -loglevel error -f lavfi \
    -i "color=c=green:s=96x96:d=1" -frames:v 1 -c:v libwebp -y "$WORK_DIR/cover.webp" 2>/dev/null || {
    echo "错误：ffmpeg 造 WebP 封面素材失败" >&2
    exit 2
}
ffmpeg -hide_banner -loglevel error -f lavfi \
    -i "sine=frequency=440:duration=8" -c:a flac -y "$WEBP_COVER_MUSIC/track.flac" 2>/dev/null || {
    echo "错误：ffmpeg 造 WebP 目录封面音轨失败" >&2
    exit 2
}
cp "$WORK_DIR/cover.webp" "$WEBP_COVER_MUSIC/cover.webp"

# 短标签封面素材：宽而矮/优先级用例只用“行数/封面”判定，避免长文本改变
# 两块的 desired width（长标签会把音频块挤成单子列，掩盖 5+4 全可见的验证）。
SHORT_COVER_MUSIC="$WORK_DIR/short-cover-music"
mkdir -p "$SHORT_COVER_MUSIC"
ffmpeg -hide_banner -loglevel error -f lavfi \
    -i "sine=frequency=440:duration=8" -i "$WORK_DIR/cover.png" \
    -map 0:a -map 1:v -c:a flac -c:v png -disposition:v attached_pic \
    -metadata title="Cover Track" -metadata artist="Cover Artist" \
    -metadata album="Cover Album" \
    -y "$SHORT_COVER_MUSIC/cover.flac" 2>/dev/null || {
    echo "错误：ffmpeg 造短标签封面音轨失败" >&2
    exit 2
}

write_config() {   # $1=mask $2=info_cover $3=album_cover [$4=info_cover_priority]
    local priority="${4:-0}"
    cat > "$CONFIG" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<ter-music-config version="9">
  <preferences>
    <ui_language>zh_CN</ui_language>
    <info_preset>2</info_preset>
    <info_fields>$1</info_fields>
    <info_show_cover>$2</info_show_cover>
    <show_album_cover>$3</show_album_cover>
    <info_cover_priority>$priority</info_cover_priority>
    <stop_core_on_exit>0</stop_core_on_exit>
  </preferences>
</ter-music-config>
EOF
}

run_case() {   # $1=name [$2=cols] [$3=rows] [$4=play(0/1)] [$5=music dir]
    local name="$1"
    local cols="${2:-100}" rows="${3:-30}" play="${4:-0}"
    CASE_COLS="$cols"; CASE_ROWS="$rows"
    local music="${5:-$MUSIC}"
    local ctl="$WORK_DIR/ctl-$name"
    local out="$WORK_DIR/out-$name"
    local log_dir="$TER_MUSIC_LOG_DIR/$name"
    local driver_pid

    rm -f "$ctl" "$out"
    mkdir -p "$log_dir"
    : > "$ctl"
    TER_MUSIC_LOG_DIR="$log_dir" \
        python3 "$DRIVER" drive "$TM_BIN" "$music" "$out" \
        --ctl "$ctl" --cols "$cols" --rows "$rows" --max-runtime 20 \
        -- --debug --frontend=local >/dev/null 2>&1 &
    driver_pid=$!
    sleep 1.6
    if [ "$play" = "1" ]; then
        # 列表首行在 SGR 行 3（标题行之后）；播放一次让封面进缓存。
        # 封面解码/缓存是异步的：最多等 5s 直到日志里出现 cover_drawn=1
        # （期望 cover_drawn=0 的用例会等满，但不影响判定）。
        printf 'key:<click:6:3>\n' >> "$ctl"
        local i
        for i in $(seq 1 20); do
            sleep 0.25
            grep -h "\[info_bar\]" "$log_dir"/*.log 2>/dev/null | tail -1 |
                grep -q "cover_drawn=1" && break
        done
    else
        sleep 0.4
    fi
    printf 'wait:0.5\nkill\n' >> "$ctl"
    wait "$driver_pid" 2>/dev/null || true

    if [ ! -s "$out" ]; then
        bad "$name：TUI 没有输出任何画面"
        return 1
    fi
    printf '%s' "$out"
}

has_text() {   # $1=needle $2=file（网格尺寸与最近一次 run_case 一致）
    python3 "$VT" --cols "$CASE_COLS" --rows "$CASE_ROWS" --has "$1" "$2" >/dev/null 2>&1
}

missing_text() {
    ! has_text "$1" "$2"
}

last_info_log() {
    grep -h "\[info_bar\]" "$TER_MUSIC_LOG_DIR"/"$1"/*.log 2>/dev/null | tail -1
}

last_compact_log() {   # $1=用例名：最近一条 compact 回退日志（含档位与触发窗格）
    grep -h "compact fallback active" "$TER_MUSIC_LOG_DIR"/"$1"/*.log 2>/dev/null | tail -1
}

no_compact_log() {     # $1=用例名：该用例全程未触发 compact 回退
    ! grep -q "compact fallback active" "$TER_MUSIC_LOG_DIR"/"$1"/*.log 2>/dev/null
}

# 断言信息窗格在屏幕网格上的边框几何（事实来自 pty 画面，不是日志自述）：
#   $1=标签 $2=画面文件 $3=顶边行 $4=底边行 $5=左列 $6=右列 $7=1 表示占满终端宽度
#   [$8=相邻窗格位置] below（默认，info 下方是控件区顶边）/ above（info 下方
#      没有控件区时，改查 info 上方是上一窗格的底边，且首行是它的顶边，
#      用来验证上下堆叠布局里 info 确实是最后一格）
# 最后一行必须仍有底部提示条（compact 不得吞掉 hint bar）。
check_info_geometry() {
    python3 - "$VT" "$2" "$CASE_COLS" "$CASE_ROWS" "$3" "$4" "$5" "$6" "${7:-0}" "$1" "${8:-below}" <<'PY'
import importlib.util
import sys

vt_path, path, cols, rows, top, bottom, left, right, full, label, neighbor = sys.argv[1:12]
cols, rows = int(cols), int(rows)
top, bottom, left, right = map(int, (top, bottom, left, right))
full = int(full)

spec = importlib.util.spec_from_file_location("vt_grid", vt_path)
vt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(vt)
screen = vt.Screen(rows, cols)
with open(path, "rb") as handle:
    screen.feed(handle.read())
grid = screen.grid


def cell(r, c):
    ch = grid[r][c]
    return " " if ch is None else ch


problems = []
for (r, c), want in (((top, left), "╭"), ((top, right), "╮"),
                     ((bottom, left), "╰"), ((bottom, right), "╯")):
    got = cell(r, c)
    if got != want:
        problems.append("(%d,%d) 期望 %r 实际 %r" % (r, c, want, got))
if neighbor == "below":
    if cell(bottom + 1, left) != "╭":
        problems.append("信息窗格下方（第 %d 行）不是控件区顶边" % (bottom + 1))
elif neighbor == "above":
    # 上下堆叠布局：info 之上应是上一窗格的底边，且上一窗格顶边落在首行，
    # 这样同时证明上一窗格的高度 = top 行（例如 T6c 的 playlist 14 行）。
    if cell(top - 1, left) != "╰":
        problems.append("信息窗格上方（第 %d 行）不是上一窗格底边" % (top - 1))
    if cell(0, left) != "╭" or cell(0, right) != "╮":
        problems.append("首行不是上一窗格顶边（(0,%d)/(0,%d)）" % (left, right))
else:
    problems.append("未知相邻窗格位置：%r" % neighbor)
if full:
    if right != cols - 1:
        problems.append("信息窗格应占满宽度（右边界 %d，实际 %d）" % (cols - 1, right))
else:
    if right >= cols - 1:
        problems.append("信息窗格不应占满宽度（右边界 %d）" % right)
hint = "".join(ch for ch in grid[rows - 1] if ch is not None)
if "f1:" not in hint:
    problems.append("底部提示条缺失：%r" % hint.rstrip())
if problems:
    sys.stderr.write("%s 几何不符：" % label + "；".join(problems) + "\n")
    sys.exit(1)
PY
}

# ── T1：state+title only ──────────────────────────────────────────
info "T1 info_fields=17（state+title）"
write_config 17 0 0
run_case t1 >/dev/null
T1="$WORK_DIR/out-t1"
if has_text '状态：' "$T1" && has_text '标题：' "$T1" &&
   missing_text '模式：' "$T1" && missing_text '采样率：' "$T1"; then
    ok "窗格只显示状态与标题"
else
    bad "窗格字段与 mask 不符"
fi
line="$(last_info_log t1)"
case "$line" in
    *"metadata=2"*"audio=0"*) ok "debug 行 metadata=2 audio=0" ;;
    *) bad "debug 行不符：${line:-<none>}" ;;
esac

# ── T2：format only ───────────────────────────────────────────────
info "T2 info_fields=128（format）"
write_config 128 0 0
run_case t2 >/dev/null
T2="$WORK_DIR/out-t2"
if has_text '采样率：' "$T2" && missing_text '状态：' "$T2"; then
    ok "窗格只显示音频块"
else
    bad "format-only 时仍出现/缺少错误字段"
fi
line="$(last_info_log t2)"
case "$line" in
    *"metadata=0"*"audio=4"*) ok "debug 行 metadata=0 audio=4" ;;
    *) bad "debug 行不符：${line:-<none>}" ;;
esac

# ── T3：full ─────────────────────────────────────────────────────
info "T3 info_fields=2047（全量）"
write_config 2047 0 0
run_case t3 >/dev/null
T3="$WORK_DIR/out-t3"
if has_text '状态：' "$T3" && has_text '模式：' "$T3" &&
   has_text '标题：' "$T3" && has_text '艺术家：' "$T3" &&
   has_text '专辑：' "$T3" && has_text '采样率：' "$T3"; then
    ok "全量字段都出现"
else
    bad "全量字段缺失"
fi
line="$(last_info_log t3)"
case "$line" in
    *"metadata=5"*"audio=4"*) ok "debug 行 metadata=5 audio=4" ;;
    *) bad "debug 行不符：${line:-<none>}" ;;
esac

# ── T4：封面双开关 ───────────────────────────────────────────────
info "T4 封面请求开关"
write_config 2047 1 1
run_case t4a >/dev/null
line="$(last_info_log t4a)"
case "$line" in
    *"cover_requested=1"*) ok "两个开关都开 => cover_requested=1" ;;
    *) bad "cover_requested 应为 1：${line:-<none>}" ;;
esac

write_config 2047 0 1
run_case t4b >/dev/null
line="$(last_info_log t4b)"
case "$line" in
    *"cover_requested=0"*) ok "info_show_cover=0 => cover_requested=0" ;;
    *) bad "cover_requested 应为 0：${line:-<none>}" ;;
esac

write_config 2047 1 0
run_case t4c >/dev/null
line="$(last_info_log t4c)"
case "$line" in
    *"cover_requested=0"*) ok "show_album_cover=0 => cover_requested=0" ;;
    *) bad "cover_requested 应为 0：${line:-<none>}" ;;
esac

# ── T5：窄而高 + 开封面（auto）→ 隐藏封面、文字省略而不是压没 ─────
info "T5 窄而高 + 开封面：auto 隐藏封面，长文本尾部省略"
write_config 2047 1 1 0
run_case t5 50 30 1 "$COVER_MUSIC" >/dev/null
T5="$WORK_DIR/out-t5"
line="$(last_info_log t5)"
case "$line" in
    *"metadata=5/5"*"cover_requested=1"*"cover_drawn=0"*"cover_priority=0"*"stacked=1"*)
        ok "窄而高：封面按 auto 隐藏，5 行元数据全保留（stacked=1）" ;;
    *) bad "窄而高布局不符：${line:-<none>}" ;;
esac
if has_text '状态：' "$T5" && has_text '标题：' "$T5"; then
    ok "窄窗格文字行仍以标签呈现（未被封面挤没）"
else
    bad "窄窗格文字行缺失"
fi
if has_text '…' "$T5"; then
    ok "超长标题/艺术家尾部省略为 …（不是溢出/截断到不可读）"
else
    bad "窄窗格没有出现省略号 …"
fi
if missing_text '采样率：' "$T5"; then
    ok "窄而高放不下音频块时（audio=0/4）不画半截标签"
else
    bad "窄而高仍画了音频标签"
fi

# ── T6：宽而矮 → compact 回退 + 块内多列流动 ─────────────────────
# 200x14 主区域只剩 13 行，classic 几何下 info 只有 136x4（内容区 2 行），
# 低于可读下限 12x3，所以按规格触发 compact：info/controls 改为上下各半、
# 占满整宽。info 变高变宽后元数据铺 2 子列、音频 1 子列。
info "T6 宽而矮(200x14)：触发 compact 回退，info 铺满整宽（元数据 2 列/音频 1 列）"
write_config 2047 1 1 0
run_case t6 200 14 1 "$SHORT_COVER_MUSIC" >/dev/null
T6="$WORK_DIR/out-t6"
line="$(last_info_log t6)"
compact="$(last_compact_log t6)"
case "$compact" in
    *"14x200"*"tier=info+controls"*"trigger=info"*)
        ok "200x14：info 仅 136x4 不可读，compact 档位 info+controls" ;;
    *) bad "compact 判定不符：${compact:-<none>}" ;;
esac
case "$line" in
    *"metadata=5/5"*"audio=4/4"*"stacked=0"*"cols=2/1"*)
        ok "compact 下元数据 5 行铺 2 子列、音频 4 行铺 1 子列（cols=2/1）" ;;
    *) bad "compact 下多列流动不符：${line:-<none>}" ;;
esac
# compact 档位 info+controls：info 占满 200 列、位于 0–5 行，控件区紧接第 6 行。
if check_info_geometry t6 "$T6" 0 5 0 199 1; then
    ok "compact 几何：信息窗格铺满整宽（0–5 行），控件区紧随其下"
else
    bad "compact 几何不符（信息窗格未铺满整宽/未与控件区相邻）"
fi
if has_text '专辑：' "$T6" && has_text '编码：' "$T6"; then
    ok "compact 多列流动后低优先级字段（专辑/编码）仍可见"
else
    bad "compact 多列流动后仍缺字段"
fi

# ── T6b：宽而矮但高度够 → 不触发 compact，classic 几何下的块内列数 ─
# 200x22 主区域 21 行，classic 下 info 为 136x6（内容区 4 行）已可读，不应回退。
# 元数据 5 行铺 2 子列（3+2 行）；音频 4 行在 4 行内容区里只能铺 1 子列——
# audio=1 是内容区高度的预期结果（可读下限），不是音频多列能力失效；音频多列
# 覆盖由 T6c 的 200x20 pw 布局（info 内容区 3 行但满宽 200 列）恢复为 cols=2/2。
info "T6b 宽而矮(200x22)：不触发 compact，classic 几何（元数据 2 列/音频 1 列）"
write_config 2047 1 1 0
run_case t6b 200 22 1 "$SHORT_COVER_MUSIC" >/dev/null
T6B="$WORK_DIR/out-t6b"
line="$(last_info_log t6b)"
if no_compact_log t6b; then
    ok "200x22：所有 visible 窗格均达可读下限，未触发 compact 回退"
else
    bad "200x22 不应触发 compact，实际：$(last_compact_log t6b)"
fi
case "$line" in
    *"metadata=5/5"*"audio=4/4"*"cover_requested=1"*"stacked=0"*"cols=2/1"*)
        ok "classic 几何下元数据 5 行铺 2 子列、音频 4 行铺 1 子列（cols=2/1），封面仍请求" ;;
    *) bad "classic 几何列数不符：${line:-<none>}" ;;
esac
# classic 左侧栏宽 680‰ = 136 列：info 位于 10–15 行，且不应占满整宽。
if check_info_geometry t6b "$T6B" 10 15 0 135 0; then
    ok "classic 几何：信息窗格宽 136 列（10–15 行），控件区紧随其下"
else
    bad "classic 几何不符（信息窗格宽度/位置异常）"
fi
if has_text '专辑：' "$T6B" && has_text '编码：' "$T6B"; then
    ok "classic 几何下低优先级字段（专辑/编码）仍可见"
else
    bad "classic 几何下仍缺字段"
fi

# ── T6c：自定义上下堆叠布局 → 不触发 compact，恢复音频多列覆盖 ─────
# 原 T6 在 200x14 的 cols=3/2 已被 compact 规格取代：compact 下 info 内容区
# 只有 4 行，音频 4 行只能铺 1 子列，音频多列能力就失去了覆盖。这里通过
# TER_MUSIC_LAYOUTS 注入上下堆叠布局 pw（playlist 上 750‰、info 下 250‰）：
# 200x20 时 playlist 14 行、info 5 行（内容 3 行），两者都高于可读下限，不触发
# compact；info 满宽 200 列，元数据 5 行铺 2 子列、音频 4 行铺 2 子列，恢复
# cols=2/2 的音频多列覆盖，且不依赖 compact 或测试专用开关。
info "T6c 自定义 pw 布局(200x20)：不触发 compact，音频块恢复 2 子列"
PW_LAYOUTS="$WORK_DIR/layouts-pw.json"
cat > "$PW_LAYOUTS" <<'JSON'
{"version":2,"default":"pw","layouts":[{"id":"pw","name":"PW","tree":{"split":"col","ratio":750,"children":[{"pane":"playlist"},{"pane":"info"}]}}]}
JSON
write_config 2047 1 1 0
TER_MUSIC_LAYOUTS="$PW_LAYOUTS" run_case t6c 200 20 1 "$SHORT_COVER_MUSIC" >/dev/null
T6C="$WORK_DIR/out-t6c"
line="$(last_info_log t6c)"
if no_compact_log t6c; then
    ok "200x20 pw 布局：14 行 playlist + 5 行 info 均达可读下限，未触发 compact"
else
    bad "200x20 pw 布局不应触发 compact，实际：$(last_compact_log t6c)"
fi
if grep -hq "Selected layout 'pw'" "$TER_MUSIC_LOG_DIR"/t6c/*.log 2>/dev/null; then
    ok "自定义布局生效：启动时选中 TER_MUSIC_LAYOUTS 提供的 pw"
else
    bad "未选中自定义布局 pw（TER_MUSIC_LAYOUTS 未生效？）"
fi
case "$line" in
    *"metadata=5/5"*"audio=4/4"*"cover_requested=1"*"stacked=0"*"cols=2/2"*)
        ok "pw 布局下元数据与音频各铺 2 子列（cols=2/2），封面仍请求" ;;
    *) bad "pw 布局列数不符（期望 cols=2/2）：${line:-<none>}" ;;
esac
# info 是上下堆叠布局的最后一格：位于 14–18 行、占满 200 列、上方紧接
# playlist 的底边（第 13 行）、首行是 playlist 顶边（即 playlist 共 14 行）。
if check_info_geometry t6c "$T6C" 14 18 0 199 1 above; then
    ok "pw 几何：playlist 14 行在上、info 5 行占满整宽，底部提示条保留"
else
    bad "pw 几何不符（playlist/info 行数或宽度异常）"
fi
if has_text '专辑：' "$T6C" && has_text '编码：' "$T6C"; then
    ok "pw 布局下低优先级字段（专辑/编码）仍可见"
else
    bad "pw 布局下仍缺字段"
fi

# ── T7：info_cover_priority 三态 ─────────────────────────────────
info "T7 info_cover_priority=0/1/2 行为差异"
write_config 2047 1 1 0
run_case t7a 60 40 1 "$SHORT_COVER_MUSIC" >/dev/null
line="$(last_info_log t7a)"
case "$line" in
    *"metadata=5/5"*"cover_drawn=0"*"cover_priority=0"*)
        ok "auto(0)：60x40 下隐藏封面保住全部文字" ;;
    *) bad "auto(0) 行为不符：${line:-<none>}" ;;
esac
write_config 2047 1 1 1
run_case t7b 60 40 1 "$SHORT_COVER_MUSIC" >/dev/null
line="$(last_info_log t7b)"
case "$line" in
    *"metadata=5/5"*"cover_drawn=0"*"cover_priority=1"*)
        ok "text-first(1)：同样以文字优先（封面隐藏）" ;;
    *) bad "text-first(1) 行为不符：${line:-<none>}" ;;
esac
write_config 2047 1 1 2
run_case t7c 60 40 1 "$SHORT_COVER_MUSIC" >/dev/null
T7C="$WORK_DIR/out-t7c"
line="$(last_info_log t7c)"
case "$line" in
    *"metadata=1/5"*"cover_drawn=1"*"cover_priority=2"*)
        ok "cover-first(2)：保留封面，文字按优先级裁到 1 行" ;;
    *) bad "cover-first(2) 行为不符：${line:-<none>}" ;;
esac
if missing_text '标题：' "$T7C" && has_text '状态：' "$T7C"; then
    ok "cover-first 下只保留最高优先级的状态行"
else
    bad "cover-first 下裁剪的可见行不符"
fi

# ── T8：高度不足 → compact 回退（100x20） ───────────────────────
# 100x20 主区域 19 行：classic 下 info 为 68x5（内容区 3 行）已可读，
# 但频谱窗格只有 32x3，低于 8x2 内容区加边框后的 10x4 窗格下限，所以触发
# compact：info 变成整宽 100x9（内容区 7 行），5+4 行不再需要按优先级裁剪。
info "T8 高度不足(100x20)：触发 compact 回退，5+4 行全部可见"
write_config 2047 0 0 0
run_case t8 100 20 0 >/dev/null
T8="$WORK_DIR/out-t8"
line="$(last_info_log t8)"
compact="$(last_compact_log t8)"
case "$compact" in
    *"20x100"*"tier=info+controls"*"trigger=spectrum"*)
        ok "100x20：频谱窗格 32x3 不可读，compact 档位 info+controls" ;;
    *) bad "compact 判定不符：${compact:-<none>}" ;;
esac
case "$line" in
    *"metadata=5/5"*"audio=4/4"*"stacked=0"*"cols=1/1"*)
        ok "compact 下信息窗格变高：元数据 5/5、音频 4/4 全部可见" ;;
    *) bad "compact 下行数不符：${line:-<none>}" ;;
esac
# compact 档位 info+controls：info 占满 100 列、位于 0–8 行，控件区紧接第 9 行。
if check_info_geometry t8 "$T8" 0 8 0 99 1; then
    ok "compact 几何：信息窗格铺满整宽（0–8 行），控件区紧随其下"
else
    bad "compact 几何不符（信息窗格未铺满整宽/未与控件区相邻）"
fi
if has_text '状态：' "$T8" && has_text '标题：' "$T8" && has_text '艺术家：' "$T8" &&
   has_text '模式：' "$T8" && has_text '专辑：' "$T8"; then
    ok "compact 下整块元数据（状态/标题/艺术家/模式/专辑）都可见"
else
    bad "compact 下元数据缺失"
fi
if has_text '采样率：' "$T8" && has_text '位深：' "$T8" && has_text '比特率：' "$T8" &&
   has_text '编码：' "$T8"; then
    ok "compact 下整块音频（采样率/位深/比特率/编码）都可见"
else
    bad "compact 下音频块缺失"
fi

# ── T8b：高度不足但全部可读 → 不触发 compact，按优先级裁剪 ───────
# 100x21 主区域 20 行：classic 下 info 68x5、频谱 32x4 都达可读下限，不应回退；
# 用于保留原 T8 的“按优先级裁剪”覆盖（旧实现会先丢专辑/艺术家，必须仍先裁
# 模式/专辑与编码）。
info "T8b 高度不足(100x21)：不触发 compact，按优先级裁剪"
write_config 2047 0 0 0
run_case t8b 100 21 0 >/dev/null
T8B="$WORK_DIR/out-t8b"
line="$(last_info_log t8b)"
if no_compact_log t8b; then
    ok "100x21：所有 visible 窗格均达可读下限，未触发 compact 回退"
else
    bad "100x21 不应触发 compact，实际：$(last_compact_log t8b)"
fi
case "$line" in
    *"metadata=3/5"*"audio=3/4"*)
        ok "100x21 高度不足：保留元数据 3/5、音频 3/4 行" ;;
    *) bad "高度裁剪行数不符：${line:-<none>}" ;;
esac
# classic 左侧栏宽 680‰ = 68 列：info 位于 10–14 行，且不应占满整宽。
if check_info_geometry t8b "$T8B" 10 14 0 67 0; then
    ok "classic 几何：信息窗格宽 68 列（10–14 行），控件区紧随其下"
else
    bad "classic 几何不符（信息窗格宽度/位置异常）"
fi
if has_text '状态：' "$T8B" && has_text '标题：' "$T8B" && has_text '艺术家：' "$T8B"; then
    ok "高优先级元数据（状态/标题/艺术家）保留"
else
    bad "高优先级元数据缺失"
fi
if missing_text '模式：' "$T8B" && missing_text '专辑：' "$T8B"; then
    ok "低优先级元数据（模式/专辑）先被裁掉（旧实现会先丢专辑/艺术家）"
else
    bad "低优先级元数据没有被优先裁掉"
fi
if has_text '采样率：' "$T8B" && has_text '位深：' "$T8B" && has_text '比特率：' "$T8B" &&
   missing_text '编码：' "$T8B"; then
    ok "音频块按 采样率>位深>比特率>编码 裁剪"
else
    bad "音频块裁剪顺序不符"
fi

# ── T9：BMP 内嵌封面 / WebP 目录封面 ─────────────────────────────
info "T9 BMP 内嵌 / WebP 目录封面解码为 JPEG"
write_config 2047 1 1 2
run_case t9bmp 100 30 1 "$BMP_COVER_MUSIC" >/dev/null
line="$(last_info_log t9bmp)"
case "$line" in
    *"cover_drawn=1"*)
        ok "BMP 内嵌封面：cover_drawn=1" ;;
    *) bad "BMP 内嵌封面未解码：${line:-<none>}" ;;
esac
run_case t9webp 100 30 1 "$WEBP_COVER_MUSIC" >/dev/null
line="$(last_info_log t9webp)"
case "$line" in
    *"cover_drawn=1"*)
        ok "WebP 目录封面：cover_drawn=1" ;;
    *) bad "WebP 目录封面未解码：${line:-<none>}" ;;
esac

info "结果"
printf '%d 通过, %d 失败\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ]
