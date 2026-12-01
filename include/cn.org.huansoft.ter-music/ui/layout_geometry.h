/**
 * @file layout_geometry.h
 * @brief 主界面布局的像素几何（纯算术，无 ncurses 依赖）
 *
 * 输入是分栏树展开后的千分比矩形，输出每个窗格在终端主区域内的
 * 单元格矩形。主区域 = 终端去掉底部菜单栏后的全部区域。
 *
 * @author 燕戏竹林 (yxzl666xx@outlook.com)
 */

#ifndef UI_LAYOUT_GEOMETRY_H
#define UI_LAYOUT_GEOMETRY_H

#include "ui/layout_spec.h"

typedef struct {
    int visible;        /* 解析后的可见性 */
    int has_cells;      /* w > 0 && h > 0；0 表示小于一个像素，无窗口 */
    int x, y, w, h;     /* 终端单元格坐标（0 基） */
} LayoutPaneRect;

typedef struct {
    int valid;          /* 1 = 主区域非空 */
    int x, y, w, h;     /* 主区域 */
    int pane_count;
    LayoutPaneRect panes[LAYOUT_PANE_COUNT];
} LayoutGeometry;

/**
 * @brief 计算主区域：终端去掉底部菜单栏（最后一行）。
 */
void layout_geometry_main_area(int rows, int cols,
                               int *x, int *y, int *w, int *h);

/**
 * @brief 把分栏树展开结果映射到单元格。
 *
 * 共享边界使用同一 floor 公式，强制平铺的布局在像素级也不会产生
 * 缝隙或重叠。宽或高为 0 的窗格 has_cells=0。
 */
void layout_geometry_compute(const LayoutResolved *resolved, int rows, int cols,
                             LayoutGeometry *out);

/* ── 精简回退判定（纯算术，无 ncurses 依赖）─────────────────────────
 * 触发口径按“内容区”而非整窗格：窗格有 1 格边框，因此完整矩形至少是
 * 编辑器最小内容区各轴 +2。任一 visible 窗格达不到该下限即视为当前终端
 * 放不下这套布局，交给 ui/layout.c 临时精简；不可见窗格不参与判定。 */
typedef struct {
    LayoutPaneKind kind;        /* 触发回退的窗格种类 */
    int w, h;                   /* 该窗格在主区域里的完整矩形（单元格） */
    int need_cols, need_rows;   /* 判定要求的完整矩形下限（内容区 + 2 边框） */
} LayoutCompactTrigger;

/**
 * @brief 单个窗格在当前几何下是否可读（按内容区口径）。
 *
 * 不可见窗格（未参与布局）一律视为可读；visible 但 0 格必然不可读。
 * @return 1 可读；0 不可读或参数非法。
 */
int layout_compact_pane_readable(LayoutPaneKind kind,
                                 const LayoutPaneRect *rect);

/**
 * @brief 判断当前终端是否需要精简回退，并给出档位与触发证据。
 *
 * 判定顺序：
 * 1. 把 spec 映射到 rows×cols；主区域为空或树无法解析 → NONE；
 * 2. 逐 visible 窗格检查可读性，全部达标 → NONE；
 * 3. 试 info+controls 两格，两者都可读 → INFO_CONTROLS；
 * 4. 否则主区域非空 → CONTROLS_ONLY（极小终端仍裁剪显示，不留空白）。
 *
 * 只读 spec 与尺寸，不改任何状态；trigger 可为 NULL，非空时写入首个
 * 不可读窗格的种类、实际尺寸与要求尺寸（NONE 时全部清零）。
 */
LayoutCompactTier layout_compact_select(const LayoutSpec *spec, int rows,
                                        int cols, LayoutCompactTrigger *trigger);

/**
 * @brief 保底几何：单窗格全屏 playlist。
 *
 * 仅在选中布局的某个正面积窗格 newwin 失败时使用，保证主区域仍有
 * 一个窗口填满，不留下空白。主区域为空时 valid=0。
 */
void layout_geometry_rescue(int rows, int cols, LayoutGeometry *out);

#endif /* UI_LAYOUT_GEOMETRY_H */
