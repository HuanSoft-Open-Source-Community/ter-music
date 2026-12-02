/**
 * @file test_layout_fallback.c
 * @brief 终端过小时的布局精简回退（LayoutCompactTier）单元测试
 *
 * 覆盖：
 * 1. 可读性口径：内容区最小尺寸 + 2 格边框，逐窗格种类验证阈值；
 * 2. 触发与档位顺序：经典布局在若干 rows×cols 下 NONE → info+controls →
 *    controls-only，含 rows/cols 边界与“几乎放不下”的临界值；
 * 3. 恢复：同一布局放大后重新判定回到 NONE（判定必须无状态）；
 * 4. 歌词格让位：摘掉歌词格后同一尺寸不再触发；
 * 5. 退化输入：空规格、NULL、主区域为空、极小终端、几何无效；
 * 6. 构造器：两档几何、base 配色沿用、id 沿用、NONE/未知档拒绝；
 * 7. 视图闸门与档位短名；
 * 8. 单窗格与并排布局（仅 controls、仅 playlist、row 500 各半）在
 *    100x4/100x10/200x20 的档位与 trigger.kind（布局相对判定，不是
 *    终端绝对尺寸）。
 *
 * 另：compact → 全屏 playlist rescue 的档位提交流程在 create_layout()
 * 里，需要 ncurses 窗口环境，无法在本单测链接运行；其顺序契约见
 * src/.../ui/layout.c 的 commit_compact_tier() 调用点（创建窗格成功后才
 * 提交；rescue 分支提交 NONE 并记 "playlist-rescue"）。
 *
 * 运行：scripts/test/run-unit-tests.sh test_layout_fallback
 * 依赖（见同名 .srcs）：layout_spec.c + layout_geometry.c
 */

#include "ui/layout_geometry.h"
#include "ui/layout_spec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, what)                                                    \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            printf("  FAIL %s (%s:%d)\n", what, __FILE__, __LINE__);         \
        }                                                                    \
    } while (0)

static LayoutPaneRect rect_of(int w, int h)
{
    LayoutPaneRect rect;
    memset(&rect, 0, sizeof(rect));
    rect.visible = 1;
    rect.has_cells = (w > 0 && h > 0) ? 1 : 0;
    rect.w = w;
    rect.h = h;
    return rect;
}

/* 解析一段单布局 JSON；失败直接判 FAIL 并返回空规格。 */
static LayoutSpec parse_one(const char *json)
{
    LayoutCatalog catalog;
    char err[192] = "";
    LayoutSpec spec;
    memset(&spec, 0, sizeof(spec));
    if (layout_spec_parse(json, strlen(json), &catalog, err, sizeof(err)) != 0 ||
        catalog.count != 1) {
        g_failures++;
        printf("  FAIL parse json: %s\n", err);
        return spec;
    }
    return catalog.layouts[0];
}

/* 经典布局（classic 兜底树）在 rows×cols 下的判定。 */
static LayoutCompactTier classic_select(int rows, int cols,
                                        LayoutCompactTrigger *trigger)
{
    LayoutSpec classic;
    if (layout_spec_build_fallback(&classic) != 0) {
        g_failures++;
        return LAYOUT_COMPACT_NONE;
    }
    return layout_compact_select(&classic, rows, cols, trigger);
}

static void test_readable_thresholds(void)
{
    puts("[readable] 内容区阈值 = 最小内容 + 2 格边框");

    /* playlist / info / controls 的内容区都是 12x3 → 完整矩形 14x5。 */
    LayoutPaneKind normal[] = {LAYOUT_PANE_PLAYLIST, LAYOUT_PANE_INFO,
                               LAYOUT_PANE_CONTROLS};
    for (size_t i = 0; i < sizeof(normal) / sizeof(normal[0]); i++) {
        LayoutPaneRect ok = rect_of(14, 5);
        LayoutPaneRect narrow = rect_of(13, 5);
        LayoutPaneRect short_rect = rect_of(14, 4);
        CHECK(layout_compact_pane_readable(normal[i], &ok) == 1,
              "普通窗格 14x5 可读");
        CHECK(layout_compact_pane_readable(normal[i], &narrow) == 0,
              "普通窗格 13x5 不可读");
        CHECK(layout_compact_pane_readable(normal[i], &short_rect) == 0,
              "普通窗格 14x4 不可读");
    }

    /* lyrics 内容区 12x2 → 14x4。 */
    LayoutPaneRect lyrics_ok = rect_of(14, 4);
    LayoutPaneRect lyrics_short = rect_of(14, 3);
    CHECK(layout_compact_pane_readable(LAYOUT_PANE_LYRICS, &lyrics_ok) == 1,
          "歌词 14x4 可读");
    CHECK(layout_compact_pane_readable(LAYOUT_PANE_LYRICS, &lyrics_short) == 0,
          "歌词 14x3 不可读");

    /* spectrum 内容区 8x2 → 10x4；vinyl 内容区 8x3 → 10x5。 */
    LayoutPaneRect spectrum_ok = rect_of(10, 4);
    LayoutPaneRect spectrum_narrow = rect_of(9, 4);
    CHECK(layout_compact_pane_readable(LAYOUT_PANE_SPECTRUM, &spectrum_ok) == 1,
          "频谱 10x4 可读");
    CHECK(layout_compact_pane_readable(LAYOUT_PANE_SPECTRUM,
                                       &spectrum_narrow) == 0,
          "频谱 9x4 不可读");

    LayoutPaneRect vinyl_ok = rect_of(10, 5);
    LayoutPaneRect vinyl_short = rect_of(10, 4);
    CHECK(layout_compact_pane_readable(LAYOUT_PANE_VINYL, &vinyl_ok) == 1,
          "黑胶 10x5 可读");
    CHECK(layout_compact_pane_readable(LAYOUT_PANE_VINYL, &vinyl_short) == 0,
          "黑胶 10x4 不可读");

    /* 未参与布局的窗格不参与判定；visible 但 0 格必然不可读。 */
    LayoutPaneRect hidden;
    memset(&hidden, 0, sizeof(hidden));
    CHECK(layout_compact_pane_readable(LAYOUT_PANE_PLAYLIST, &hidden) == 1,
          "不可见窗格视为可读");
    LayoutPaneRect zero_cells = rect_of(20, 0);
    zero_cells.visible = 1;
    CHECK(layout_compact_pane_readable(LAYOUT_PANE_PLAYLIST, &zero_cells) == 0,
          "visible 但 0 格不可读");
    CHECK(layout_compact_pane_readable(LAYOUT_PANE_PLAYLIST, NULL) == 1,
          "NULL 矩形视为可读（不触发）");
}

static void test_trigger_order(void)
{
    puts("[select] 触发与档位顺序");

    LayoutCompactTrigger trigger;
    CHECK(classic_select(30, 100, &trigger) == LAYOUT_COMPACT_NONE,
          "classic 100x30 不触发");
    CHECK(trigger.kind == LAYOUT_PANE_PLAYLIST && trigger.w == 0 &&
              trigger.h == 0 && trigger.need_cols == 0 && trigger.need_rows == 0,
          "NONE 时触发证据清零");

    /* 100x21：主区域 20 行，频谱恰 4 行 → 刚好可读。 */
    CHECK(classic_select(21, 100, &trigger) == LAYOUT_COMPACT_NONE,
          "classic 100x21 频谱 4 行恰好可读，不触发");

    /* 100x20：频谱只剩 3 行 → 触发，首选 info+controls（各 9/10 行）。 */
    CHECK(classic_select(20, 100, &trigger) == LAYOUT_COMPACT_INFO_CONTROLS,
          "classic 100x20 触发第一档");
    CHECK(trigger.kind == LAYOUT_PANE_SPECTRUM,
          "触发窗格是频谱");
    CHECK(trigger.w == 32 && trigger.h == 3,
          "触发证据记录频谱实际尺寸 32x3");
    CHECK(trigger.need_cols == 10 && trigger.need_rows == 4,
          "触发证据记录频谱要求尺寸 10x4");

    /* 100x11：主区域 10 行，info/controls 各 5 行 → 仍是第一档。 */
    CHECK(classic_select(11, 100, &trigger) == LAYOUT_COMPACT_INFO_CONTROLS,
          "classic 100x11 仍是 info+controls");

    /* 100x10：主区域 9 行，两格各 4 行（+1 边框=5 需 5）→ 只能 controls。 */
    CHECK(classic_select(10, 100, &trigger) == LAYOUT_COMPACT_CONTROLS_ONLY,
          "classic 100x10 退到 controls-only");

    /* 宽边界：cols=14 两格仍可读 → 第一档；cols=13 → 第二档。 */
    CHECK(classic_select(30, 14, &trigger) == LAYOUT_COMPACT_INFO_CONTROLS,
          "classic 100x30 宽度 14 触发后仍用 info+controls");
    CHECK(classic_select(30, 13, &trigger) == LAYOUT_COMPACT_CONTROLS_ONLY,
          "宽度 13 只能 controls-only");

    /* 2 行终端：主区域 1 行，第一档放不下 → 第二档照旧裁剪。 */
    CHECK(classic_select(2, 100, &trigger) == LAYOUT_COMPACT_CONTROLS_ONLY,
          "2 行终端仍给 controls-only");
    /* 1 行终端：主区域为空（末行留给提示条），没有可画区域。 */
    CHECK(classic_select(1, 100, &trigger) == LAYOUT_COMPACT_NONE,
          "1 行终端没有主区域，不触发");
    CHECK(classic_select(0, 0, &trigger) == LAYOUT_COMPACT_NONE,
          "0x0 终端不触发");
}

static void test_layout_shapes(void)
{
    puts("[select] 单窗格与并排布局的边界尺寸");

    /* 三种用户常见布局：只留 controls、只留 playlist、左右各半。
     * 100x4 主区域仅 3 行，任何窗格都低于 14x5/10x4 的可读下限，
     * 且 info+controls 各分 1/2 行也不够 → 一律落到 controls-only；
     * 100x10 与 200x20 主区域分别为 9/19 行，窗格都达标 → 不触发。 */
    LayoutSpec controls = parse_one(
        "{\"version\":2,\"layouts\":[{\"id\":\"controls\",\"name\":\"Controls\","
        "\"tree\":{\"pane\":\"controls\"}}]}");
    if (controls.root >= 0) {
        LayoutCompactTrigger trigger;
        CHECK(layout_compact_select(&controls, 4, 100, &trigger) ==
                  LAYOUT_COMPACT_CONTROLS_ONLY,
              "仅 controls 在 100x4 退到 controls-only");
        CHECK(trigger.kind == LAYOUT_PANE_CONTROLS &&
                  trigger.w == 100 && trigger.h == 3 &&
                  trigger.need_cols == 14 && trigger.need_rows == 5,
              "仅 controls 的触发证据是 controls 100x3（需 14x5）");
        CHECK(layout_compact_select(&controls, 10, 100, &trigger) ==
                  LAYOUT_COMPACT_NONE,
              "仅 controls 在 100x10 不触发");
        CHECK(layout_compact_select(&controls, 20, 200, &trigger) ==
                  LAYOUT_COMPACT_NONE,
              "仅 controls 在 200x20 不触发");
    }

    LayoutSpec playlist = parse_one(
        "{\"version\":2,\"layouts\":[{\"id\":\"playlist\",\"name\":\"Playlist\","
        "\"tree\":{\"pane\":\"playlist\"}}]}");
    if (playlist.root >= 0) {
        LayoutCompactTrigger trigger;
        CHECK(layout_compact_select(&playlist, 4, 100, &trigger) ==
                  LAYOUT_COMPACT_CONTROLS_ONLY,
              "仅 playlist 在 100x4 退到 controls-only");
        CHECK(trigger.kind == LAYOUT_PANE_PLAYLIST &&
                  trigger.w == 100 && trigger.h == 3,
              "仅 playlist 的触发证据是 playlist 100x3");
        CHECK(layout_compact_select(&playlist, 10, 100, &trigger) ==
                  LAYOUT_COMPACT_NONE,
              "仅 playlist 在 100x10 不触发");
        CHECK(layout_compact_select(&playlist, 20, 200, &trigger) ==
                  LAYOUT_COMPACT_NONE,
              "仅 playlist 在 200x20 不触发");
    }

    LayoutSpec side = parse_one(
        "{\"version\":2,\"layouts\":[{\"id\":\"side\",\"name\":\"Side\","
        "\"tree\":{\"split\":\"row\",\"ratio\":500,\"children\":["
        "{\"pane\":\"playlist\"},{\"pane\":\"controls\"}]}}]}");
    if (side.root >= 0) {
        LayoutCompactTrigger trigger;
        CHECK(layout_compact_select(&side, 4, 100, &trigger) ==
                  LAYOUT_COMPACT_CONTROLS_ONLY,
              "左右各半在 100x4 退到 controls-only");
        CHECK(trigger.kind == LAYOUT_PANE_PLAYLIST &&
                  trigger.w == 50 && trigger.h == 3,
              "左右各半的触发证据是左栏 playlist 50x3");
        CHECK(layout_compact_select(&side, 10, 100, &trigger) ==
                  LAYOUT_COMPACT_NONE,
              "左右各半在 100x10 不触发");
        CHECK(layout_compact_select(&side, 20, 200, &trigger) ==
                  LAYOUT_COMPACT_NONE,
              "左右各半在 200x20 不触发");
    }
}

static void test_recovery(void)
{
    puts("[select] 无状态：放大后恢复 NONE");

    LayoutCompactTrigger trigger;
    CHECK(classic_select(20, 100, &trigger) == LAYOUT_COMPACT_INFO_CONTROLS,
          "缩小到 100x20 先触发");
    CHECK(classic_select(30, 100, &trigger) == LAYOUT_COMPACT_NONE,
          "同一布局放大回 100x30 立即恢复");
    CHECK(classic_select(20, 100, &trigger) == LAYOUT_COMPACT_INFO_CONTROLS,
          "再次缩小时重新触发（判定不缓存）");
}

static void test_lyrics_suppression(void)
{
    puts("[select] 歌词格让位后不再触发");

    /* 上下两格的布局：100x10 时主区域 9 行，playlist 只能分到 4 行（需 5），
     * 让位摘掉歌词格后 playlist 独占 9 行 → 不再触发。 */
    LayoutSpec stacked = parse_one(
        "{\"version\":2,\"layouts\":[{\"id\":\"stacked\",\"name\":\"Stacked\","
        "\"tree\":{\"split\":\"col\",\"ratio\":500,\"children\":["
        "{\"pane\":\"playlist\"},{\"pane\":\"lyrics\"}]}}]}");
    if (stacked.root < 0) {
        return;
    }

    LayoutCompactTrigger trigger;
    CHECK(layout_compact_select(&stacked, 10, 100, &trigger) !=
              LAYOUT_COMPACT_NONE,
          "含歌词格时 100x10 触发精简");

    LayoutSpec suppressed = stacked;
    CHECK(layout_spec_remove_pane(&suppressed, LAYOUT_PANE_LYRICS) == 0,
          "摘除歌词格成功");
    CHECK(layout_compact_select(&suppressed, 10, 100, &trigger) ==
              LAYOUT_COMPACT_NONE,
          "摘掉歌词格后同一尺寸不再触发");
}

static void test_degenerate_inputs(void)
{
    puts("[select] 退化输入");

    LayoutCompactTrigger trigger;
    CHECK(layout_compact_select(NULL, 30, 100, &trigger) == LAYOUT_COMPACT_NONE,
          "NULL 规格不触发");

    LayoutSpec empty;
    layout_spec_init(&empty);
    CHECK(layout_compact_select(&empty, 30, 100, &trigger) ==
              LAYOUT_COMPACT_NONE,
          "空规格（无树）不触发");

    /* 自定义 1% 窗格：终端很大也照样触发（语义是 layout-relative）。 */
    LayoutSpec tiny = parse_one(
        "{\"version\":2,\"layouts\":[{\"id\":\"tiny\",\"name\":\"Tiny\","
        "\"tree\":{\"split\":\"row\",\"ratio\":10,\"children\":["
        "{\"pane\":\"playlist\"},{\"pane\":\"info\"}]}}]}");
    if (tiny.root >= 0) {
        CHECK(layout_compact_select(&tiny, 30, 100, &trigger) !=
                  LAYOUT_COMPACT_NONE,
              "大终端 + 1% 窗格仍触发");
        CHECK(trigger.kind == LAYOUT_PANE_PLAYLIST,
              "触发窗格是过窄的播放列表");
    }
}

static void test_builder(void)
{
    puts("[build] 两档构造与配色沿用");

    LayoutSpec base;
    CHECK(layout_spec_build_fallback(&base) == 0, "classic 兜底可构造");
    base.panes[LAYOUT_PANE_INFO].fg = 3;
    base.panes[LAYOUT_PANE_INFO].bg = 4;
    base.panes[LAYOUT_PANE_INFO].border_fg = 5;
    base.panes[LAYOUT_PANE_CONTROLS].fg = 6;

    LayoutSpec out;
    CHECK(layout_compact_build(&out, &base, LAYOUT_COMPACT_NONE) == -1,
          "NONE 不需要构造");
    CHECK(layout_compact_build(&out, &base, (LayoutCompactTier)99) == -1,
          "未知档位拒绝");
    CHECK(layout_compact_build(NULL, &base, LAYOUT_COMPACT_INFO_CONTROLS) == -1,
          "NULL 输出拒绝");

    CHECK(layout_compact_build(&out, &base, LAYOUT_COMPACT_INFO_CONTROLS) == 0,
          "构造 info+controls 成功");
    CHECK(out.pane_count == 2, "info+controls 恰好两格");
    CHECK(out.panes[LAYOUT_PANE_INFO].enabled == 1 &&
              out.panes[LAYOUT_PANE_CONTROLS].enabled == 1,
          "info 与 controls 都在树里");
    CHECK(out.panes[LAYOUT_PANE_PLAYLIST].enabled == 0 &&
              out.panes[LAYOUT_PANE_LYRICS].enabled == 0,
          "精简布局不含播放列表/歌词");
    CHECK(out.panes[LAYOUT_PANE_INFO].fg == 3 &&
              out.panes[LAYOUT_PANE_INFO].bg == 4 &&
              out.panes[LAYOUT_PANE_INFO].border_fg == 5,
          "info 配色沿用 base");
    CHECK(out.panes[LAYOUT_PANE_CONTROLS].fg == 6,
          "controls 配色沿用 base");
    CHECK(strcmp(out.id, base.id) == 0 && strcmp(out.name, base.name) == 0,
          "id/name 沿用 base（仅供日志与标题）");
    CHECK(out.normalized == 0, "精简规格不标记自动适配");
    char err[192] = "";
    CHECK(layout_spec_validate(&out, err, sizeof(err)) == 0,
          "info+controls 通过严格平铺校验");

    LayoutResolved resolved;
    LayoutGeometry geo;
    CHECK(layout_spec_resolve(&out, &resolved) == 0, "info+controls 可解析");
    layout_geometry_compute(&resolved, 20, 100, &geo);
    CHECK(geo.valid == 1, "info+controls 几何有效");
    CHECK(geo.panes[LAYOUT_PANE_INFO].y == 0 &&
              geo.panes[LAYOUT_PANE_INFO].h == 9,
          "info 占主区域上半（19 行的 500‰）");
    CHECK(geo.panes[LAYOUT_PANE_CONTROLS].y == 9 &&
              geo.panes[LAYOUT_PANE_CONTROLS].h == 10,
          "controls 占主区域下半并保留最后一行提示条");
    CHECK(geo.panes[LAYOUT_PANE_INFO].w == 100 &&
              geo.panes[LAYOUT_PANE_CONTROLS].w == 100,
          "两格都占满全宽");

    CHECK(layout_compact_build(&out, &base, LAYOUT_COMPACT_CONTROLS_ONLY) == 0,
          "构造 controls-only 成功");
    CHECK(out.pane_count == 1 &&
              out.panes[LAYOUT_PANE_CONTROLS].enabled == 1 &&
              out.panes[LAYOUT_PANE_INFO].enabled == 0,
          "controls-only 只有控制区");
    CHECK(layout_spec_validate(&out, err, sizeof(err)) == 0,
          "controls-only 通过严格平铺校验");
    CHECK(layout_spec_resolve(&out, &resolved) == 0, "controls-only 可解析");
    layout_geometry_compute(&resolved, 10, 100, &geo);
    CHECK(geo.valid == 1 && geo.panes[LAYOUT_PANE_CONTROLS].h == 9 &&
              geo.panes[LAYOUT_PANE_CONTROLS].w == 100,
          "controls-only 占满主区域（末行留给提示条）");

    /* base 为 NULL：仍能构造，配色回到“跟随主题”默认值。 */
    CHECK(layout_compact_build(&out, NULL, LAYOUT_COMPACT_CONTROLS_ONLY) == 0,
          "base 为 NULL 仍可构造");
    CHECK(out.panes[LAYOUT_PANE_CONTROLS].fg == -2,
          "无 base 时配色继承主题");
}

static void test_gate_and_name(void)
{
    puts("[gate] 视图闸门与档位短名");

    CHECK(layout_compact_decision_allowed(1, 0) == 1,
          "主视图 + 无编辑器 → 判定");
    CHECK(layout_compact_decision_allowed(1, 1) == 0,
          "编辑器打开 → 跳过");
    CHECK(layout_compact_decision_allowed(0, 0) == 0,
          "非主视图 → 跳过");

    CHECK(strcmp(layout_compact_tier_name(LAYOUT_COMPACT_NONE), "none") == 0,
          "NONE 短名");
    CHECK(strcmp(layout_compact_tier_name(LAYOUT_COMPACT_INFO_CONTROLS),
                 "info+controls") == 0,
          "第一档短名");
    CHECK(strcmp(layout_compact_tier_name(LAYOUT_COMPACT_CONTROLS_ONLY),
                 "controls-only") == 0,
          "第二档短名");
    CHECK(strcmp(layout_compact_tier_name((LayoutCompactTier)99), "unknown") == 0,
          "未知档位短名");
}

int main(void)
{
    test_readable_thresholds();
    test_trigger_order();
    test_layout_shapes();
    test_recovery();
    test_lyrics_suppression();
    test_degenerate_inputs();
    test_builder();
    test_gate_and_name();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures == 0) {
        puts("PASS");
        return 0;
    }
    puts("FAIL");
    return 1;
}
