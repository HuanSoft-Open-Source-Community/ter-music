/**
 * @file layout_geometry.c
 * @brief 主界面布局的像素几何实现
 *
 * @author 燕戏竹林 (yxzl666xx@outlook.com)
 */

#include "ui/layout_geometry.h"

#include <string.h>

void layout_geometry_main_area(int rows, int cols,
                               int *x, int *y, int *w, int *h)
{
    if (x) *x = 0;
    if (y) *y = 0;
    if (w) *w = cols;
    if (h) *h = rows > 0 ? rows - 1 : 0;   /* 最后一行是菜单提示条 */
}

/* 累计边界取整：相邻窗格共享边界时得到同一个像素坐标。 */
static int edge(int origin, int units, int extent)
{
    long long scaled = (long long)units * (long long)extent;
    return origin + (int)(scaled / LAYOUT_AREA_UNITS);
}

void layout_geometry_compute(const LayoutResolved *resolved, int rows, int cols,
                             LayoutGeometry *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));

    int area_x, area_y, area_w, area_h;
    layout_geometry_main_area(rows, cols, &area_x, &area_y, &area_w, &area_h);
    out->x = area_x;
    out->y = area_y;
    out->w = area_w;
    out->h = area_h;

    if (!resolved || area_w <= 0 || area_h <= 0) {
        return;
    }
    out->valid = 1;
    out->pane_count = LAYOUT_PANE_COUNT;

    for (int i = 0; i < resolved->pane_count && i < LAYOUT_MAX_PANES; i++) {
        const LayoutResolvedPane *pane = &resolved->panes[i];
        LayoutPaneRect *rect = &out->panes[pane->kind];
        rect->visible = 1;

        int sx = edge(area_x, pane->x, area_w);
        int ex = edge(area_x, pane->x + pane->w, area_w);
        int sy = edge(area_y, pane->y, area_h);
        int ey = edge(area_y, pane->y + pane->h, area_h);

        rect->x = sx;
        rect->y = sy;
        rect->w = ex - sx;
        rect->h = ey - sy;
        rect->has_cells = (rect->w > 0 && rect->h > 0) ? 1 : 0;
    }
}

void layout_geometry_rescue(int rows, int cols, LayoutGeometry *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));

    int area_x, area_y, area_w, area_h;
    layout_geometry_main_area(rows, cols, &area_x, &area_y, &area_w, &area_h);
    out->x = area_x;
    out->y = area_y;
    out->w = area_w;
    out->h = area_h;
    if (area_w <= 0 || area_h <= 0) {
        return;
    }

    out->valid = 1;
    out->pane_count = LAYOUT_PANE_COUNT;
    out->panes[LAYOUT_PANE_PLAYLIST].visible = 1;
    out->panes[LAYOUT_PANE_PLAYLIST].has_cells = 1;
    out->panes[LAYOUT_PANE_PLAYLIST].x = area_x;
    out->panes[LAYOUT_PANE_PLAYLIST].y = area_y;
    out->panes[LAYOUT_PANE_PLAYLIST].w = area_w;
    out->panes[LAYOUT_PANE_PLAYLIST].h = area_h;
}

/* 内容区最小尺寸 + 双轴各一格边框 = 可读所需的完整窗格矩形。 */
static void compact_need_cells(LayoutPaneKind kind, int *need_cols,
                               int *need_rows)
{
    int min_cols = 0;
    int min_rows = 0;
    layout_editor_min_cells_for_kind(kind, &min_cols, &min_rows);
    if (need_cols) {
        *need_cols = min_cols + 2;
    }
    if (need_rows) {
        *need_rows = min_rows + 2;
    }
}

int layout_compact_pane_readable(LayoutPaneKind kind, const LayoutPaneRect *rect)
{
    if (!rect || !rect->visible) {
        return 1;   /* 不显示的窗格不需要可读 */
    }
    if (!rect->has_cells) {
        return 0;
    }
    int need_cols = 0;
    int need_rows = 0;
    compact_need_cells(kind, &need_cols, &need_rows);
    return rect->w >= need_cols && rect->h >= need_rows;
}

/* 把 spec 映射到终端并逐窗格找第一个不可读的 visible 窗格。
 * 返回 1 = 有窗格不可读（out 写入证据）；0 = 全部可读、没有 visible 窗格
 * 或主区域为空/树无法解析。 */
static int compact_find_unreadable(const LayoutSpec *spec, int rows, int cols,
                                   LayoutCompactTrigger *out)
{
    if (!spec || rows <= 0 || cols <= 0) {
        return 0;
    }
    LayoutResolved resolved;
    if (layout_spec_resolve(spec, &resolved) != 0) {
        return 0;
    }
    LayoutGeometry geo;
    layout_geometry_compute(&resolved, rows, cols, &geo);
    if (!geo.valid) {
        return 0;
    }

    for (int i = 0; i < LAYOUT_PANE_COUNT; i++) {
        const LayoutPaneRect *rect = &geo.panes[i];
        if (!rect->visible) {
            continue;
        }
        if (layout_compact_pane_readable((LayoutPaneKind)i, rect)) {
            continue;
        }
        if (out) {
            compact_need_cells((LayoutPaneKind)i, &out->need_cols,
                               &out->need_rows);
            out->kind = (LayoutPaneKind)i;
            out->w = rect->w;
            out->h = rect->h;
        }
        return 1;
    }
    return 0;
}

LayoutCompactTier layout_compact_select(const LayoutSpec *spec, int rows,
                                        int cols, LayoutCompactTrigger *trigger)
{
    if (trigger) {
        memset(trigger, 0, sizeof(*trigger));
    }
    if (!compact_find_unreadable(spec, rows, cols, trigger)) {
        return LAYOUT_COMPACT_NONE;
    }
    /* 走到这里说明树可解析且主区域非空：是“放不下”，不是“没有界面”。 */

    /* 第一档：info 在上、controls 在下。只有两格都还读得出来才采用，
     * 否则退到第二档，避免“精简了但格子仍然挤成一团”。 */
    LayoutSpec compact;
    LayoutResolved compact_resolved;
    LayoutGeometry compact_geo;
    if (layout_compact_build(&compact, spec, LAYOUT_COMPACT_INFO_CONTROLS) == 0 &&
        layout_spec_resolve(&compact, &compact_resolved) == 0) {
        layout_geometry_compute(&compact_resolved, rows, cols, &compact_geo);
        if (compact_geo.valid &&
            layout_compact_pane_readable(LAYOUT_PANE_INFO,
                                         &compact_geo.panes[LAYOUT_PANE_INFO]) &&
            layout_compact_pane_readable(LAYOUT_PANE_CONTROLS,
                                         &compact_geo.panes[LAYOUT_PANE_CONTROLS])) {
            return LAYOUT_COMPACT_INFO_CONTROLS;
        }
    }

    /* 第二档：主区域非空就交给 controls 独占；极小终端下照旧裁剪，
     * 但不留空白（create_layout 之后的 newwin 失败兜底仍然在最后一层）。 */
    if (layout_compact_build(&compact, spec, LAYOUT_COMPACT_CONTROLS_ONLY) == 0 &&
        layout_spec_resolve(&compact, &compact_resolved) == 0) {
        layout_geometry_compute(&compact_resolved, rows, cols, &compact_geo);
        if (compact_geo.valid) {
            return LAYOUT_COMPACT_CONTROLS_ONLY;
        }
    }
    return LAYOUT_COMPACT_NONE;
}
