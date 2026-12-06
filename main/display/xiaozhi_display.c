#include "display/xiaozhi_display.h"
#include "esp_lvgl_port.h"
#include "display/xiaozhi_lcd_tjpgd.h"
#include "esp_log.h"
#include "lv_demos.h"
#include "font_emoji.h" // emoji 字体（函数式接口，不是对象）
#include "common/common_types.h"
#include "string.h"

#define TAG "xiaozhi_display"

/* 屏幕分辨率（与 xiaozhi_lcd_tjpgd.c 保持一致） */
#define LCD_V_RES 320
#define LCD_H_RES 240
/* LVGL 绘制缓冲区高度：240 * 10 像素，双缓冲共约 9.6KB 内部 RAM */
#define LCD_DRAW_BUFF_HEIGHT 10

/* ---------- 布局常量（单位：像素，对应 240×320 竖屏） ---------- */
#define RING_SIZE       120              /* 光环外径 */
#define RING_DISC_SIZE  114              /* 环内底盘直径，环宽 = (120-114)/2 = 3 */
#define RING_TOP        62               /* 光环上边缘 */
#define RING_CENTER_Y   (RING_TOP + RING_SIZE / 2)   /* 光环中心 y = 122 */
#define RING_OFFSET_Y   (RING_CENTER_Y - LCD_V_RES / 2) /* 相对屏幕中心的偏移 = -38 */
#define GLOW_SIZE       172              /* 环后面那圈静态暖光（径向渐变，边缘透明） */
#define TEXT_X          18               /* 文案块左右边距 */
#define TEXT_WIDTH      (LCD_H_RES - TEXT_X * 2)  /* 204 */
#define TEXT_TOP        194              /* 文案块上边缘（常规状态） */
#define TEXT_TOP_SETUP  212              /* 配网状态：让位给二维码卡片 */
#define WAVE_BAR_COUNT  12
#define WAVE_BAR_W      3
#define WAVE_BAR_GAP    7                /* 3px 宽 + 4px 间距 */
#define WAVE_BOTTOM     30               /* 声波区下边缘距屏幕底 */
#define WAVE_CENTER_Y   (LCD_V_RES - WAVE_BOTTOM - 11) /* 声波区中心 y = 279 */
#define WAVE_OFFSET_Y   (WAVE_CENTER_Y - LCD_V_RES / 2) /* = 119 */
#define HINT_BOTTOM     10
#define QR_CARD_SIZE    144
#define QR_SIZE         122
#define QR_CARD_TOP     56

/* ---------- 动画开关（吃帧率时逐个关掉） ---------- */
#define UI_ANIM_RING_ROTATE 1  /* 光环持续旋转：每帧重绘 120×120 区域 */
#define UI_ANIM_RIPPLE      1  /* 两圈向外扩散的涟漪 */
#define UI_ANIM_WAVE        1  /* 聆听/回答时的声波跳动 */

/* ---------- 配色：暖纸（米白 + 陶土橙），已按实机观感整体压深一档 ---------- */
#define COL_BG_TOP       0xEDE3D4  /* 背景渐变：上 */
#define COL_BG_BOTTOM    0xE2D4C0  /* 背景渐变：下 */
#define COL_CARD         0xFFF8EE  /* 胶囊 / 二维码卡片白 */
#define COL_SHADOW       0x6B4F2A  /* 阴影（暖棕，比纯黑柔和） */
#define COL_INK          0x241F1B  /* 主文案：墨棕 */
#define COL_SUB          0x7A6C5D  /* 副文案 */
#define COL_HINT         0x968674  /* 底部提示 */
#define COL_PILL_TEXT    0x6B5D4F  /* 状态胶囊文字 */
#define COL_TERRA        0xD4582E  /* 陶土橙：待机主色 */
#define COL_TERRA_DEEP   0xBD3D19  /* 浓橙：聆听主色 */
#define COL_AMBER        0xE8852B  /* 琥珀：渐变另一端 */
#define COL_GOLD         0xD4881C  /* 金：回答主色 */
#define COL_PEACH        0xF3B37A  /* 环上的浅色过渡 */
#define COL_DISC_TOP     0xFFF3E4  /* 环内底盘渐变：上 */
#define COL_DISC_BOTTOM  0xFFD0AA  /* 环内底盘渐变：下 */

static lv_display_t *lvgl_disp = NULL;
LV_FONT_DECLARE(font_puhui_14_1); // 普黑体 14px 全字库（6650 字形，1bpp 点阵，覆盖全部常用汉字）

/* 界面控件句柄：构建一次，后续只改文字/颜色，不重建对象 */
lv_obj_t *status_label; /* 顶部状态胶囊里的文字 */
lv_obj_t *emoji_bg;     /* 环内底盘 */
lv_obj_t *emoji_label;  /* 64px emoji */
lv_obj_t *text_label;   /* 主文案（show_string 改这个） */
lv_obj_t *hint_label;   /* 底部操作提示 */

static lv_obj_t *status_pill;              /* 状态胶囊容器 */
static lv_obj_t *status_dot;               /* 胶囊里的状态点 */
static lv_obj_t *glow;                     /* 环后的静态暖光 */
static lv_obj_t *ring;                     /* 光环本体（旋转的就是它） */
static lv_obj_t *ripple[2];                /* 两圈涟漪 */
static lv_obj_t *text_cont;                /* 主/副文案容器（纵向流式排布） */
static lv_obj_t *sub_label;                /* 副文案 */
static lv_obj_t *wave_bar[WAVE_BAR_COUNT]; /* 声波条 */
static lv_obj_t *qr_card = NULL;           /* 二维码白卡片 */
static lv_obj_t *qr = NULL;                /* 二维码本体 */

static xiaozhi_ui_state_t ui_state = XIAOZHI_UI_IDLE;
static bool state_locked = false; /* 显式调用过 set_state 后，不再从 tip 文本推断 */
static bool sub_locked = false;   /* 显式调用过 show_sub 后，不再跟随状态切换 */

/* ---------- 渐变描述符（静态，LVGL 只保存指针，改内容后要重新 set_style） ---------- */
/* 圆锥渐变：角度单位是"度"，圆心必须用 lv_pct() 表示（内部按百分比换算） */
static lv_grad_dsc_t ring_grad[3]; /* 下标 = 状态：0 待机 / 1 聆听 / 2 回答 */
static lv_grad_dsc_t glow_grad;    /* 径向渐变：中心带色 → 边缘全透明 */

#define GRAD_IDX(st) ((st) == XIAOZHI_UI_LISTEN ? 1 : ((st) == XIAOZHI_UI_TALK ? 2 : 0))

/* 创建一个用于存储表情包的数组 */
const eomji_t emoji_array[21] = {
    {.name = "neutral", .eomji = "😶"},
    {.name = "happy", .eomji = "🙂"},
    {.name = "laughing", .eomji = "😆"},
    {.name = "funny", .eomji = "😂"},
    {.name = "sad", .eomji = "😔"},
    {.name = "angry", .eomji = "😠"},
    {.name = "crying", .eomji = "😭"},
    {.name = "loving", .eomji = "😍"},
    {.name = "embarrassed", .eomji = "😳"},
    {.name = "surprised", .eomji = "😲"},
    {.name = "shocked", .eomji = "😱"},
    {.name = "thinking", .eomji = "🤔"},
    {.name = "winking", .eomji = "😉"},
    {.name = "cool", .eomji = "😎"},
    {.name = "relaxed", .eomji = "😌"},
    {.name = "delicious", .eomji = "🤤"},
    {.name = "kissy", .eomji = "😘"},
    {.name = "confident", .eomji = "😏"},
    {.name = "sleepy", .eomji = "😴"},
    {.name = "silly", .eomji = "😜"},
    {.name = "confused", .eomji = "🙄"},
};

/* ================= 动画回调 ================= */
static void anim_set_size_cb(void *var, int32_t v)
{
    lv_obj_set_size((lv_obj_t *)var, v, v);
}

static void anim_set_border_opa_cb(void *var, int32_t v)
{
    lv_obj_set_style_border_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

static void anim_set_rotation_cb(void *var, int32_t v)
{
    lv_obj_set_style_transform_rotation((lv_obj_t *)var, v, 0); /* 单位 0.1° */
}

static void anim_set_height_cb(void *var, int32_t v)
{
    lv_obj_set_height((lv_obj_t *)var, v);
}

/* 停掉所有界面动画（改状态前先停，避免同一控件挂两套动画） */
static void ui_anim_stop_all(void)
{
    lv_anim_delete(ring, anim_set_rotation_cb);
    for (int i = 0; i < 2; i++)
    {
        lv_anim_delete(ripple[i], anim_set_size_cb);
        lv_anim_delete(ripple[i], anim_set_border_opa_cb);
    }
    for (int i = 0; i < WAVE_BAR_COUNT; i++)
    {
        lv_anim_delete(wave_bar[i], anim_set_height_cb);
    }
}

/* 按状态启动动画：聆听时涟漪更快、声波跳动；待机/配网时声波静默 */
static void ui_anim_start(xiaozhi_ui_state_t st)
{
    const bool active = (st == XIAOZHI_UI_LISTEN || st == XIAOZHI_UI_TALK);
    const uint32_t ripple_ms = (st == XIAOZHI_UI_LISTEN) ? 1600 : 2800;
    lv_anim_t a;

#if UI_ANIM_RING_ROTATE
    lv_anim_init(&a);
    lv_anim_set_var(&a, ring);
    lv_anim_set_exec_cb(&a, anim_set_rotation_cb);
    lv_anim_set_values(&a, 0, 3600);
    lv_anim_set_duration(&a, 10000); /* 10 秒一圈，慢转不抢眼 */
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_start(&a);
#endif

#if UI_ANIM_RIPPLE
    if (st != XIAOZHI_UI_SETUP)
    {
        for (int i = 0; i < 2; i++)
        {
            /* 尺寸：120 → 194 */
            lv_anim_init(&a);
            lv_anim_set_var(&a, ripple[i]);
            lv_anim_set_exec_cb(&a, anim_set_size_cb);
            lv_anim_set_values(&a, RING_SIZE, RING_SIZE + 74);
            lv_anim_set_duration(&a, ripple_ms);
            lv_anim_set_delay(&a, i * ripple_ms / 2);
            lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
            lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
            lv_anim_start(&a);

            /* 描边透明度：同步淡出 */
            lv_anim_init(&a);
            lv_anim_set_var(&a, ripple[i]);
            lv_anim_set_exec_cb(&a, anim_set_border_opa_cb);
            lv_anim_set_values(&a, LV_OPA_40, LV_OPA_TRANSP);
            lv_anim_set_duration(&a, ripple_ms);
            lv_anim_set_delay(&a, i * ripple_ms / 2);
            lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
            lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
            lv_anim_start(&a);
        }
    }
#endif

#if UI_ANIM_WAVE
    if (active)
    {
        const uint32_t wave_ms = (st == XIAOZHI_UI_LISTEN) ? 900 : 1200;
        for (int i = 0; i < WAVE_BAR_COUNT; i++)
        {
            lv_anim_init(&a);
            lv_anim_set_var(&a, wave_bar[i]);
            lv_anim_set_exec_cb(&a, anim_set_height_cb);
            lv_anim_set_values(&a, 4, 20);
            lv_anim_set_duration(&a, wave_ms);
            lv_anim_set_reverse_duration(&a, wave_ms); /* 往复，形成起伏 */
            lv_anim_set_delay(&a, i * 130);
            lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
            lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
            lv_anim_start(&a);
        }
    }
#endif
}

/* ================= 渐变初始化 ================= */
/* 三套圆锥渐变，每套 5 个色标，首尾同色保证 360° 闭合处无缝 */
static void ui_grad_init(void)
{
    static const uint8_t fracs[5] = {0, 64, 128, 191, 255};

    const lv_color_t idle_cols[5] = {
        lv_color_hex(COL_TERRA), lv_color_hex(COL_AMBER), lv_color_hex(COL_PEACH),
        lv_color_hex(COL_AMBER), lv_color_hex(COL_TERRA)};
    const lv_color_t listen_cols[5] = {
        lv_color_hex(COL_TERRA_DEEP), lv_color_hex(COL_TERRA), lv_color_hex(COL_AMBER),
        lv_color_hex(COL_TERRA), lv_color_hex(COL_TERRA_DEEP)};
    const lv_color_t talk_cols[5] = {
        lv_color_hex(COL_GOLD), lv_color_hex(COL_AMBER), lv_color_hex(COL_PEACH),
        lv_color_hex(COL_AMBER), lv_color_hex(COL_GOLD)};

    lv_grad_conical_init(&ring_grad[0], lv_pct(50), lv_pct(50), 0, 360, LV_GRAD_EXTEND_PAD);
    lv_grad_init_stops(&ring_grad[0], idle_cols, NULL, fracs, 5);

    lv_grad_conical_init(&ring_grad[1], lv_pct(50), lv_pct(50), 0, 360, LV_GRAD_EXTEND_PAD);
    lv_grad_init_stops(&ring_grad[1], listen_cols, NULL, fracs, 5);

    lv_grad_conical_init(&ring_grad[2], lv_pct(50), lv_pct(50), 0, 360, LV_GRAD_EXTEND_PAD);
    lv_grad_init_stops(&ring_grad[2], talk_cols, NULL, fracs, 5);
}

/* 环后暖光：径向渐变，中心带色 → 边缘全透明（比整块半透明圆自然得多） */
static void ui_glow_apply(lv_color_t accent, lv_opa_t center_opa)
{
    const lv_color_t cols[2] = {accent, accent};
    const lv_opa_t opas[2] = {center_opa, LV_OPA_TRANSP};

    lv_grad_radial_init(&glow_grad, lv_pct(50), lv_pct(50), lv_pct(50), lv_pct(100), LV_GRAD_EXTEND_PAD);
    lv_grad_init_stops(&glow_grad, cols, opas, NULL, 2);
    lv_obj_set_style_bg_grad(glow, &glow_grad, 0);
}

/* ================= 状态切换 ================= */
static const char *ui_default_sub(xiaozhi_ui_state_t st)
{
    switch (st)
    {
    case XIAOZHI_UI_LISTEN:
        return "说完停顿一下就结束";
    case XIAOZHI_UI_TALK:
        return "小智 · 正在说话";
    case XIAOZHI_UI_SETUP:
        return "手机连上热点后\n用浏览器扫描二维码";
    default:
        return "说「你好小智」唤醒我";
    }
}

/* 环色即状态：待机陶土橙 / 聆听浓橙 / 回答琥珀金
 * 调用者必须已持有 LVGL 锁 */
static void ui_apply_state(xiaozhi_ui_state_t st)
{
    lv_color_t accent;
    lv_opa_t glow_center;
    const bool active = (st == XIAOZHI_UI_LISTEN || st == XIAOZHI_UI_TALK);

    switch (st)
    {
    case XIAOZHI_UI_LISTEN:
        accent = lv_color_hex(COL_TERRA_DEEP);
        glow_center = LV_OPA_COVER;
        break;
    case XIAOZHI_UI_TALK:
        accent = lv_color_hex(COL_GOLD);
        glow_center = LV_OPA_COVER;
        break;
    default:
        accent = lv_color_hex(COL_TERRA);
        glow_center = LV_OPA_80;
        break;
    }

    /* 光环（圆锥渐变）+ 静态暖光（径向渐变） */
    lv_obj_set_style_bg_grad(ring, &ring_grad[GRAD_IDX(st)], 0);
    ui_glow_apply(accent, glow_center);

    /* 状态点 */
    lv_obj_set_style_bg_color(status_dot, accent, 0);

    /* 涟漪与声波 */
    for (int i = 0; i < 2; i++)
    {
        lv_obj_set_style_border_color(ripple[i], accent, 0);
    }
    for (int i = 0; i < WAVE_BAR_COUNT; i++)
    {
        lv_obj_set_style_bg_color(wave_bar[i], accent, 0);
        lv_obj_set_style_bg_opa(wave_bar[i], active ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_set_height(wave_bar[i], active ? 4 : 5);
    }

    /* 配网时文案块下移，给二维码卡片让位 */
    lv_obj_set_y(text_cont, (st == XIAOZHI_UI_SETUP) ? TEXT_TOP_SETUP : TEXT_TOP);

    /* 副文案：没被显式指定过就跟随状态 */
    if (!sub_locked && sub_label != NULL)
    {
        lv_label_set_text(sub_label, ui_default_sub(st));
    }

    ui_state = st;
    ui_anim_stop_all();
    ui_anim_start(st);
}

/* 从状态提示文本推断界面状态（零业务改动的兜底方案）
 * 推断不出就保持当前状态 */
static xiaozhi_ui_state_t ui_infer_state(const char *tip)
{
    if (tip == NULL)
    {
        return ui_state;
    }
    if (strstr(tip, "聆听") != NULL || strstr(tip, "正在听") != NULL)
    {
        return XIAOZHI_UI_LISTEN;
    }
    if (strstr(tip, "回答") != NULL || strstr(tip, "说话") != NULL)
    {
        return XIAOZHI_UI_TALK;
    }
    if (strstr(tip, "配网") != NULL || strstr(tip, "扫码") != NULL)
    {
        return XIAOZHI_UI_SETUP;
    }
    if (strstr(tip, "已连接") != NULL)
    {
        return XIAOZHI_UI_IDLE;
    }
    return ui_state;
}

/* 隐藏 / 显示中间那组控件（显示二维码时用），调用者必须已持有 LVGL 锁 */
static void ui_show_main_panels(bool visible)
{
    lv_obj_t *objs[] = {glow, ring, emoji_bg, emoji_label, ripple[0], ripple[1]};
    for (size_t i = 0; i < sizeof(objs) / sizeof(objs[0]); i++)
    {
        if (objs[i] == NULL)
        {
            continue;
        }
        lv_obj_set_hidden(objs[i], !visible);
    }
    for (int i = 0; i < WAVE_BAR_COUNT; i++)
    {
        if (wave_bar[i] == NULL)
        {
            continue;
        }
        lv_obj_set_hidden(wave_bar[i], !visible);
    }
}

/* 构建主界面：暖米渐变底 + 状态胶囊 + 光环/涟漪/表情 + 主副文案 + 声波 + 底部提示
 * 只在初始化时调用一次，调用者必须已持有 LVGL 锁 */
static void ui_build_main_screen(void)
{
    lv_obj_t *screen = lv_screen_active();

    /* 0. 先把三套圆锥渐变准备好 */
    ui_grad_init();

    /* 1. 背景：暖米竖向渐变 */
    lv_obj_set_style_bg_color(screen, lv_color_hex(COL_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(screen, lv_color_hex(COL_BG_BOTTOM), 0);
    lv_obj_set_style_bg_grad_dir(screen, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    /* 2. 顶部状态胶囊：白底圆角 + 状态点 + 文字（宽度随文字自适应） */
    status_pill = lv_obj_create(screen);
    lv_obj_remove_style_all(status_pill);
    lv_obj_set_style_bg_color(status_pill, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(status_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(status_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_color(status_pill, lv_color_hex(COL_SHADOW), 0);
    lv_obj_set_style_shadow_width(status_pill, 8, 0);
    lv_obj_set_style_shadow_opa(status_pill, LV_OPA_20, 0);
    lv_obj_set_style_shadow_offset_y(status_pill, 2, 0);
    lv_obj_set_style_pad_left(status_pill, 11, 0);
    lv_obj_set_style_pad_right(status_pill, 11, 0);
    lv_obj_set_style_pad_top(status_pill, 4, 0);
    lv_obj_set_style_pad_bottom(status_pill, 4, 0);
    lv_obj_set_style_pad_column(status_pill, 6, 0);
    lv_obj_set_flex_flow(status_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_pill, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_size(status_pill, LV_SIZE_CONTENT, 22);
    lv_obj_align(status_pill, LV_ALIGN_TOP_LEFT, 12, 12);

    status_dot = lv_obj_create(status_pill);
    lv_obj_remove_style_all(status_dot);
    lv_obj_set_size(status_dot, 7, 7);
    lv_obj_set_style_radius(status_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(status_dot, lv_color_hex(COL_TERRA), 0);
    lv_obj_set_style_bg_opa(status_dot, LV_OPA_COVER, 0);

    status_label = lv_label_create(status_pill);
    lv_label_set_text(status_label, "未连接 WiFi");
    lv_obj_set_style_text_font(status_label, &font_puhui_14_1, 0);
    lv_obj_set_style_text_color(status_label, lv_color_hex(COL_PILL_TEXT), 0);

    /* 3. 涟漪（先建，层级在光环下面） */
    for (int i = 0; i < 2; i++)
    {
        ripple[i] = lv_obj_create(screen);
        lv_obj_remove_style_all(ripple[i]);
        lv_obj_set_size(ripple[i], RING_SIZE, RING_SIZE);
        lv_obj_set_style_radius(ripple[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(ripple[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(ripple[i], 1, 0);
        lv_obj_set_style_border_color(ripple[i], lv_color_hex(COL_TERRA), 0);
        lv_obj_set_style_border_opa(ripple[i], LV_OPA_40, 0);
        lv_obj_align(ripple[i], LV_ALIGN_CENTER, 0, RING_OFFSET_Y);
    }

    /* 4. 环后的静态暖光（不参与旋转，避免阴影跟着转）
     *    径向渐变：中心带色 → 边缘透明，透明度由渐变色标承担 */
    glow = lv_obj_create(screen);
    lv_obj_remove_style_all(glow);
    lv_obj_set_size(glow, GLOW_SIZE, GLOW_SIZE);
    lv_obj_set_style_radius(glow, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(glow, LV_OPA_COVER, 0);
    lv_obj_align(glow, LV_ALIGN_CENTER, 0, RING_OFFSET_Y);

    /* 5. 光环本体：真正的圆锥渐变（需要 CONFIG_LV_USE_DRAW_SW_COMPLEX_GRADIENTS=y
     *    与 CONFIG_LV_GRADIENT_MAX_STOPS>=5），再靠旋转对象让颜色沿环流动 */
    ring = lv_obj_create(screen);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, RING_SIZE, RING_SIZE);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ring, LV_OPA_COVER, 0);
    lv_obj_set_style_transform_pivot_x(ring, LV_PCT(50), 0);
    lv_obj_set_style_transform_pivot_y(ring, LV_PCT(50), 0);
    lv_obj_align(ring, LV_ALIGN_CENTER, 0, RING_OFFSET_Y);

    /* 6. 环内底盘 + emoji */
    emoji_bg = lv_obj_create(screen);
    lv_obj_remove_style_all(emoji_bg);
    lv_obj_set_size(emoji_bg, RING_DISC_SIZE, RING_DISC_SIZE);
    lv_obj_set_style_radius(emoji_bg, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(emoji_bg, lv_color_hex(COL_DISC_TOP), 0);
    lv_obj_set_style_bg_grad_color(emoji_bg, lv_color_hex(COL_DISC_BOTTOM), 0);
    lv_obj_set_style_bg_grad_dir(emoji_bg, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(emoji_bg, LV_OPA_COVER, 0);
    lv_obj_align(emoji_bg, LV_ALIGN_CENTER, 0, RING_OFFSET_Y);

    emoji_label = lv_label_create(screen);
    lv_label_set_text(emoji_label, "😶");
    lv_obj_set_style_text_font(emoji_label, font_emoji_64_init(), 0);
    lv_obj_align_to(emoji_label, emoji_bg, LV_ALIGN_CENTER, 0, 0);

    /* 7. 文案块：主 + 副纵向流式排布，主文案换行会把副文案往下推，不会互相压住 */
    text_cont = lv_obj_create(screen);
    lv_obj_remove_style_all(text_cont);
    lv_obj_set_width(text_cont, TEXT_WIDTH);
    lv_obj_set_height(text_cont, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(text_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(text_cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(text_cont, 8, 0);
    lv_obj_set_pos(text_cont, TEXT_X, TEXT_TOP);

    text_label = lv_label_create(text_cont);
    lv_label_set_text(text_label, "初始化 WiFi");
    lv_label_set_long_mode(text_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(text_label, lv_pct(100));
    lv_obj_set_style_text_align(text_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(text_label, &font_puhui_14_1, 0);
    lv_obj_set_style_text_color(text_label, lv_color_hex(COL_INK), 0);

    sub_label = lv_label_create(text_cont);
    lv_label_set_text(sub_label, ui_default_sub(XIAOZHI_UI_IDLE));
    lv_label_set_long_mode(sub_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(sub_label, lv_pct(100));
    lv_obj_set_style_text_align(sub_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(sub_label, &font_puhui_14_1, 0);
    lv_obj_set_style_text_color(sub_label, lv_color_hex(COL_SUB), 0);

    /* 8. 声波条：12 根，靠 align 居中，改高度时自动保持垂直居中 */
    for (int i = 0; i < WAVE_BAR_COUNT; i++)
    {
        wave_bar[i] = lv_obj_create(screen);
        lv_obj_remove_style_all(wave_bar[i]);
        lv_obj_set_size(wave_bar[i], WAVE_BAR_W, 5);
        lv_obj_set_style_radius(wave_bar[i], 2, 0);
        lv_obj_set_style_bg_color(wave_bar[i], lv_color_hex(COL_TERRA), 0);
        lv_obj_set_style_bg_opa(wave_bar[i], LV_OPA_40, 0);
        lv_obj_align(wave_bar[i], LV_ALIGN_CENTER,
                     i * WAVE_BAR_GAP - (WAVE_BAR_COUNT - 1) * WAVE_BAR_GAP / 2, WAVE_OFFSET_Y);
    }

    /* 9. 底部操作提示 */
    hint_label = lv_label_create(screen);
    lv_label_set_text(hint_label, "长按背键可重新配网");
    lv_obj_set_width(hint_label, LCD_H_RES);
    lv_obj_set_style_text_align(hint_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(hint_label, &font_puhui_14_1, 0);
    lv_obj_set_style_text_color(hint_label, lv_color_hex(COL_HINT), 0);
    lv_obj_align(hint_label, LV_ALIGN_BOTTOM_MID, 0, -HINT_BOTTOM);

    /* 10. 应用初始状态（会顺带启动动画） */
    ui_apply_state(XIAOZHI_UI_IDLE);
}

esp_err_t xiaozhi_lvgl_init(void)
{
    /* 1. 先把 LCD 驱动（SPI + ST7789）初始化好，panel_handle / io_handle 变为有效 */
    boorbell_lcd_tjpgd_init();

    /* 2. 初始化 LVGL 移植层（建 LVGL 任务、tick 定时器等） */
    const lvgl_port_cfg_t lvgl_cfg = {
        .task_priority = 4,       /* LVGL task priority */
        .task_stack = 6144,       /* LVGL task stack size */
        .task_affinity = -1,      /* LVGL task pinned to core (-1 is no affinity) */
        .task_max_sleep_ms = 500, /* Maximum sleep in LVGL task */
        .timer_period_ms = 5      /* LVGL timer tick period in ms */
    };
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "LVGL port initialization failed");

    /* 3. 把这块面板注册给 LVGL
     *    注意：SPI 屏用 lvgl_port_add_disp()；
     *    lvgl_port_add_disp_rgb() 是给 RGB 接口屏（esp_lcd_rgb_panel）专用的，用错会在开机时断言失败 */
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = io_handle,
        .panel_handle = panel_handle,
        .buffer_size = LCD_H_RES * LCD_DRAW_BUFF_HEIGHT, /* 单位：像素 */
        .double_buffer = true,
        .hres = LCD_H_RES, /* 240：面板 swap_xy 之后的宽度 */
        .vres = LCD_V_RES, /* 320 */
        .monochrome = false,
        /* 重要：esp_lvgl_port 在 add_disp 时会用这里的值重新设置面板方向
         * （esp_lvgl_port_disp.c:779-782 会调用 esp_lcd_panel_swap_xy/mirror），
         * 所以这里必须和 xiaozhi_lcd_tjpgd.c 里 init 的设置一致，否则会被覆盖 */
        .rotation = {
            .swap_xy = false, /* 与 lcd init 的 swap_xy(false) 一致 → 240x320 竖屏 */
            .mirror_x = true, /* 与 lcd init 的 mirror(true, false) 一致 */
            .mirror_y = true,
        },
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {
            .buff_dma = true, /* 缓冲区放到 DMA 可访问的内存，刷屏更快 */
            .buff_spiram = false,
            .swap_bytes = true, /* ST7789 走 SPI，RGB565 要交换高低字节，否则颜色错乱 */
            .full_refresh = false,
            .direct_mode = false, /* 这两个都要求整屏缓冲，我们用局部缓冲，必须为 false */
        }};
    lvgl_disp = lvgl_port_add_disp(&disp_cfg);
    ESP_RETURN_ON_FALSE(lvgl_disp != NULL, ESP_FAIL, TAG, "Failed to add LVGL display");

    ESP_LOGI(TAG, "LCD + LVGL init done (%dx%d)", LCD_H_RES, LCD_V_RES);

    /* 4. 建界面（必须持锁，LVGL 任务同时在跑） */
    lvgl_port_lock(0);
    ui_build_main_screen();
    lvgl_port_unlock();
    return ESP_OK;
}

/* 显示不同的字符串（主文案） */
void xiaozhi_display_show_string(const char *text, uint32_t time)
{
    lvgl_port_lock(0);
    if (text_label != NULL && text != NULL)
    {
        lv_label_set_text(text_label, text);
    }
    lvgl_port_unlock();
    if ((time > 0) & (time != 0xffffffff))
    {
        vTaskDelay(time / portTICK_PERIOD_MS);
    }
}

/* 显示不同的表情包 */
void xiaozhi_display_show_emoji(const char *text)
{
    if (text == NULL)
    {
        return;
    }
    /* 会在 WebSocket 任务里被调用，必须加 LVGL 锁（原实现没有，属于并发隐患） */
    lvgl_port_lock(0);
    if (emoji_label != NULL)
    {
        for (int i = 0; i < 21; i++)
        { // 遍历所有的表情包的名字
            if (strcmp(text, emoji_array[i].name) == 0)
            {
                lv_label_set_text(emoji_label, emoji_array[i].eomji);
                break;
            }
        }
    }
    lvgl_port_unlock();
}

/* 显示不同的提示（顶部状态胶囊）
 * 未经 set_state 锁定时，会顺带按文本推断界面状态（聆听/回答/配网/待机） */
void xiaozhi_display_show_tip(const char *text)
{
    lvgl_port_lock(0);
    if (status_label != NULL && text != NULL)
    {
        lv_label_set_text(status_label, text);
    }
    if (!state_locked)
    {
        ui_apply_state(ui_infer_state(text));
    }
    lvgl_port_unlock();
}

/* 显式切换界面状态（可选接口，业务代码不调用也能工作）
 * 调用一次后即锁定状态，不再从 show_tip 的文本推断 */
void xiaozhi_display_set_state(xiaozhi_ui_state_t state)
{
    lvgl_port_lock(0);
    state_locked = true;
    ui_apply_state(state);
    lvgl_port_unlock();
}

/* 显式设置副文案（可选接口）
 * 传 NULL 表示交还给状态默认文案 */
void xiaozhi_display_show_sub(const char *text)
{
    lvgl_port_lock(0);
    if (sub_label != NULL)
    {
        if (text != NULL)
        {
            sub_locked = true;
            lv_label_set_text(sub_label, text);
        }
        else
        {
            sub_locked = false;
            lv_label_set_text(sub_label, ui_default_sub(ui_state));
        }
    }
    lvgl_port_unlock();
}

/* 使用 LVGL 在屏幕上显示 WIFI 配网二维码 */
void xiaozhi_display_wifi_qrcode(const char *data, uint32_t data_len)
{
    lvgl_port_lock(0);

    /* 二维码占满屏幕中间时，把光环/表情/声波都藏起来，画面更干净 */
    if (status_label != NULL)
    {
        lv_label_set_text(status_label, "配网模式");
    }
    if (text_label != NULL)
    {
        lv_label_set_text(text_label, "扫码连接 WiFi");
    }
    ui_apply_state(XIAOZHI_UI_SETUP);
    ui_show_main_panels(false);

    /* 如果之前已经画过二维码，先删掉，避免重复创建叠在一起 */
    if (qr != NULL)
    {
        lv_obj_delete(qr);
        qr = NULL;
    }
    if (qr_card != NULL)
    {
        lv_obj_delete(qr_card);
        qr_card = NULL;
    }

    /* 白底圆角卡片 + 柔和阴影，和整体风格统一 */
    qr_card = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(qr_card);
    lv_obj_set_size(qr_card, QR_CARD_SIZE, QR_CARD_SIZE);
    lv_obj_set_style_bg_color(qr_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(qr_card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(qr_card, 18, 0);
    lv_obj_set_style_shadow_color(qr_card, lv_color_hex(COL_SHADOW), 0);
    lv_obj_set_style_shadow_width(qr_card, 16, 0);
    lv_obj_set_style_shadow_opa(qr_card, LV_OPA_20, 0);
    lv_obj_set_style_shadow_offset_y(qr_card, 6, 0);
    lv_obj_align(qr_card, LV_ALIGN_TOP_MID, 0, QR_CARD_TOP);

    qr = lv_qrcode_create(qr_card);
    lv_qrcode_set_size(qr, QR_SIZE);
    lv_qrcode_set_dark_color(qr, lv_color_hex(COL_INK));
    lv_qrcode_set_light_color(qr, lv_color_hex(0xFFFFFF));

    /* 用传进来的参数，不要写死字符串 */
    lv_result_t res = lv_qrcode_update(qr, data, data_len);
    if (res != LV_RESULT_OK)
    {
        ESP_LOGE(TAG, "QR encode failed (len=%u)", (unsigned)data_len);
    }
    lv_obj_center(qr);

    lvgl_port_unlock();
}

/* 配网成功后清除二维码，恢复主界面 */
void xiaozhi_display_wifi_qrcode_clear(void)
{
    /* 清除前先判断二维码是否生成 */
    if (qr == NULL)
    {
        return;
    }
    lvgl_port_lock(0);
    lv_obj_delete(qr);
    qr = NULL;
    if (qr_card != NULL)
    {
        lv_obj_delete(qr_card);
        qr_card = NULL;
    }
    if (status_label != NULL)
    {
        lv_label_set_text(status_label, "未连接 WiFi");
    }
    ui_apply_state(XIAOZHI_UI_IDLE);
    ui_show_main_panels(true);
    lvgl_port_unlock();
}
