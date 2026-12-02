/**
 * @file ui.c
 * @brief UI 框架层 — 初始化、事件循环、资源清理
 *
 * 各渲染模块已拆分到独立文件：
 *   - layout.c        : 窗口布局创建
 *   - visualizer.c    : 频谱可视化/专辑封面
 *   - controls.c      : 控制栏按钮/激活
 *   - progress_ui.c   : 进度条更新
 *   - playlist_render.c : 播放列表内容渲染
 *   - mouse.c         : 鼠标事件处理
 *
 * @author 燕戏竹林 (yxzl666xx@outlook.com)
 * @date 2026-06-02
 */

#include "types.h"
#include "ui/ui.h"
#include "core/core.h"
#include "info/info.h"
#include "player/player.h"
#include "i18n/i18n.h"
#include "ui/dialog.h"
#include "audio/audio.h"
#include "playlist/playlist.h"
#include "config/config.h"
#include "media/session.h"
#include "ui/lyrics.h"
#include "ui/keymap.h"
#include "ui/vinyl.h"
#include "ui/menus.h"
#include "library/library.h"
#include "library/browser/browser.h"
#include "ui/cover/album_cover.h"
#include "search/search.h"
#include "ui/scrollbar.h"
#include "remote/remote.h"
#include "logger/logger.h"
#include "audio/play_queue.h"
#include "ui/menu_internal.h"
#include "ui/context_menu.h"
#include "ui/layout.h"
#include "ui/layout_editor.h"
#include "ui/menu_anim.h"
#include "ui/rainbow.h"
#include "ui/tty_guard.h"
#include "ui/remote_view.h"
#include "ui/appearance.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <ncursesw/ncurses.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ctype.h>
#include <limits.h>
#include <wchar.h>
#include <wctype.h>

/* ncurses 5.x（EL7，mouse version 1）没有第 5 键，滚轮下滚退化为不可用。 */
#ifndef BUTTON5_PRESSED
#define BUTTON5_PRESSED 0
#endif
#include <locale.h>
#include <langinfo.h>
#include <math.h>
#include <pthread.h>
#include <time.h>
#include <stdint.h>
#include <termios.h>

/* ── Forward declarations from split modules ── */
extern void render_playlist_content(void);
extern void render_controls(void);
extern void create_layout(void);
extern void render_visualizer_with_album_cover(void);
extern void seek_relative_seconds(int delta_seconds);
extern void format_display_text(char *dest, size_t dest_size, const char *src, int width, int pad);
extern void sanitize_ascii_text(char *dest, size_t dest_size, const char *src);
extern int g_playlist_tab_mode;
extern int g_queue_selected_index;
extern int g_saved_browser_index;


uint64_t get_ui_time_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

/* ============================================================
 * Global window variables
 * ============================================================ */

WINDOW *win_playlist;
WINDOW *win_info;
WINDOW *win_controls;
WINDOW *win_spectrum;
WINDOW *win_lyrics;
WINDOW *win_vinyl;

/* ── Lyric cursor mode ── */
int g_lyric_cursor_mode = 0;
int g_lyric_cursor_index = -1;

/* ── UI refresh state ── */
static pthread_mutex_t g_ui_request_mutex = PTHREAD_MUTEX_INITIALIZER;
static int g_pending_ui_mask = 0;

/* ── ASCII fallback flag ── */
int g_ascii_fallback_ui = 0;

/* use_default_colors() 是否成功；流光彩蛋据此决定透明背景或黑回退。 */
static int g_default_colors_ok = 0;

/* ── Const values ──
 * 快进/音量步进量已上移到 ui.h（UI_SEEK_STEP_SECONDS / UI_VOLUME_STEP_PERCENT）：
 * 控制区窗格的滚轮要用同一份，不能在两个文件里各写一个魔数。 */
#define UI_INPUT_TIMEOUT_MS 40
/* 菜单动画激活时的输入轮询间隔：1ms 轮询只是调度上限，实际帧数受终端
 * 输出与格子位置变化约束；getch 返回后立刻恢复 40ms，避免嵌套输入框继承。 */
#define UI_MENU_ANIM_INPUT_TIMEOUT_MS 1
#define ESC_TIMEOUT_MS 3000

/* ============================================================
 * Locale / UTF-8 helpers
 * ============================================================ */

/* ensure_utf8_locale() 见 ui/utf8.c（公开给非 TUI 模块复用） */

static int locale_uses_utf8(void)
{
    const char *codeset = nl_langinfo(CODESET);
    if (!codeset) return 0;
    return strcasecmp(codeset, "UTF-8") == 0 || strcasecmp(codeset, "UTF8") == 0;
}

static int locale_supports_cjk_width(void)
{
    static const char *sample = "中";
    mbstate_t state;
    memset(&state, 0, sizeof(state));
    wchar_t wc = 0;
    size_t len = mbrtowc(&wc, sample, strlen(sample), &state);
    if (len == (size_t)-1 || len == (size_t)-2 || len == 0) return 0;
    return wcwidth(wc) == 2;
}

static int terminal_needs_ascii_fallback(void)
{
    const char *term = getenv("TERM");
    const char *force_ascii = getenv("TER_MUSIC_FORCE_ASCII");
    const char *force_utf8  = getenv("TER_MUSIC_FORCE_UTF8");

    if (force_utf8  && strcmp(force_utf8,  "1") == 0) return 0;
    if (force_ascii && strcmp(force_ascii, "1") == 0) return 1;
    if (!locale_uses_utf8()) return 1;
    if (MB_CUR_MAX <= 1 || !locale_supports_cjk_width()) return 1;
    if (!term || term[0] == '\0') return 0;
    if (strcmp(term, "dumb") == 0) return 1;
    return 0;
}

/* ============================================================
 * UTF-8 next character helper
 * ============================================================ */

size_t utf8_next_char(const char *src, wchar_t *wc_out, int *width_out)
{
    mbstate_t state;
    memset(&state, 0, sizeof(state));
    wchar_t wc = 0;
    size_t char_len = mbrtowc(&wc, src, MB_CUR_MAX, &state);
    if (char_len == (size_t)-1 || char_len == (size_t)-2) {
        wc = (unsigned char)src[0];
        char_len = 1;
    } else if (char_len == 0) {
        if (wc_out)   *wc_out = L'\0';
        if (width_out) *width_out = 0;
        return 0;
    }

    int width = wcwidth(wc);
    if (width < 0) width = 1;
    if (wc_out)   *wc_out = wc;
    if (width_out) *width_out = width;
    return char_len;
}

/* ============================================================
 * Refresh system
 * ============================================================ */

void request_ui_refresh(int dirty_mask)
{
    if (dirty_mask == 0) return;
    pthread_mutex_lock(&g_ui_request_mutex);
    g_pending_ui_mask |= dirty_mask;
    pthread_mutex_unlock(&g_ui_request_mutex);
}

void process_pending_ui_refresh(void)
{
    int dirty_mask = 0;
    pthread_mutex_lock(&g_ui_request_mutex);
    dirty_mask = g_pending_ui_mask;
    g_pending_ui_mask = 0;
    pthread_mutex_unlock(&g_ui_request_mutex);

    if (dirty_mask == 0 || g_current_view != VIEW_MAIN) return;

    if (dirty_mask & UI_DIRTY_PLAYLIST) render_playlist_content();
    if (dirty_mask & UI_DIRTY_INFO)     render_info_bar();
    if (dirty_mask & UI_DIRTY_CONTROLS) render_controls();
    if (dirty_mask & UI_DIRTY_LYRICS)   { render_lyrics(); render_vinyl_pane(); }
}

/* ============================================================
 * 弹层覆盖期间的刷新门控
 * ============================================================ */

/* 控制区下拉菜单（g_popup）是盖在窗格之上的独立 WINDOW。它展开期间，
 * 歌词/黑胶/频谱的节拍刷新若照常 wrefresh，就会把弹层像素擦掉；而弹层只是
 * 临时 UI，让被它遮住的窗格反复重画也不划算。这里的做法是“冻结 + 补渲染”：
 *   - 冻结期间后端（播放器、歌词高亮、进度）照常推进，前端渲染入口只记一笔
 *     待刷新标志，不碰终端；
 *   - 弹层关闭时用关闭时刻的最新快照补渲染一次，再走既有的整帧合成。
 * 与 update_progress_bar() 里“弹出菜单时仅保留逻辑计算”的既有语义一致。
 * 只影响主视图的歌词/黑胶/频谱窗格；右键菜单与退场 ghost 仍走既有 reassert。 */
static int g_overlay_refresh_frozen;
static int g_overlay_refresh_pending;

void ui_overlay_refresh_begin(void)
{
    g_overlay_refresh_frozen = 1;
}

void ui_overlay_refresh_end(void)
{
    g_overlay_refresh_frozen = 0;
}

int ui_overlay_refresh_active(void)
{
    return g_overlay_refresh_frozen;
}

int ui_overlay_refresh_deferred(void)
{
    if (!g_overlay_refresh_frozen) {
        return 0;
    }
    g_overlay_refresh_pending = 1;
    return 1;
}

int ui_overlay_refresh_flush(void)
{
    if (!g_overlay_refresh_pending) {
        return 0;
    }
    g_overlay_refresh_pending = 0;
    if (g_current_view != VIEW_MAIN) {
        return 0;
    }
    /* 只画“关闭时刻”的当前状态，不补播冻结期间的历史帧。 */
    render_lyrics();
    render_vinyl_pane();
    render_spectrum_pane();
    return 1;
}

/* ============================================================
 * ncurses initialization
 * ============================================================ */

/* stderr 守卫状态：>=0 表示 fd2 已被改道，值为保存的真实 stderr fd */
static int g_saved_stderr_fd = -1;

/* TUI 期间的 stderr 守卫（只改道 fd2，**绝不改道 fd1**）。
 *
 * fd1 不可改道：ncurses 自身经 stdout 输出，实测 initscr() 之后把 fd1
 * dup2 到 /dev/null 会让界面立即冻结，因此 stdout 侧的污染（audio.c 的
 * 后端名 printf）走定向修复覆盖，不碰 fd1。
 * fd2 改道用于拦截第三方库与遗留 stderr 写入：FFmpeg 扫描日志、libxml2
 * 的 config.xml 缺失警告等在 initscr() 之后落到提示条行的输出。
 * --debug 时改道到调试日志 fd（logger_output_fd()），否则丢进 /dev/null。
 * 幂等：已守卫时直接返回；任何一步失败都收干净 dup 的 fd，保持未守卫状态。 */
static void ui_guard_stdio(void)
{
    if (g_saved_stderr_fd >= 0) return;

    int fd = dup(STDERR_FILENO);
    if (fd < 0) return; /* dup 失败即放弃，不改道 */

    int target = logger_output_fd();
    int opened_fd = -1;
    if (target < 0) {
        opened_fd = open("/dev/null", O_WRONLY);
        target = opened_fd;
    }
    if (target < 0 || dup2(target, STDERR_FILENO) < 0) {
        /* 失败路径：把已持有的 fd 全部收干净，保持未守卫状态 */
        if (opened_fd >= 0) close(opened_fd);
        close(fd);
        return;
    }
    if (opened_fd >= 0) close(opened_fd); /* dup2 已复制引用，临时 fd 可关 */
    g_saved_stderr_fd = fd;
}

/* 恢复真实 stderr（幂等）：退出路径与崩溃处理器在打印错误前调用，
 * 保证 fprintf(stderr, …) / backtrace_symbols_fd(…, STDERR_FILENO)
 * 仍能输出到真实终端。 */
void ui_restore_stdio(void)
{
    if (g_saved_stderr_fd < 0) return;
    fflush(stderr);
    dup2(g_saved_stderr_fd, STDERR_FILENO);
    close(g_saved_stderr_fd);
    g_saved_stderr_fd = -1;
}

void init_ncurses(void)
{
    log_info("ui", "Initializing ncurses");
    ensure_utf8_locale();
    g_ascii_fallback_ui = terminal_needs_ascii_fallback();

    if (isatty(STDOUT_FILENO)) {
        printf("\033%%G");
        fflush(stdout);
    }


    initscr();
    cbreak();
    /* cbreak() 不清 IXON：终端的软件流控会吞掉 Ctrl+Q/Ctrl+S，使这两个
     * 合法键名（keyname 允许 ctrl+q / ctrl+s）永远收不到。全屏 TUI 不需要
     * XON/XOFF，关掉它们；ISIG 保持开启，Ctrl+C 仍按信号退出。 */
    {
        struct termios tio;
        if (tcgetattr(STDIN_FILENO, &tio) == 0) {
            tio.c_iflag &= ~(IXON | IXOFF);
            tcsetattr(STDIN_FILENO, TCSANOW, &tio);
        }
    }
    noecho();
    keypad(stdscr, TRUE);
    /* 单独 Esc 的识别延迟：ncurses 默认约 1s，右键菜单按 Esc 会明显迟滞。
     * 100ms 足够区分 Esc 与转义序列，也远小于本程序 ESC+数字链的 3s 窗口。 */
    set_escdelay(100);
    /* 鼠标上报：主键点击（单击/双击/三击/release，均归一成一次点击）+
     * 中键点击 + 右键按下 + 滚轮。
     * 滚轮在 xterm 协议里只有 BUTTON4/BUTTON5_PRESSED（无 release 语义），
     * 横向滚轮 BUTTON6/BUTTON7 有意不申请——本程序没有横向滚动区域。
     * 右键只申请 BUTTON3_PRESSED：按下即一条事件，不依赖终端合成 CLICKED，
     * 不会出现"press+click 两条"让刚开的右键菜单立刻被第二条关掉。
     * 中键申请 CLICKED/DOUBLE/TRIPLE + RELEASED：它是右键被终端自家菜单占住
     * 时的鼠标备选（deepin-terminal 会原样转发中键且不弹自家菜单）。与左键
     * 同理，不申请 BUTTON2_PRESSED：同格按下/松开由 ncurses 合成 CLICKED，
     * 跨格时只多一条 RELEASED，normalize 只认这两类，一次点击只开一次。
     * 修饰位（BUTTON_SHIFT/BUTTON_ALT/BUTTON_CTRL）有意不申请：ncurses 只在
     * 事件与掩码有交集时投递，修饰位会随 bstate 一起保留，不需要为了收修饰位
     * 而把它们加进掩码。normalize 只让 Ctrl/Alt+左键读修饰位（且只对会转发
     * 修饰位的终端有效；deepin-terminal 会剥掉修饰位，故那里请用中键）；
     * 带修饰的右键/中键一律不认，留给终端/窗口管理器，避免同一组合键出现
     * 两张菜单、overlay 状态与屏幕所见脱节。
     * REPORT_MOUSE_POSITION 同样不申请：鼠标移动会淹没事件循环，且界面
     * 不需要 hover 状态。 */
    mousemask(BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED | BUTTON1_TRIPLE_CLICKED |
              BUTTON1_RELEASED |
              BUTTON2_CLICKED | BUTTON2_DOUBLE_CLICKED | BUTTON2_TRIPLE_CLICKED |
              BUTTON2_RELEASED |
              BUTTON3_PRESSED |
              BUTTON4_PRESSED | BUTTON5_PRESSED, NULL);
    curs_set(0);
    clear();

    if (has_colors()) {
        start_color();
        g_default_colors_ok =
            (use_default_colors() == OK);  /* enable -1 for transparent bg */
        assume_default_colors(-1, -1);  /* pair 0 also uses terminal defaults */
        init_pair(COLOR_PAIR_BORDER,    COLOR_CYAN,   -1);  /* transparent bg */
        init_pair(COLOR_PAIR_PLAYLIST,  COLOR_WHITE,  -1);
        init_pair(COLOR_PAIR_CONTROLS,  COLOR_YELLOW, -1);
        init_pair(COLOR_PAIR_LYRICS,    COLOR_GREEN,  -1);
        init_pair(COLOR_PAIR_SIDEBAR,   COLOR_CYAN,   -1);
    init_pair(COLOR_PAIR_HIGHLIGHT, COLOR_BLACK,  COLOR_WHITE);
    }

        bkgdset(' ' | COLOR_PAIR(0));  /* transparent bg via border pair */
        ui_guard_stdio();  /* initscr 之后改道 fd2：拦截第三方库/遗留 stderr 输出污染提示条 */
        clear();
        /* 颜色/尺寸就绪后探测菜单动画档位（full/reduced/off）。 */
        ui_menu_anim_init();
        /* 终端输出守卫：只在玲珑容器内启用（ll-box 冷启动转发缺陷的
         * 降触发/检测/恢复），直跑路径零输出零行为变化。 */
        ui_tty_guard_init();
}

/* 彩蛋只改前景；背景统一透明，终端不支持默认色时回退黑。 */
int ui_transparent_background(void)
{
    return g_default_colors_ok ? -1 : COLOR_BLACK;
}

/* ============================================================
 * Event loop
 * ============================================================ */

/* 把门面的修订号变化翻译成界面脏标记：事件循环里没有任何回调风暴，
 * 远程后端的异步到达也走同一条路径。 */
/* 按**内容下标**播放：前端把下标翻译成队列位置后经门面下发。
 * 队列过期（列表编辑过、尚未重推）时先整表重推再定位，保证远程模式播对曲目。
 * 导出的播放入口统一走这里，避免各界面入口把内容下标当队列位置盲下发。 */
void ui_play_track_index(int track_index)
{
    if (track_index < 0) {
        return;
    }
    char path[MAX_PATH_LEN];
    if (playlist_get_track_path(track_index, path, sizeof(path)) != 0) {
        return;
    }
    int position = player_queue_find(path);
    if (position < 0) {
        /* 不在队列里（例如刚被列表编辑过）：整表重推后再找一次 */
        player_queue_push();
        position = player_queue_find(path);
    }
    if (position >= 0) {
        player_queue_play(position);
    }
}

/* 主视图"当前列表"的选中项移动一格：键盘上下键与播放列表窗格滚轮共用。
 *
 * 形态判定按**状态**而非按键：搜索态用命中下标，播放队列页用队列下标，
 * 其余用播放列表/文件树下标。这与改动前四个 case 的行为逐条一致
 * （键盘在搜索态只会解析到 search.up/down，见主循环的上下文选择），
 * 所以提取不改变任何按键语义。
 *
 * 边界钳制在这里做，越界不重绘；滚动偏移本身由各窗格的渲染函数按选中项
 * 推导（clamp_playlist_start / get_playlist_scroll_offset），因此
 * "滚轮移动选中项"就等价于"滚动"，不需要引入第二份滚动状态。 */
void ui_move_main_list_selection(int delta, int guard_lyric_cursor)
{
    if (guard_lyric_cursor && g_lyric_cursor_mode && player_lyrics_total() > 0) {
        return;
    }

    if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE) {
        int next = g_queue_selected_index + delta;
        if (next < 0) next = 0;
        if (next > player_queue_count() - 1) next = player_queue_count() - 1;
        if (next == g_queue_selected_index) return;
        g_queue_selected_index = next;
        render_playlist_content();
        return;
    }

    if (g_search_state.active || g_search_state.in_progress) {
        int next = g_search_state.selected_index + delta;
        if (next < 0) next = 0;
        if (next > g_search_state.result_count - 1) next = g_search_state.result_count - 1;
        if (next == g_search_state.selected_index) return;
        g_search_state.selected_index = next;
        render_playlist_content();
        return;
    }

    int max_count = playlist_tree_is_active() ? playlist_visible_count() : playlist_count();
    int next = g_selected_index + delta;
    if (next < 0) next = 0;
    if (next > max_count - 1) next = max_count - 1;
    if (next == g_selected_index) return;
    g_selected_index = next;
    render_playlist_content();
}

/* 歌词跳转光标（**界面私有**）：移动一格并跳到该行时间戳。
 * 光标位置、是否处于跳转模式都由界面持有；行数据与来源归后端。
 *
 * 键盘（Ctrl+L 后上下键）与鼠标滚轮（歌词窗格）共用这一条路径：
 * 滚轮即"快进到下一句/上一句"，不改变跳转模式开关。
 * 声明见 ui.h（鼠标模块要用）。 */
void ui_lyric_cursor_step(int delta)
{
    int highlight = -1;
    if (!player_lyrics_highlight(&highlight, NULL, NULL)) {
        return;
    }
    if (g_lyric_cursor_index < 0) {
        g_lyric_cursor_index = highlight;
    }

    int target = g_lyric_cursor_index + delta;
    int total = player_lyrics_total();
    if (target < 0 || target >= total) {
        return;
    }

    LyricLine line;
    if (player_lyrics_line_at(target, &line) != 0) {
        return;
    }

    g_lyric_cursor_index = target;
    render_lyrics();
    /* 只依赖门面的播放状态，不再查本地进度追踪器：remote 下 progress_tracker
     * 恒不就绪会让 Ctrl+L 回车跳转永久失效。核心 seek 自带钳制（越界夹到时长）。 */
    if (player_play_state() != PLAY_STATE_STOPPED) {
        player_seek_seconds((int)line.timestamp);
    }
}

/* 断线浮层：只画一行提示（复用状态行区域），不吞按键。
 * 连续在线时不做事；恢复连接时提示一次。 */
static void render_offline_overlay(int connected)
{
    static int was_offline = 0;
    int offline = !connected && player_is_offline();

    if (offline) {
        char line[256];
        snprintf(line, sizeof(line), "%s — %s（%s）",
                 i18n_get("core.offline.title"),
                 i18n_get("core.offline.hint"),
                 i18n_get("core.offline.restart"));
        update_controls_status(line);
        was_offline = 1;
    } else if (was_offline) {
        update_controls_status(i18n_get("core.restart.done"));
        was_offline = 0;
    }
}

static void sync_player_revisions(void)
{
    static uint64_t state = 0;
    static uint64_t queue = 0;
    static uint64_t playlist = 0;
    static uint64_t lyrics = 0;
    static uint64_t config = 0;

    uint64_t now_state = player_state_revision();
    uint64_t now_queue = player_queue_revision();
    /* 播放列表内容归前端：版本号来自内容模块本身 */
    uint64_t now_playlist = playlist_content_revision();
    uint64_t now_lyrics = player_lyrics_revision();
    uint64_t now_config = player_config_revision();

    int dirty = 0;
    if (now_playlist != playlist) dirty |= UI_DIRTY_PLAYLIST | UI_DIRTY_INFO;
    if (now_queue != queue) {
        log_debug("ui", "queue revision %llu -> %llu",
                  (unsigned long long)queue, (unsigned long long)now_queue);
        dirty |= UI_DIRTY_PLAYLIST | UI_DIRTY_CONTROLS | UI_DIRTY_INFO;
    }
    if (now_state != state)      dirty |= UI_DIRTY_CONTROLS | UI_DIRTY_INFO;
    if (now_lyrics != lyrics)    dirty |= UI_DIRTY_LYRICS;

    /* 歌词跳转模式只在当前曲目确实有歌词时成立；切到无歌词曲目后
     * 必须在下一帧退出，否则 n/p 与历史会被静默禁用。 */
    if (g_lyric_cursor_mode && player_lyrics_total() == 0) {
        g_lyric_cursor_mode = 0;
        g_lyric_cursor_index = -1;
        dirty |= UI_DIRTY_LYRICS | UI_DIRTY_CONTROLS;
    }

    if (dirty) {
        request_ui_refresh(dirty);
    }
    if (now_config != config) {
        /* 远端前端的配置镜像来自核心：核心/CLI 改了 keybindings 时，
         * 这里必须同步重建键位表，否则设置页显示已改而按键仍是旧语义。 */
        keymap_reload();
        appearance_sync_from_config();
        apply_color_theme();
        request_ui_refresh(UI_DIRTY_PLAYLIST | UI_DIRTY_CONTROLS |
                           UI_DIRTY_LYRICS | UI_DIRTY_INFO);
    }

    /* 按曲播放历史（Task 5.1）：本地与远程都在这一处统一检测核心快照的"当前曲目"
     * 变化——换曲才写一条，连续重复播同一首由 add_history_entry 内部去重。
     * 历史是前端自有内容，写入发生在前端进程（local 时前端即核心，remote 时是客户端），
     * 因此不依赖任何后端直调。元数据取自门面快照（InfoTrack 已带 path/title/artist）。 */
    static char last_hist_track_id[96] = "";
    static int last_hist_valid = 0;
    const InfoTrack *hist_track = player_track();
    if (hist_track && hist_track->valid &&
        (!last_hist_valid || strcmp(hist_track->track_id, last_hist_track_id) != 0)) {
        Track t;
        memset(&t, 0, sizeof(t));
        snprintf(t.path, sizeof(t.path), "%s", hist_track->path);
        snprintf(t.title, sizeof(t.title), "%s", hist_track->title);
        snprintf(t.artist, sizeof(t.artist), "%s", hist_track->artist);
        snprintf(t.album, sizeof(t.album), "%s", hist_track->album);
        if (t.path[0]) {
            add_history_entry(&t);
        }
        snprintf(last_hist_track_id, sizeof(last_hist_track_id), "%s", hist_track->track_id);
        last_hist_valid = 1;
    } else if (!hist_track || !hist_track->valid) {
        last_hist_valid = 0;
        last_hist_track_id[0] = '\0';
    }

    state = now_state;
    queue = now_queue;
    playlist = now_playlist;
    lyrics = now_lyrics;
    config = now_config;

    /* 双格布局里歌词格随曲目有无歌词让位：把"期望"与 create_layout() 实际
     * 生效的值对账，不一致才重建一次。不能用边沿检测——启动自动播放时歌词
     * 先到、首次 sync 后到，唯一的翻转会被"首帧只记种子"吃掉，期望值与
     * 生效几何永久不一致（歌词格再不出现）。设置页/编辑器里只记录不重建，
     * 回到主界面时 exit_current_view() 的 create_layout() 会按最新值生效。 */
    {
        int want = ui_layout_lyrics_pane_suppressed();
        int applied = ui_layout_lyrics_pane_applied();
        if (applied >= 0 && want != applied &&
            g_current_view == VIEW_MAIN && !layout_editor_active()) {
            create_layout();
            request_ui_refresh(UI_DIRTY_PLAYLIST | UI_DIRTY_CONTROLS |
                               UI_DIRTY_LYRICS | UI_DIRTY_INFO);
        }
    }
}

/* 配置重载后的界面侧处理：核心已应用配置，这里只重刷配色与脏标记。
 * 与“状态消息”监听同构，均由核心在重载路径回调。 */
static void ui_on_config_reloaded(void)
{
    log_info("ui", "Applying UI-side config reload (theme + keymap + panel refresh)");
    /* 配置/语言/键位可能已变，旧菜单的标签与动作不再可信：先关闭，
     * 随后的重绘会把界面恢复干净。这属于界面变更，不播放消失动画。 */
    ui_menu_anim_cancel_all(0);
    ui_context_menu_close_now(0);
    controls_reset_popup();
    keymap_reload();
    appearance_sync_from_config();
    apply_color_theme();
    request_ui_refresh(UI_DIRTY_PLAYLIST | UI_DIRTY_CONTROLS |
                       UI_DIRTY_LYRICS | UI_DIRTY_INFO);
    rerender_active_view();
}

/* 列表窗格的文件/队列模式切换：Ctrl+Tab 动作与右键菜单共用。
 * 只切换列表模式；歌词来源切换由 ACTION_LYRICS_SOURCE_SWITCH 负责。
 * 搜索只属于文件浏览模式：切到队列页前先取消搜索，避免标题/行/命中
 * 各按不同状态解析。 */
int ui_toggle_playlist_tab_mode(void)
{
    if (!playlist_is_loaded()) {
        return 0;
    }
    /* Save browser cursor position before switching to queue */
    if (g_playlist_tab_mode == PLAYLIST_MODE_FILE_BROWSER) {
        if (g_search_state.active || g_search_state.in_progress) {
            search_clear();
        }
        g_saved_browser_index = g_selected_index;
    }

    g_playlist_tab_mode = !g_playlist_tab_mode;

    /* Restore browser cursor when switching back from queue */
    if (g_playlist_tab_mode == PLAYLIST_MODE_FILE_BROWSER) {
        if (g_saved_browser_index >= 0)
            g_selected_index = g_saved_browser_index;
        g_saved_browser_index = -1;
    }

    /* 队列内容由内容列表下发产生（playlist_queue_sync）：切到
     * 队列视图时只把光标对到当前曲目，不再自行“填队列”。 */
    if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE &&
        player_queue_count() > 0) {
        int anchor = player_track_index() >= 0 ? player_track_index() : 0;
        g_queue_selected_index = 0;
        for (int i = 0; i < player_queue_count(); i++) {
            if (player_queue_index_at(i) == anchor) {
                g_queue_selected_index = i;
                break;
            }
        }
    }
    render_playlist_content();
    render_controls();
    update_controls_status(
        g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE
            ? i18n_get("status.switched_queue")
            : i18n_get("status.switched_browser"));
    log_debug("ui", "playlist tab mode -> %d", g_playlist_tab_mode);
    return 1;
}

/* 主视图的动作分发：键盘与右键菜单共用同一条路径。
 * 返回 1 = 已处理（事件循环继续），2 = 退出程序。
 * 从 run_event_loop() 原样抽出：continue -> return 1，
 * ACTION_APP_QUIT -> return 2。 */
int handle_main_action(ActionId action)
{
    /* 全局/主视图动作：不受列表是否加载影响（与原代码顺序一致）。 */
    switch (action) {
        case ACTION_APP_QUIT:
            log_info("ui", "Event loop exiting on quit action");
            return 2;
        case ACTION_VIEW_MAIN:
        case ACTION_VIEW_SETTINGS:
        case ACTION_VIEW_HISTORY:
        case ACTION_VIEW_PLAYLIST:
        case ACTION_VIEW_FAVORITES:
        case ACTION_VIEW_INFO:
        case ACTION_VIEW_LANGUAGE:
        case ACTION_VIEW_HELP:
        case ACTION_LIBRARY_TOGGLE:
            execute_global_action(action);
            return 1;
        case ACTION_VOLUME_UP:
            player_adjust_volume(UI_VOLUME_STEP_PERCENT);
            render_controls();
            return 1;
        case ACTION_VOLUME_DOWN:
            player_adjust_volume(-UI_VOLUME_STEP_PERCENT);
            render_controls();
            return 1;
        case ACTION_CORE_RESTART:
            /* 断线时 R = 一键重启核心（状态机在门面里，界面不阻塞） */
            if (player_is_offline()) {
                if (player_restart_core() == 0) {
                    update_controls_status(i18n_get("core.restart.done"));
                } else {
                    update_controls_status(i18n_get("core.restart.failed"));
                }
                render_controls();
            }
            return 1;
        case ACTION_FOCUS_CONTROLS:
            if (!win_controls) {
                update_controls_status(i18n_get("controls.pane_hidden"));
                return 1;
            }
            g_control_focus = 1;
            g_current_control_idx = 1;
            render_playlist_content();
            render_controls();
            return 1;
        case ACTION_FOCUS_LIST:
            if (g_popup.active) {
                /* 焦点切换是用户操作，不是界面重建：弹层走纵向消失动画。 */
                controls_popup_dismiss();
            }
            g_control_focus = 0;
            render_controls();
            render_playlist_content();
            return 1;
        case ACTION_LYRICS_SEEK_MODE: {
            if (!win_lyrics) {
                update_controls_status(i18n_get("lyrics.pane_hidden"));
                return 1;
            }
            /* 已开启时无条件允许退出：切到无歌词曲目后不能让模式卡死。 */
            if (g_lyric_cursor_mode) {
                g_lyric_cursor_mode = 0;
                g_lyric_cursor_index = -1;
                update_controls_status(i18n_get("lyrics.seek_disabled"));
                render_controls();
                render_lyrics();
                return 1;
            }
            int highlight = -1;
            int has_lyrics = player_lyrics_highlight(&highlight, NULL, NULL);
            if (!has_lyrics || highlight < 0) {
                update_controls_status(i18n_get("lyrics.no_position"));
                return 1;
            }
            g_lyric_cursor_mode = 1;
            g_lyric_cursor_index = highlight;   /* 光标是界面私有状态 */
            update_controls_status(i18n_get("lyrics.seek_enabled"));
            render_controls();
            render_lyrics();
            return 1;
        }
        default:
            break;
    }

    // Control focus mode
    if (g_control_focus == 1) {
        switch (action) {
            case ACTION_CONTROL_UP:
                if (g_current_control_idx == CONTROL_IDX_VOLUME) {
                    player_adjust_volume(UI_VOLUME_STEP_PERCENT);
                    render_controls();
                }
                break;
            case ACTION_CONTROL_DOWN:
                if (g_current_control_idx == CONTROL_IDX_VOLUME) {
                    player_adjust_volume(-UI_VOLUME_STEP_PERCENT);
                    render_controls();
                }
                break;
            case ACTION_CONTROL_LEFT:
                g_current_control_idx--;
                if (g_current_control_idx < 0) g_current_control_idx = CONTROL_COUNT - 2;
                render_controls();
                break;
            case ACTION_CONTROL_RIGHT:
                g_current_control_idx++;
                if (g_current_control_idx >= CONTROL_COUNT - 1) g_current_control_idx = 0;
                render_controls();
                break;
            case ACTION_SEEK_BACK: seek_relative_seconds(-UI_SEEK_STEP_SECONDS); break;
            case ACTION_SEEK_FORWARD: seek_relative_seconds(UI_SEEK_STEP_SECONDS); break;
            case ACTION_CONTROL_ACTIVATE:
                activate_current_control();
                render_playlist_content();
                render_controls();
                break;
            default:
                break;
        }
        return 1;
    }

    // List focus mode
    if (!playlist_is_loaded()) {
        /* 未加载播放列表时仍允许“打开/追加目录”，其余列表动作 no-op。 */
        switch (action) {
            case ACTION_FOLDER_OPEN:
                prompt_open_folder();
                render_playlist_content();
                break;
            case ACTION_QUEUE_INSERT_NEXT:
            case ACTION_FOLDER_APPEND:
                prompt_append_folder();
                render_playlist_content();
                break;
            default:
                break;
        }
        return 1;
    }

    switch (action) {
        case ACTION_LIST_UP:
            /* 歌词定位模式（有歌词）下 j/k（回退解析为 list.up/down）不移动列表：
             * 该护栏由 ui_move_main_list_selection 的 guard 参数保留。 */
            ui_move_main_list_selection(-1, 1);
            break;
        case ACTION_LIST_DOWN:
            ui_move_main_list_selection(1, 1);
            break;
        case ACTION_SEARCH_UP:
            ui_move_main_list_selection(-1, 1);
            break;
        case ACTION_SEARCH_DOWN:
            ui_move_main_list_selection(1, 1);
            break;
        case ACTION_LIST_ACTIVATE:
            if (g_search_state.in_progress) {
                update_controls_status(i18n_get("status.search_wait"));
                break;
            }
            if (g_search_state.active && g_search_state.result_count > 0) {
                int original_index = g_search_state.result_indices[g_search_state.selected_index];
                ui_play_track_index(original_index);
                g_search_state.active = 0;
                g_selected_index = g_sort_state.active ? 0 : original_index;
                render_playlist_content();
            } else if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE && player_queue_count() > 0) {
                int queue_pos = g_queue_selected_index >= 0 && g_queue_selected_index < player_queue_count()
                    ? g_queue_selected_index : 0;
                player_queue_play(queue_pos);
                int play_idx = player_queue_index_at(queue_pos);
                if (play_idx >= 0) {
                    g_selected_index = play_idx;
                }
            } else {
                /* Tree mode: toggle directory expand, or play file */
                if (playlist_tree_is_active() && g_playlist_tab_mode == PLAYLIST_MODE_FILE_BROWSER
                    && !g_search_state.active) {
                    int node_type = get_visible_node_type(g_selected_index);
                    if (node_type == TREE_NODE_DIRECTORY) {
                        int tree_idx = get_visible_node_tree_index(g_selected_index);
                        playlist_toggle_directory_expand(tree_idx);
                        if (g_selected_index >= playlist_visible_count())
                            g_selected_index = playlist_visible_count() - 1;
                        if (g_selected_index < 0) g_selected_index = 0;
                        render_playlist_content();
                        break;
                    }
                    /* File node: get real track index */
                    int real_idx = get_visible_node_track_index(g_selected_index);
                    if (real_idx >= 0)
                        ui_play_track_index(real_idx);
                    break;
                }
                int play_idx = g_selected_index;
                if (g_sort_state.active) play_idx = g_sort_state.sorted_indices[g_selected_index];
                ui_play_track_index(play_idx);
            }
            break;
        case ACTION_FOLDER_OPEN:
            prompt_open_folder();
            render_playlist_content();
            break;
        case ACTION_QUEUE_INSERT_NEXT:
            if (player_queue_count() > 0 && player_track_index() >= 0) {
                int track_idx = g_selected_index;
                if (g_search_state.active)
                    track_idx = g_search_state.result_indices[g_search_state.selected_index];
                else if (g_sort_state.active)
                    track_idx = g_sort_state.sorted_indices[g_selected_index];
                else if (playlist_tree_is_active() && g_playlist_tab_mode == PLAYLIST_MODE_FILE_BROWSER) {
                    track_idx = get_visible_node_track_index(g_selected_index);
                    if (track_idx < 0) break;
                }
                player_queue_insert_after(track_idx);
                update_controls_status(i18n_get("status.inserted_next"));
            }
            break;
        case ACTION_QUEUE_APPEND:
            if (playlist_count() > 0) {
                int track_idx = g_selected_index;
                if (g_search_state.active) {
                    pthread_mutex_lock(&g_search_mutex);
                    track_idx = g_search_state.result_indices[g_search_state.selected_index];
                    pthread_mutex_unlock(&g_search_mutex);
                } else if (g_sort_state.active) {
                    track_idx = g_sort_state.sorted_indices[g_selected_index];
                } else if (playlist_tree_is_active() && g_playlist_tab_mode == PLAYLIST_MODE_FILE_BROWSER) {
                    track_idx = get_visible_node_track_index(g_selected_index);
                    if (track_idx < 0) break;
                }
                player_queue_append(track_idx);
                update_controls_status(i18n_get("status.added_to_queue"));
            }
            break;
        case ACTION_FOLDER_APPEND:
            prompt_append_folder();
            render_playlist_content();
            break;
        case ACTION_FAVORITE_TOGGLE:
            if (playlist_count() > 0) {
                Track t;
                int track_idx = g_selected_index;
                if (g_search_state.active) {
                    pthread_mutex_lock(&g_search_mutex);
                    track_idx = g_search_state.result_indices[g_search_state.selected_index];
                    pthread_mutex_unlock(&g_search_mutex);
                } else if (g_sort_state.active) {
                    track_idx = g_sort_state.sorted_indices[g_selected_index];
                } else if (playlist_tree_is_active() && g_playlist_tab_mode == PLAYLIST_MODE_FILE_BROWSER) {
                    track_idx = get_visible_node_track_index(g_selected_index);
                    if (track_idx < 0) break;
                }
                get_track_metadata(track_idx, &t);
                int result = add_to_favorites(&t);
                update_controls_status(result == 0
                    ? i18n_get("favorites.added")
                    : i18n_get("favorites.exists_or_full"));
            }
            break;
        case ACTION_SEARCH_OPEN:
            if (g_current_view == VIEW_MAIN) {
                /* 搜索只作用于文件浏览模式；在队列页按 / 先切回浏览器。 */
                if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE &&
                    !ui_toggle_playlist_tab_mode()) {
                    break;
                }
                search_prompt();
                return 1;
            }
            break;
        case ACTION_VIEW_TAB_SWITCH:
            /* 歌词来源切换走 CTX_MAIN_LYRIC 的 ACTION_LYRICS_SOURCE_SWITCH；
             * 这里只负责文件/队列模式切换。 */
            (void)ui_toggle_playlist_tab_mode();
            break;
        case ACTION_PLAYLIST_ADD:
            if (playlist_count() > 0 && g_playlist_manager.count > 0) {
                /* 下面的内联选择框是模态接管：先收掉菜单退场 ghost。 */
                ui_menu_anim_cancel_all(1);
                Track t;
                int track_idx = g_selected_index;
                if (g_search_state.active) {
                    pthread_mutex_lock(&g_search_mutex);
                    track_idx = g_search_state.result_indices[g_search_state.selected_index];
                    pthread_mutex_unlock(&g_search_mutex);
                } else if (g_sort_state.active) {
                    track_idx = g_sort_state.sorted_indices[g_selected_index];
                } else if (playlist_tree_is_active() && g_playlist_tab_mode == PLAYLIST_MODE_FILE_BROWSER) {
                    track_idx = get_visible_node_track_index(g_selected_index);
                    if (track_idx < 0) break;
                }
                get_track_metadata(track_idx, &t);

                int max_y, max_x;
                getmaxyx(stdscr, max_y, max_x);
                WINDOW *win_win = newwin(max_y - 4, max_x - 4, 2, 2);
                rounded_box(win_win);
                mvwprintw(win_win, 0, 2, "%s", i18n_get("playlist_mgr.select_playlist"));
                wbkgd(win_win, COLOR_PAIR(COLOR_PAIR_PLAYLIST));

                int start_y = 2;
                int visible_lines = max_y - 8;
                int selected = 0, offset = 0;

                /* 模态弹层同样走 appearance 输入过滤器：终端背景应答不得
                 * 取消弹层或作为按键分发。 */
                appearance_drop_dangling_reply();

                while (1) {
                    for (int i = 0; i < visible_lines && (offset + i) < g_playlist_manager.count; i++) {
                        int idx = offset + i;
                        UserPlaylist *pl = &g_playlist_manager.playlists[idx];
                        char playlist_name[MAX_PLAYLIST_NAME_LEN + 8];
                        format_display_text(playlist_name, sizeof(playlist_name), pl->name, 30, 1);
                        if (idx == selected) {
                            wattron(win_win, A_REVERSE);
                            mvwprintw(win_win, start_y + i, 2,
                                      i18n_get("playlist_mgr.track_count_fmt"),
                                      playlist_name, pl->track_count);
                            wattroff(win_win, A_REVERSE);
                        } else {
                            mvwprintw(win_win, start_y + i, 2,
                                      i18n_get("playlist_mgr.track_count_fmt"),
                                      playlist_name, pl->track_count);
                        }
                    }

                    mvwprintw(win_win, max_y - 6, 2, "%s",
                              i18n_get("playlist_mgr.select_hint"));
                    wrefresh(win_win);
                    wtimeout(win_win, UI_INPUT_TIMEOUT_MS);
                    int c = appearance_wgetch(win_win);
                    if (c == ERR) {
                        appearance_drop_dangling_reply();
                        media_session_tick();
                        continue;
                    }
                    /* Esc 为系统保留键；其余按弹窗上下文解析。 */
                    ActionId popup_action = (c == 27)
                        ? ACTION_POPUP_CANCEL
                        : keymap_resolve(CTX_POPUP, c);
                    if (popup_action == ACTION_POPUP_CANCEL) break;
                    if (popup_action == ACTION_POPUP_UP && selected > 0) {
                        selected--;
                        if (selected < offset) offset = selected;
                    }
                    if (popup_action == ACTION_POPUP_DOWN && selected < g_playlist_manager.count - 1) {
                        selected++;
                        if (selected >= offset + visible_lines) offset = selected - visible_lines + 1;
                    }
                    if (popup_action == ACTION_POPUP_ACCEPT) {
                        int r = add_track_to_playlist(selected, &t);
                        if (r == 0)       update_controls_status(i18n_get("playlist_mgr.added_to_playlist"));
                        else if (r == -3) update_controls_status(i18n_get("playlist_mgr.playlist_full"));
                        else              update_controls_status(i18n_get("playlist_mgr.already_in_playlist"));
                        break;
                    }
                }
                delwin(win_win);
                request_ui_refresh(UI_DIRTY_PLAYLIST | UI_DIRTY_CONTROLS |
                                   UI_DIRTY_LYRICS | UI_DIRTY_INFO);
            } else if (g_playlist_manager.count == 0) {
                update_controls_status(
                    i18n_get("playlist_mgr.no_playlists_yet"));
            }
            break;
        case ACTION_QUEUE_REMOVE:
            if (player_queue_count() > 0) {
                int target_pos;
                if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE) {
                    target_pos = g_queue_selected_index;
                } else {
                    int track_idx = g_selected_index;
                    if (g_search_state.active) {
                        pthread_mutex_lock(&g_search_mutex);
                        track_idx = g_search_state.result_indices[g_search_state.selected_index];
                        pthread_mutex_unlock(&g_search_mutex);
                    } else if (g_sort_state.active) {
                        track_idx = g_sort_state.sorted_indices[g_selected_index];
                    }
                    target_pos = -1;
                    for (int i = 0; i < player_queue_count(); i++) {
                        if (player_queue_index_at(i) == track_idx) { target_pos = i; break; }
                    }
                }
                if (target_pos >= 0) {
                    player_queue_remove_at(target_pos);
                    if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE) {
                        if (g_queue_selected_index >= player_queue_count())
                            g_queue_selected_index = player_queue_count() > 0 ? player_queue_count() - 1 : 0;
                    }
                    render_playlist_content();
                } else {
                    update_controls_status(i18n_get("status.queue_item_missing"));
                }
            }
            break;
        case ACTION_QUEUE_CLEAR:
            if (player_queue_count() > 0) {
                player_queue_clear();
                g_queue_selected_index = 0;
                render_playlist_content();
                update_controls_status(i18n_get("status.queue_cleared"));
            }
            break;
        case ACTION_QUEUE_MOVE_DOWN:
            if (player_queue_count() > 1) {
                int target_pos;
                if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE) {
                    target_pos = g_queue_selected_index;
                } else {
                    int track_idx = g_selected_index;
                    if (g_search_state.active) {
                        pthread_mutex_lock(&g_search_mutex);
                        track_idx = g_search_state.result_indices[g_search_state.selected_index];
                        pthread_mutex_unlock(&g_search_mutex);
                    } else if (g_sort_state.active) {
                        track_idx = g_sort_state.sorted_indices[g_selected_index];
                    }
                    target_pos = -1;
                    for (int i = 0; i < player_queue_count(); i++) {
                        if (player_queue_index_at(i) == track_idx) { target_pos = i; break; }
                    }
                }
                if (target_pos >= 0 && target_pos < player_queue_count() - 1) {
                    player_queue_move_down(target_pos);
                    if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE)
                        g_queue_selected_index++;
                    render_playlist_content();
                } else if (target_pos < 0) {
                    update_controls_status(i18n_get("status.queue_item_missing"));
                } else {
                    update_controls_status(i18n_get("status.queue_at_edge"));
                }
            }
            break;
        case ACTION_QUEUE_MOVE_UP:
            if (player_queue_count() > 1) {
                int target_pos;
                if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE) {
                    target_pos = g_queue_selected_index;
                } else {
                    int track_idx = g_selected_index;
                    if (g_search_state.active) {
                        pthread_mutex_lock(&g_search_mutex);
                        track_idx = g_search_state.result_indices[g_search_state.selected_index];
                        pthread_mutex_unlock(&g_search_mutex);
                    } else if (g_sort_state.active) {
                        track_idx = g_sort_state.sorted_indices[g_selected_index];
                    }
                    target_pos = -1;
                    for (int i = 0; i < player_queue_count(); i++) {
                        if (player_queue_index_at(i) == track_idx) { target_pos = i; break; }
                    }
                }
                if (target_pos > 0) {
                    player_queue_move_up(target_pos);
                    if (g_playlist_tab_mode == PLAYLIST_MODE_PLAY_QUEUE)
                        g_queue_selected_index--;
                    render_playlist_content();
                } else if (target_pos < 0) {
                    update_controls_status(i18n_get("status.queue_item_missing"));
                } else {
                    update_controls_status(i18n_get("status.queue_at_edge"));
                }
            }
            break;
        case ACTION_PLAYMODE_SEQUENTIAL: player_set_play_mode(PLAY_MODE_SEQUENTIAL); render_controls(); break;
        case ACTION_PLAYMODE_SINGLE: player_set_play_mode(PLAY_MODE_SINGLE_REPEAT); render_controls(); break;
        case ACTION_PLAYMODE_LIST: player_set_play_mode(PLAY_MODE_LIST_REPEAT); render_controls(); break;
        case ACTION_PLAYMODE_SHUFFLE: player_set_play_mode(PLAY_MODE_SHUFFLE_REPEAT); render_controls(); break;
        case ACTION_PLAYMODE_FOLDER: player_set_play_mode(PLAY_MODE_FOLDER_SEQUENTIAL); render_controls(); break;
        case ACTION_LYRICS_PREV:
            if (player_lyrics_total() > 0) {
                ui_lyric_cursor_step(-1);
            }
            break;
        case ACTION_LYRICS_NEXT:
            if (player_lyrics_total() > 0) {
                ui_lyric_cursor_step(1);
            }
            break;
        case ACTION_LYRICS_SOURCE_SWITCH:
            if (g_lyric_cursor_mode && player_lyrics_total() > 0) {
                int new_source = (player_lyrics_source() == LYRICS_SOURCE_EMBEDDED)
                    ? LYRICS_SOURCE_EXTERNAL : LYRICS_SOURCE_EMBEDDED;
                if (player_lyrics_reload_source(new_source) == 0 &&
                    player_backend() == PLAYER_BACKEND_REMOTE) {
                    const InfoTrack *track = player_track();
                    if (track && track->path[0] != '\0') {
                        library_set_lyrics_source(track->path, new_source);
                    }
                }
                update_controls_status(
                    new_source == LYRICS_SOURCE_EMBEDDED
                        ? i18n_get("lyrics.source_embedded")
                        : i18n_get("lyrics.source_external"));
            }
            break;
        case ACTION_TRACK_NEXT:
            if (!g_lyric_cursor_mode) {
                player_next();
                return 1;
            }
            break;
        case ACTION_TRACK_PREV:
            if (!g_lyric_cursor_mode) {
                player_prev();
                return 1;
            }
            break;
        case ACTION_HISTORY_SHOW:
            if (g_lyric_cursor_mode || g_play_history.count == 0) break;
            {
            /* 内联历史框是模态接管：先收掉菜单退场 ghost。 */
            ui_menu_anim_cancel_all(1);
            /* Simple inline history: up to 10 rows, scrolls over all entries */
            int my, mx;
            getmaxyx(stdscr, my, mx);
            int visible = g_play_history.count > 10 ? 10 : g_play_history.count;
            int pw = 60, ph = visible + 4;
            int px = (mx - pw) / 2, py = (my - ph) / 2;
            WINDOW *w = newwin(ph, pw, py, px);
            rounded_box(w);
            mvwprintw(w, 0, 2, "%s", i18n_get("play_history.title"));
            int sel = 0, off = 0;
            /* 模态弹层同样走 appearance 输入过滤器。 */
            appearance_drop_dangling_reply();
            while (1) {
                if (sel < off) off = sel;
                else if (sel >= off + visible) off = sel - visible + 1;
                if (off < 0) off = 0;
                for (int i = 0; i < visible; i++) {
                    int idx = off + i;
                    if (idx >= g_play_history.count) break;
                    const HistoryEntry *e = &g_play_history.entries[idx];
                    char label[80];
                    if (e->title[0])
                        snprintf(label, sizeof(label), "%s - %s", e->title, e->artist);
                    else
                        snprintf(label, sizeof(label), "%s", e->path);
                    if (idx == sel) {
                        wattron(w, A_REVERSE);
                        mvwprintw(w, i + 1, 2, " %s ", label);
                        wattroff(w, A_REVERSE);
                    } else {
                        mvwprintw(w, i + 1, 2, " %s", label);
                    }
                }
                mvwprintw(w, ph - 2, 2, "%s", i18n_get("play_history.hint"));
                wrefresh(w);
                wtimeout(w, UI_INPUT_TIMEOUT_MS);
                int c = appearance_wgetch(w);
                if (c == ERR) {
                    appearance_drop_dangling_reply();
                    media_session_tick();
                    continue;
                }
                ActionId popup_action = (c == 27)
                    ? ACTION_POPUP_CANCEL
                    : keymap_resolve(CTX_POPUP, c);
                if (popup_action == ACTION_POPUP_CANCEL) break;
                if (popup_action == ACTION_POPUP_UP && sel > 0) sel--;
                if (popup_action == ACTION_POPUP_DOWN &&
                    sel < g_play_history.count - 1) sel++;
                if (popup_action == ACTION_POPUP_ACCEPT) {
                    const char *hpath = g_play_history.entries[sel].path;
                    int found = playlist_find_track_index_by_path(hpath);
                    /* 历史里的曲目可能不在当前列表：追加到内容列表尾部后播放
                     * （Task 5.2，与收藏/歌单同一复用路径）。 */
                    if (found < 0 && append_playlist(hpath) > 0) {
                        found = playlist_find_track_index_by_path(hpath);
                    }
                    if (found >= 0) { ui_play_track_index(found); g_selected_index = found; }
                    break;
                }
            }
            delwin(w);
            render_playlist_content();
            render_controls();
            return 1;
        }
        default:
            break;
    }
    return 1;
}

/* 一帧呈现：有动画/菜单待呈现请求时由动画模块统一合成（流光模式在
 * 内部走 ui_rainbow_paint 且包含 ghost），否则保持原来的流光合成路径。
 * 帧末统一 flush：R4 的节拍刷新只把差量压入虚拟屏，这里一次写出去。 */
static void present_overlay_frame(void)
{
    if (!ui_menu_anim_frame()) {
        ui_rainbow_paint();
    }
    (void)ui_frame_flush();
}

/* X1：resize 重建（T5 §4.4）。
 *
 * 顺序固定为：F2 裸模式重置 → clear/create_layout（尺寸模型已由 ncurses 的
 * SIGWINCH 处理更新）→ 该帧抑制流光合成（只出基础色）→ 补一轮 F1 整屏强制重绘。
 * 拖窗口会连发 SIGWINCH/KEY_RESIZE，30–50ms 内的多次合并成一次重建；否则
 * 每次重建都是一次整屏 burst，最容易和 ll-box 重放叠在同一帧。
 * F2/F1 只在容器内生效（ui_tty_guard_* 内部按 cli_in_sandbox 门控）。 */
#define UI_RESIZE_DEBOUNCE_MS 40

static int g_resize_pending = 0;
static uint64_t g_resize_last_ms = 0;

static void schedule_resize_rebuild(void)
{
    g_resize_pending = 1;
    g_resize_last_ms = get_ui_time_ms();
}

/* 返回 1 表示本轮做了重建。 */
static int apply_resize_rebuild_if_due(void)
{
    if (!g_resize_pending) {
        return 0;
    }
    uint64_t now = get_ui_time_ms();
    if (now - g_resize_last_ms < UI_RESIZE_DEBOUNCE_MS) {
        return 0;
    }
    g_resize_pending = 0;

    /* 1) 先在旧终端状态上重置解析器模式：resize 期间 SIGWINCH 与重放最易
     *    毒化 DECSTBM/DECOM，且 resizeterm 会按旧尺寸重设滚动区。 */
    ui_tty_guard_reset_terminal_modes();
    /* 2) 重建布局与全部窗格。 */
    ui_menu_anim_cancel_all(0);
    clear();
    create_layout();
    if (layout_editor_active()) {
        layout_editor_render();
    } else if (g_current_view != VIEW_MAIN) {
        rerender_active_view();
    } else {
        request_ui_refresh(UI_DIRTY_PLAYLIST | UI_DIRTY_CONTROLS |
                           UI_DIRTY_LYRICS | UI_DIRTY_INFO);
    }
    /* 3) 重建帧只出基础色：避免“重建整屏 burst + 流光整屏 burst” 2× 叠加。 */
    ui_rainbow_suppress_next_frame();
    /* 4) 重建后补一轮整屏强制重绘（clearok/ClrUpdate），确保新尺寸下整屏正确。 */
    ui_tty_guard_request_repair();
    log_debug("ui", "resize rebuild done (debounced, %dx%d)",
              LINES, COLS);
    return 1;
}

void run_event_loop(void)
{
    extern volatile sig_atomic_t g_should_exit;
    int ch;
    log_info("ui", "Event loop started");

    /* 键位表按配置重建一次；此后所有输入都走上下文 → 动作分发。 */
    keymap_ensure_loaded();

    render_playlist_content();
    render_info_bar();
    render_controls();
    render_lyrics();
    render_vinyl_pane();
    render_spectrum_pane();

    timeout(UI_INPUT_TIMEOUT_MS);

    int esc_pending = 0;
    uint64_t esc_pending_time = 0;

    /* 歌词状态由本模块持有，核心经钩子调用其推进函数 */
    /* 状态消息：核心推送时同步到界面状态栏 */
    core_set_status_listener(show_status_message);
    /* 配置重载：核心应用后由界面重刷配色与内容 */
    core_set_config_listener(ui_on_config_reloaded);

    while (1) {
        /* TTY 守卫：结算上一帧的 wchar 写入量（D1），并推进必要的修复带（F1）。
         * 放在最前面，保证本轮任何 continue 都不会让修复停摆。 */
        ui_tty_guard_frame_begin();
        (void)apply_resize_rebuild_if_due();
        ui_tty_guard_tick();

        /* 核心工作（回收线程/挂起动作/歌词推进/D-Bus tick/配置重载） */
        core_tick();
        /* 门面刷新：本地后端重算快照并与上次比较，修订号变化即请求重绘；
         * 远端后端在这里做心跳与重连（非阻塞），返回 -1 表示与核心断开。 */
        int connected = (player_pump() == 0);
        /* 前端远程：取回后台线程的列目录结果与已下载曲目（交给核心） */
        remote_view_tick();
        sync_player_revisions();

        /* 菜单动画不再冻结其它窗格：相交窗格刷新由 ui_refresh_window()
         * 先入虚拟屏再把菜单/ghost 压回，最后只 doupdate 一次；不相交
         * 窗格正常刷新，右键菜单展开时频谱/黑胶/歌词不会卡住。
         * 同时保留 R4 的 soft 通道：这些节拍刷新只压入虚拟屏，帧末统一刷出。 */
        ui_refresh_begin_soft();
        process_pending_ui_refresh();
        ui_refresh_end_soft();
        controls_status_tick();

        /* 频谱独立窗格按自己的 40ms 节拍刷新；无歌词黑胶动画 100ms。
         * 二者都不再触发整块歌词/列表重绘。弹层展开期间频谱同样冻结
         * （它可能与弹层相交），只记待刷新，关闭时补画。 */
        ui_refresh_begin_soft();
        if (ui_overlay_refresh_active()) {
            (void)ui_overlay_refresh_deferred();
        } else {
            spectrum_tick();
        }
        vinyl_tick();
        lyrics_animation_tick();
        ui_refresh_end_soft();

        /* 断线浮层：不清空快照（保留最后一帧），提示自动重连与一键重启 */
        render_offline_overlay(connected);

        /* 菜单内容只画 backing；压屏统一由 present_overlay_frame() 做一次。 */
        ui_context_menu_refresh();

        /* 响应终端关闭、SIGTERM/SIGINT 等退出信号 */
        if (g_should_exit) {
            log_info("ui", "Event loop exiting on g_should_exit signal");
            break;
        }

        /* 动画期间 1ms 轮询（不设人为帧率上限）；空闲仍为 40ms。
         * F1 修复进行中时用 10ms 轮询，让整屏强制重绘尽快完成。 */
        timeout(ui_menu_anim_active()
                    ? UI_MENU_ANIM_INPUT_TIMEOUT_MS
                    : (ui_tty_guard_repair_active()
                           ? UI_TTY_REPAIR_INPUT_TIMEOUT_MS
                           : UI_INPUT_TIMEOUT_MS));
        ch = appearance_getch();
        /* 立刻恢复空闲超时：随后可能打开的模态输入框会继承 getch 的
         * 全局 timeout，绝不能让它按 1ms 空转。 */
        timeout(UI_INPUT_TIMEOUT_MS);

        /* 消失动画进行中收到输入：先立即收尾（删 ghost + 补一帧底层），
         * 再按正常路径分发，输入永不被动画阻塞。 */
        if (ch != ERR && ui_menu_anim_exit_active()) {
            ui_menu_anim_finish_exits(1);
        }

        if (player_play_state() == PLAY_STATE_PLAYING ||
            player_play_state() == PLAY_STATE_PAUSED) {
            ui_refresh_begin_soft();
            update_progress_bar();
            ui_refresh_end_soft();
        }

        /* 进度条/脏标记重绘之后消费菜单脏标记；动画帧/请求帧由
         * present_overlay_frame() 统一合成（soft 通道合并成帧末一次 flush）。 */
        ui_refresh_begin_soft();
        process_pending_ui_refresh();
        ui_refresh_end_soft();
        ui_context_menu_refresh();
        present_overlay_frame();

        if (ch == ERR) {
            /* 终端断开检测：stdin 不再是 tty 时触发安全退出 */
            if (!isatty(STDIN_FILENO)) {
                log_info("ui", "Event loop exiting: stdin is no longer a TTY");
                g_should_exit = 1;
                break;
            }
            if (esc_pending) {
                uint64_t now = get_ui_time_ms();
                if (now - esc_pending_time > ESC_TIMEOUT_MS) esc_pending = 0;
            }
            continue;
        }

        /* 焦点上报（\e[?1004h 的 \e[I/\e[O]）：只用于运行期非阻塞重探，
         * 必须在右键菜单/视图分发之前消费，避免被当成“未知键关菜单”。 */
        if (appearance_handle_focus(ch)) {
            continue;
        }

        /* 右键菜单展开时：键盘输入先归菜单（未识别键=关闭并吞掉）。
         * KEY_MOUSE 仍走归属分发（菜单是 overlay）；KEY_RESIZE 先关菜单，
         * 再交给下面的既有 resize 分支重建布局。 */
        if (ui_context_menu_active()) {
            if (ch == KEY_RESIZE) {
                /* resize 是界面变更：瞬时关闭，不播消失动画。 */
                ui_context_menu_close_now(0);
            } else if (ch != KEY_MOUSE) {
                ui_context_menu_handle_key(ch);
                ui_context_menu_refresh();
                present_overlay_frame();
                continue;
            }
        }

        /* 曲库浏览器激活时优先按浏览器上下文解析：浏览器动作 →
         * handle_library_action；全局动作 → execute_global_action；其余不处理。
         * KEY_RESIZE/KEY_MOUSE 仍走既有终端与鼠标路径。ESC 是系统保留键，
         * 必须直达浏览器（返回上层/退出），不能进 esc_pending 功能键链。 */
        if (g_library_state.active && g_current_view == VIEW_MAIN &&
            ch != KEY_RESIZE && ch != KEY_MOUSE) {
            if (ch == 27) {
                handle_library_input(ch);
                continue;
            }
            ActionId library_action = keymap_resolve(CTX_BROWSER, ch);
            if (actions_context(library_action) == CTX_BROWSER) {
                handle_library_action(library_action);
                request_ui_refresh(UI_DIRTY_PLAYLIST);
                continue;
            }
            if (actions_context(library_action) == CTX_GLOBAL) {
                if (library_action == ACTION_APP_QUIT) {
                    log_info("ui", "Event loop exiting on quit action");
                    break;
                }
                execute_global_action(library_action);
            }
            continue;
        }

        // ESC prefix handling
        if (esc_pending) {
            uint64_t now = get_ui_time_ms();
            if (now - esc_pending_time > ESC_TIMEOUT_MS) {
                esc_pending = 0;
            } else if (ch >= '1' && ch <= '9') {
                /* 旧 ESC+1..9 链合成逻辑 F1..F9，按当前键位触发全局动作。 */
                ActionId fkey_action =
                    keymap_resolve(CTX_GLOBAL, KEY_F(1 + (ch - '1')));
                if (fkey_action != ACTION_NONE) {
                    execute_global_action(fkey_action);
                }
                esc_pending = 0;
                continue;
            }
            esc_pending = 0;
            if (ch == 27) {
                if (g_current_view != VIEW_MAIN) {
                    esc_pending = 0;
                } else {
                    esc_pending = 1;
                    esc_pending_time = get_ui_time_ms();
                    continue;
                }
            }
        }

        if (ch == 27) {
            if (g_current_view == VIEW_MAIN) {
                /* When a popup is active, ESC must dismiss it immediately.
                 * Do NOT enter the esc_pending chain so the byte falls through
                 * to the popup cancel action below. */
                if (g_popup.active && g_control_focus == 1) {
                    /* fall through — popup handler will catch the ESC */
                } else {
                    esc_pending = 1;
                    esc_pending_time = get_ui_time_ms();
                    continue;
                }
            }
        }

        if (ch == KEY_MOUSE) {
            MEVENT event;
            if (getmouse(&event) == OK) {
                /* bstate 原值只在 --debug 下记录：右键/滚轮在终端间的上报位
                 * 有差异（BUTTON3_PRESSED vs CLICKED），排查时不必再改代码。 */
                log_debug("ui", "Mouse event at (%d,%d) bstate=0x%lx",
                          event.x, event.y, (unsigned long)event.bstate);
                /* 唯一的鼠标入口：提示条、主视图窗格、子视图、曲库浏览器、
                 * 布局编辑器、以及展开中的弹层，都由 handle_global_mouse_event
                 * 统一判归属（规则见 ui/mouse.h），这里不再各自命中。 */
                handle_global_mouse_event(&event);
                /* 右键打开/关闭/子菜单切换的第一帧必须立刻合成：
                 * 否则动画起点会停到下一轮 getch 之后，既慢又容易被
                 * 看成界面跳了一下。 */
                ui_context_menu_refresh();
                present_overlay_frame();
            }
            continue;
        }

        if (ch == KEY_RESIZE) {
            /* 尺寸变化是界面变更：交给 X1 的 debounce 通道统一重建
             * （F2 → 重建 → 抑制流光一帧 → 补 F1）。 */
            schedule_resize_rebuild();
            continue;
        }

        if (g_current_view != VIEW_MAIN) {
            /* 布局编辑器是模态的：除 Ctrl+C 外，所有键先交给它。
             * 否则 q 会在编辑器看到之前退出整个程序。 */
            if (layout_editor_active() && ch != 3) {
                handle_menu_input(ch);
                continue;
            }
            /* 退出是全局动作，必须在视图分发之前生效（原 q/Q 分支位置）。 */
            if (keymap_resolve(CTX_GLOBAL, ch) == ACTION_APP_QUIT) {
                log_info("ui", "Event loop exiting on quit action");
                break;
            }
            handle_menu_input(ch);
            continue;
        }

        /* ── 主视图：先解析上下文（popup → 控件 / 歌词 → 列表），再按动作分发 ── */
        ActionId action;
        if (g_control_focus == 1) {
            /* 弹窗激活时 popup 动作优先；其余按键回退到控件上下文。 */
            if (g_popup.active) {
                if (ch == 27) {
                    handle_popup_action(ACTION_POPUP_CANCEL);
                    continue;
                }
                ActionId popup_action = keymap_resolve(CTX_POPUP, ch);
                if (actions_context(popup_action) == CTX_POPUP) {
                    handle_popup_action(popup_action);
                    continue;
                }
            }
            action = keymap_resolve(CTX_MAIN_CONTROL, ch);
        } else {
            KeyContext list_context = CTX_MAIN_LIST;
            if (g_lyric_cursor_mode && player_lyrics_total() > 0) {
                list_context = CTX_MAIN_LYRIC;
            } else if (g_search_state.active || g_search_state.in_progress) {
                list_context = CTX_MAIN_SEARCH;
            }
            action = keymap_resolve(list_context, ch);
        }

        int main_rc = handle_main_action(action);
        if (main_rc == 2) {
            break;
        }
        continue;
    }
}

/* ============================================================
 * Cleanup
 * ============================================================ */

void cleanup(void)
{
    log_info("ui", "cleanup() called");

    /* 菜单/ghost 窗口必须在 endwin() 之前销毁，否则 delwin 会落在
     * 已结束的屏幕上。退出不走消失动画，也不在退出路径合成。 */
    layout_editor_close_menu();
    ui_menu_anim_shutdown();
    ui_context_menu_close_now(0);
    controls_reset_popup();

    search_async_cancel();
    pthread_mutex_lock(&g_search_mutex);
    if (g_search_state.in_progress) {
        pthread_t old_thread = g_search_state.thread;
        pthread_mutex_unlock(&g_search_mutex);
        pthread_join(old_thread, NULL);
    } else {
        pthread_mutex_unlock(&g_search_mutex);
    }


    /* 退出语义按后端分流（Task 4.3）：
     *   - local：本进程即核心，持久化会话、停止本地播放、等播放线程收尾；
     *   - remote：前端不得 Control.Stop 核心、不得写会话恢复配置（持久化归核心）；
     *            Detach 或 Quit 已由 main 的 player_shutdown 按 stop_core_on_exit
     *            决定，且仅在该前端已接入核心（握手完成且持有 Attach 令牌）时才发送，
     *            这里不再重复停止。若本进程因历史/回归路径真的初始化过音频引擎，
     *            下面也只收掉本进程自己的引擎，绝不向核心发命令。 */
    if (player_backend() == PLAYER_BACKEND_LOCAL) {
        persist_playback_session_state(); /* config-ownership-allow: local(TUI-即-核心)分支才会执行到这里的会话持久化；remote 前端被上方 guard 挡离，持久化归核心 */
    }

    /* 收掉本进程的音频引擎：local 正常收；remote 只在检测到本进程被历史/
     * 回归路径意外初始化过音频引擎时才收（正常远端前端没有本地音频）。
     * 由门面决定，界面不直接碰 stop_audio()/audio_backend_shutdown()。
     * 必须早于下面 media_session_shutdown() 释放主总线名：否则会留下
     * “名字没了、PipeWire 流还在”的窗口，新 TUI/新核心与旧进程各一路播放
     * → 叠播（多路重音）。 */
    player_teardown_audio();
    media_session_shutdown();
    library_shutdown();

    destroy_main_windows();

    /* 退出前把 TTY 守卫统计落进调试日志（验收证据：帧数/写入量/burst/
     * 修复轮数/最大修复带/F2/F3 次数）。非容器内是空操作。 */
    ui_tty_guard_log_stats();

    /* 关闭焦点上报（终端能力开关，必须在 endwin 之前写回）。 */
    appearance_shutdown();

    endwin();
    ui_restore_stdio();  /* 恢复真实 stderr，随后的退出错误才能显示在终端 */
    reset_album_cover_cache();
    info_release_cover_cache();
    remote_view_shutdown();
    remote_cleanup();
}
