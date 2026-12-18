#include "ui.h"
#include "creature.h"
#include <lvgl.h>
#include <time.h>
#include "logo.h"
#include "icons.h"
#include "hal/board_caps.h"

// Custom fonts (scaled for 314 PPI, ~1.9x from original 165 PPI)
LV_FONT_DECLARE(font_tiempos_56);
LV_FONT_DECLARE(font_tiempos_34);
LV_FONT_DECLARE(font_styrene_48);
LV_FONT_DECLARE(font_styrene_28);
LV_FONT_DECLARE(font_styrene_24);
LV_FONT_DECLARE(font_styrene_20);
LV_FONT_DECLARE(font_styrene_16);
LV_FONT_DECLARE(font_styrene_14);
LV_FONT_DECLARE(font_styrene_12);
LV_FONT_DECLARE(font_mono_32);
LV_FONT_DECLARE(font_mono_18);

// Layout values computed from the active board's geometry. Populated once
// in ui_init() and treated as const for the rest of the program. Adding a
// new display size means extending compute_layout() with another
// breakpoint — never editing the screen-builder functions below.
struct Layout {
    int16_t scr_w, scr_h;
    int16_t margin;
    int16_t title_y;
    int16_t content_y;
    int16_t content_w;

    // Usage screen
    int16_t usage_panel_h;
    int16_t usage_panel_gap;
    int16_t usage_bar_y;
    int16_t usage_reset_y;
    int16_t bar_h;

    // Combined Current/Weekly panel + center pomodoro timer (square "large"
    // boards only — AMOLED-2.16, AMOLED-2.16-C6, and the S3-Touch-LCD-4's top
    // half; see compute_layout and make_combined_usage_panel). When false the
    // two-separate-panels layout above (usage_panel_h et al.) is used instead.
    bool    combined_layout;
    int16_t combined_panel_h;
    int16_t panel_pad_x, panel_pad_y;
    int16_t pill_pad_x, pill_pad_y;
    const lv_font_t* title_font;     // screen title / clock
    const lv_font_t* pct_font;       // big percentage number
    const lv_font_t* ent_pct_font;   // enterprise spending number
    const lv_font_t* pill_font;      // "Current" / "Weekly" pill
    const lv_font_t* reset_font;     // "Resets in ..." line
    const lv_font_t* pace_font;      // enterprise "Under/On/Over pace" line
    const lv_font_t* anim_font;      // animated status line
    int16_t anim_y;                  // status line offset from bottom
    bool    small_icons;             // 40px logo + 24px battery (vs 80/48) on small screens
    bool    minimal_header;          // no title/clock, no logo, no battery meter — the
                                     // whole header band goes to the usage panels instead

    // Media/volume control bar (BoardCaps.has_media_controls — P4 only, see
    // openspec/changes/add-media-volume-controls). Bottom-anchored off scr_h
    // rather than tied to content_y/usage_panel_h, since the only board that
    // sets the flag shares its breakpoint with boards tuned for a much
    // shorter panel (480 vs. 1280) — anchoring off the bottom edge keeps the
    // bar looking bottom-of-screen regardless of how much dead space sits
    // above it on a given board.
    int16_t control_bar_y;           // band top edge
    int16_t control_bar_h;           // band height (both rows)
    int16_t control_btn_h;           // per-button height, shared by both rows
    int16_t control_btn_gap;         // gutter between neighbouring buttons
    // Center rotator — a panel between the usage panels and whatever is
    // anchored to the bottom, cycling through the clock, the software quote of
    // the day and any market quotes the daemon sends. Zero height = this board
    // has no room for one.
    int16_t ticker_y, ticker_h;
    const lv_font_t* ticker_value_font;   // the big line (time / price)
    const lv_font_t* ticker_label_font;   // caption above it (weekday / symbol)
    const lv_font_t* ticker_sub_font;     // line below it (date / percent change)
    const lv_font_t* ticker_zone_font;    // clock card's small-print ET/UTC line
    const lv_font_t* ticker_qod_font;        // quote-of-the-day body (wrapped)
    const lv_font_t* ticker_qod_font_small;  // ...one step down, for longer text
    const lv_font_t* ticker_qod_font_tiny;   // ...and the smallest step
    const lv_font_t* ticker_qod_author_font;

    int16_t idle_offset_y;           // idle-creature CENTER align y-offset (default -20)
    int16_t title_nudge;             // title x-shift balancing the corner logo
    int16_t logo_y;                  // logo top edge
    int16_t batt_y;                  // battery icon top edge
    int16_t batt_w;                  // battery icon width, for position math

    // Pairing hint / idle screen
    int16_t pair_y1, pair_y2, pair_y3;
    int16_t idle_px;                 // sleeping-creature size on the idle screen

    // Bluetooth screen
    int16_t bt_info_panel_h;
    const lv_font_t* bt_title_font;
    const lv_font_t* bt_status_font;
    const lv_font_t* bt_device_font;
    const lv_font_t* bt_credit_1_font;
    const lv_font_t* bt_credit_2_font;

    // Round-display usage gauges (semicircle arcs instead of rectangular bars)
    bool     is_round;
    int16_t  round_cx, round_cy;   // arc center — screen center
    int16_t  round_r_out;          // arc outer radius
    int16_t  round_r_in;           // arc inner radius (round_r_out - round_arc_w) — divider length
    int16_t  round_arc_w;          // arc track thickness
    const lv_font_t* round_title_font;
    const lv_font_t* round_pct_font;
    const lv_font_t* round_pill_font;
    const lv_font_t* round_sub_font;
};
static Layout L = {};

// Pick layout values from the active board's pixel dimensions. The two
// existing boards happen to land on the two breakpoints below; new ports
// inherit the closer one — visually OK, may need a polish pass for
// pixel-perfect alignment but never blocks the port from booting.
static void compute_layout(const BoardCaps& c) {
    L.scr_w = c.width;
    L.scr_h = c.height;
    L.margin = 20;
    L.title_y = 30;
    L.is_round = c.is_round;
    L.idle_offset_y = -20;  // default; overridden where a control bar eats the space below it

    if (c.is_round) {
        // Round panel — usage is two semicircle gauges (top = current, bottom =
        // weekly) sharing one ring, not rectangular bar panels. Geometry below
        // is tuned for 360x360 (Waveshare LCD-1.85B); new round ports may need
        // a fresh pass but inherit sane defaults via the same formulas.
        int16_t half = (L.scr_w < L.scr_h ? L.scr_w : L.scr_h) / 2;
        L.round_cx = L.scr_w / 2;
        L.round_cy = L.scr_h / 2;
        // Battery meter is hidden for now (see ui_init), so the ring doesn't need
        // to leave header room for it — runs almost edge-to-edge (3px margin,
        // just enough to keep the outer stroke from anti-aliasing off-panel).
        L.round_r_out = half - 3;
        L.round_arc_w = 80;          // 100% wider — was 40
        L.round_r_in  = L.round_r_out - L.round_arc_w;
        L.round_title_font  = &font_styrene_24;
        L.round_pct_font    = &font_styrene_28;   // smaller now the ring dominates — was 48
        L.round_pill_font   = &font_styrene_16;
        L.round_sub_font    = &font_styrene_14;

        // Fields below aren't used by the round usage builder but the shared
        // pairing-hint screen (build_pair_group) still reads the bt_* fonts.
        L.content_y = 0;
        L.bt_title_font    = &font_tiempos_34;
        L.bt_status_font   = &font_styrene_28;
        L.bt_device_font   = &font_styrene_20;
        L.bt_credit_1_font = &font_styrene_16;
        L.bt_credit_2_font = &font_styrene_14;
        L.content_w = L.scr_w - 2 * L.margin;
        return;
    }

    if (c.height >= 460) {
        // Large layout — tuned for 480x480 (AMOLED-2.16).
        L.content_y = 100;
        L.usage_panel_h = 150;
        L.usage_panel_gap = 16;
        L.usage_bar_y = 56;
        L.usage_reset_y = 94;
        // Without this the bar is created at zero height and is simply invisible —
        // only the "small" branch below used to set it, so every board on the large
        // and compact layouts silently had no progress bar at all. 22px sits inside
        // the 38px gap between usage_bar_y and usage_reset_y.
        L.bar_h = 22;
        L.bt_info_panel_h = 160;
        L.bt_title_font    = &font_tiempos_56;
        L.bt_status_font   = &font_styrene_48;
        L.bt_device_font   = &font_styrene_28;
        L.bt_credit_1_font = &font_styrene_24;
        L.bt_credit_2_font = &font_styrene_20;
        // make_usage_panel()'s placeholder "---%"/"---" labels read these
        // directly — left unset here (and in "compact" below) until now, so
        // they were always null on every existing board. Rendering a style
        // with a null font pointer happened to be harmless on the Xtensa
        // boards that have shipped so far, but hangs LVGL's renderer outright
        // on ESP32-P4 (waveshare_p4_touch_lcd_5) — found while bringing that
        // board up. ui_update() immediately overwrites pct_font with
        // font_tiempos_56/font_styrene_48 once real data arrives (see the
        // enterprise branch below), so font_styrene_48 here just means the
        // brief pre-first-update placeholder matches the common (non-
        // enterprise) case instead of flashing a different font.
        L.pct_font   = &font_styrene_48;
        L.reset_font = &font_styrene_20;
        // Same class of bug as the null pct_font/reset_font above: idle_px was
        // never set on this breakpoint (or "compact" below), so creature_create()
        // received px=0, floored its cell size to the 1px minimum, and rendered
        // the sleeping-creature idle screen as a 20x20px dot instead of a real
        // creature. Harmless-looking on every board that's shipped so far only
        // because the connected-but-no-data "idle" state is normally transient —
        // found here because the P4 sat in it long enough (mid BLE-reconnect
        // debugging) to actually look at it.
        L.idle_px = 160;
        if (c.has_media_controls && c.height < 700) {
            // Compact "usage on top half, media on bottom half" — square
            // boards with media controls but none of the P4's extra vertical
            // room (that board is 1280 tall; this breakpoint's other numbers
            // above are tuned for 480). Every constant here is a fresh,
            // smaller pass rather than a scaled reuse of the 150px panels
            // above.
            //
            // The header (title/clock, corner logo, battery meter) is dropped
            // entirely rather than shrunk — on a screen this short there's no
            // header treatment that doesn't eat into the panels, and the
            // panels are the entire point of the top half. lbl_title/logo_img/
            // battery_img still get created (see init_usage_screen()/ui_init())
            // so code that writes through them stays valid; minimal_header
            // just hides them, same pattern as the round layout hiding its
            // own unused header elements.
            L.minimal_header = true;
            L.content_y = 16;
            L.usage_panel_h = 106;
            L.usage_panel_gap = 12;
            // Percentage number sits at the panel's own (0,0) — see
            // make_usage_panel() — so usage_bar_y/reset_y both have to clear
            // its full glyph height before the bar/reset text starts. The
            // previous pass here (bar at y=28 under a 28pt number) put the
            // bar right through the numeral's descender; this leaves a clear
            // ~64px band above the bar for a much bigger 48pt number instead.
            L.usage_bar_y = 64;
            L.usage_reset_y = 84;
            L.bar_h = 14;
            L.pct_font   = &font_styrene_48;
            L.reset_font = &font_styrene_16;

            // Two rows of big edge-to-edge rectangles (see build_control_bar):
            // row 0 — volume: Vol- / Mute / Vol+, a third of the width each
            // row 1 — transport: Play-Pause / Next, half the width each
            // Sized smaller than the P4's formula (scr_w/2/2) so the bar plus
            // its status-line reserve fits the bottom half of a short screen
            // instead of spilling into the usage panels above it.
            L.control_btn_gap = 6;
            L.control_btn_h   = 100;
            L.control_bar_h   = 2 * L.control_btn_h;
            // 40px reserve below the bar for the bottom-anchored status line
            // (font_mono_32, aligned -15 from the screen's bottom edge) — see
            // the P4's 70px reserve above; this one's just sized for a
            // shorter screen instead of a proportionally huge one.
            L.control_bar_y = L.scr_h - L.control_bar_h - 40;
            // The default -20 centers the idle creature across the whole
            // idle_group span (content_y..scr_h), which on this breakpoint
            // reaches down through the control bar — on the P4 that space is
            // almost entirely empty above the bar so it's a non-issue, but
            // here the bar eats most of it, so the creature has to be
            // centered in just the band above the bar instead.
            L.idle_offset_y = (L.control_bar_y - L.content_y) / 2 - (L.scr_h - L.content_y) / 2;
            // Top half becomes the combined panel + pomodoro instead of two
            // stacked 106px panels — the media bar below is untouched.
            L.combined_layout = true;
            L.combined_panel_h = 210;
        } else if (c.has_media_controls) {
            // Two rows of big edge-to-edge rectangles, sized as fractions of the
            // screen width rather than absolute pixels so the proportions hold on
            // any board that sets the flag:
            //   row 0 — volume: Vol- / Mute / Vol+, a third of the width each
            //   row 1 — transport: Play-Pause / Next, half the width each
            // Height comes from the *bottom* row (half its own button width) and
            // both rows share it, so every button is the same height and the
            // shorter volume buttons don't end up stubby. At 720 wide that's
            // 360x180 transport buttons and 240x180 volume buttons.
            L.control_btn_gap = 6;
            L.control_btn_h   = (L.scr_w / 2) / 2;
            L.control_bar_h   = 2 * L.control_btn_h;
            // Bottom-anchored off scr_h rather than tied to the panel offsets: this
            // breakpoint's absolute panel constants were tuned for a 480-tall screen
            // and this board is 1280 tall, so anchoring off the top would strand the
            // bar mid-screen with hundreds of pixels of dead space below it. Leaves
            // room for the independently bottom-anchored status line.
            L.control_bar_y = L.scr_h - L.control_bar_h - 70;
        } else {
            // Plain square board, no media controls (AMOLED-2.16 / -2.16-C6):
            // Current/Weekly combine into one panel with a center pomodoro
            // timer instead of two separate 150px panels — see
            // make_combined_usage_panel().
            L.combined_layout = true;
            L.combined_panel_h = 200;
        }
    } else if (c.height >= 300) {
        // Compact layout — tuned for 368x448 (AMOLED-1.8).
        L.content_y = 85;
        L.usage_panel_h = 130;
        L.usage_panel_gap = 12;
        L.usage_bar_y = 48;
        L.usage_reset_y = 78;
        L.bar_h = 18;   // see the large branch — this was also unset (invisible bar)
        L.bt_info_panel_h = 140;
        L.bt_title_font    = &font_tiempos_34;
        L.bt_status_font   = &font_styrene_28;
        L.bt_device_font   = &font_styrene_20;
        L.bt_credit_1_font = &font_styrene_16;
        L.bt_credit_2_font = &font_styrene_14;
        // Same null-font-pointer fix as "large" above — see the comment there.
        L.pct_font   = &font_styrene_48;
        L.reset_font = &font_styrene_16;
        // Same idle_px fix as "large" above — see that comment.
        L.idle_px = 140;
    } else {
        // Small layout — tuned for 240x240 (LCD-1.54 and similar square TFTs).
        // Everything shrinks: fonts two steps down, panels ~half height, and
        // the corner logo/battery switch to the 40px/24px small assets.
        L.margin = 8;
        L.title_y = 4;
        L.content_y = 44;
        L.usage_panel_h = 74;
        L.usage_panel_gap = 6;
        L.usage_bar_y = 30;
        L.usage_reset_y = 46;
        L.bar_h = 12;
        L.panel_pad_x = 10;
        L.panel_pad_y = 6;
        L.pill_pad_x = 8;
        L.pill_pad_y = 2;
        L.title_font   = &font_tiempos_34;
        L.pct_font     = &font_styrene_24;
        L.ent_pct_font = &font_tiempos_34;
        L.pill_font    = &font_styrene_14;
        L.reset_font   = &font_styrene_14;
        L.pace_font    = &font_styrene_12;
        L.anim_font    = &font_mono_18;
        // Center the status line in the strip below the weekly panel; flush
        // against the bottom edge it reads as unevenly spaced.
        L.anim_y = -10;
        L.small_icons = true;
        L.title_nudge = 8;
        L.logo_y = 2;
        L.batt_y = 10;
        L.batt_w = ICON_BATTERY_SMALL_W;
        L.pair_y1 = 12;
        L.pair_y2 = 56;
        L.pair_y3 = 80;
        L.idle_px = 96;
        L.bt_info_panel_h = 90;
        L.bt_title_font    = &font_tiempos_34;
        L.bt_status_font   = &font_styrene_20;
        L.bt_device_font   = &font_styrene_14;
        L.bt_credit_1_font = &font_styrene_12;
        L.bt_credit_2_font = &font_styrene_12;
    }

    L.content_w = L.scr_w - 2 * L.margin;

    // Center rotator, sized into whatever vertical slack is left between the
    // bottom of the weekly panel and the next thing anchored to the bottom edge
    // (the media bar if the board has one, otherwise the status line). Enabled
    // geometrically rather than by a BoardCaps flag: unlike the media bar this
    // is purely decorative, and "is there a big empty band here" is exactly the
    // question being asked. Today only the 1280-tall P4 clears the bar — every
    // other board's gap is a few dozen pixels, so they're untouched.
    const int16_t panels_end = L.combined_layout
        ? (int16_t)(L.content_y + L.combined_panel_h)
        : (int16_t)(L.content_y + 2 * L.usage_panel_h + L.usage_panel_gap);
    const int16_t bottom_limit = (L.control_bar_h > 0) ? L.control_bar_y
                                                       : (int16_t)(L.scr_h - 70);
    const int16_t avail = bottom_limit - panels_end;
    if (avail >= 240) {
        // Capped rather than stretched to fill: three lines of text in a
        // 400px-tall box reads as floating in a void, not as a filled panel.
        L.ticker_h = (avail - 60 > 260) ? 260 : (int16_t)(avail - 60);
        L.ticker_y = panels_end + (avail - L.ticker_h) / 2;
        const bool big = (L.scr_h >= 460);
        L.ticker_value_font = big ? &font_tiempos_56 : &font_tiempos_34;
        L.ticker_label_font = big ? &font_styrene_28 : &font_styrene_20;
        L.ticker_sub_font   = big ? &font_styrene_28 : &font_styrene_20;
        L.ticker_zone_font  = big ? &font_styrene_24 : &font_styrene_16;
        // The quote body picks its size from the text length at render time
        // (pick_qod_font) so a long quote shrinks to fit instead of being cut;
        // these are the largest/smallest ends of that range. Tiempos (the serif)
        // is reserved for the big numerals.
        L.ticker_qod_font        = big ? &font_styrene_28 : &font_styrene_16;
        L.ticker_qod_font_small  = big ? &font_styrene_20 : &font_styrene_14;
        L.ticker_qod_font_tiny   = big ? &font_styrene_16 : &font_styrene_12;
        L.ticker_qod_author_font = big ? &font_styrene_20 : &font_styrene_14;
    }
}

// Anthropic brand palette — design tokens live in theme.h
#include "theme.h"
#define COL_BG        THEME_BG
#define COL_PANEL     THEME_PANEL
#define COL_TEXT      THEME_TEXT
#define COL_DIM       THEME_DIM
#define COL_ACCENT    THEME_ACCENT
#define COL_GREEN     THEME_GREEN
#define COL_TEAL      THEME_TEAL
#define COL_AMBER     THEME_AMBER
#define COL_RED       THEME_RED
#define COL_BAR_BG    THEME_BAR_BG

// ---- Usage screen widgets (the only view) ----
static lv_obj_t* usage_container;
static lv_obj_t* lbl_title;
// Clock fed by the daemon: base epoch (local wall-clock seconds) + the lv_tick at
// which it landed, so the title ticks forward locally between 60s payloads.
static long     clock_base_epoch = 0;
static uint32_t clock_base_ms = 0;
static int      clock_fmt = 24;   // 12 or 24, set from the daemon payload
// Minutes to add to the local clock for US Eastern / UTC (see data.h). Both 0
// (no daemon support, or the host is already in that zone) hides that line.
static int      clock_et_off_min = 0;
static int      clock_utc_off_min = 0;
static int      clock_last_min = -1;   // last rendered minute; avoids redrawing the title every tick
static lv_obj_t* usage_group;   // the two usage panels — shown when connected
static lv_obj_t* pair_group;    // pairing hint — shown when disconnected
static lv_obj_t* bar_session;
static lv_obj_t* lbl_session_pct;
static lv_obj_t* lbl_session_label;
static lv_obj_t* lbl_session_reset;
static lv_obj_t* bar_weekly;
static lv_obj_t* lbl_weekly_pct;
static lv_obj_t* lbl_weekly_label;
static lv_obj_t* lbl_weekly_reset;
static lv_obj_t* panel_session = nullptr;
static lv_obj_t* panel_weekly = nullptr;
// Enterprise-only widgets inside panel_session
static lv_obj_t* lbl_session_pct_sym = nullptr;  // "%" in smaller font
static lv_obj_t* lbl_spending_desc = nullptr;     // "of your monthly budget"
static lv_obj_t* lbl_spending_status = nullptr;   // "Under pace" / "On pace" / "Over pace"
static lv_obj_t* lbl_anim;      // status line: connection state + whimsical idle

// ---- Center rotator (clock + market quotes), boards with vertical slack ----
static lv_obj_t* ticker_panel = nullptr;   // 0 height in Layout ⇒ never built
static lv_obj_t* ticker_card_box = nullptr; // the faded-in text stack
static lv_obj_t* lbl_ticker_label = nullptr;
static lv_obj_t* lbl_ticker_value = nullptr;
static lv_obj_t* lbl_ticker_sub = nullptr;
static lv_obj_t* lbl_ticker_zones = nullptr;   // clock card only: "ET ... UTC ..."
// Cards are ordered clock, quote of the day, then one per market quote; each is
// present only if its data is. ticker_card indexes the *live* list, so which
// kind it lands on depends on what the daemon sent — ticker_card_kind() maps it.
#define TICKER_MAX_CARDS (2 + MAX_QUOTES)
static lv_obj_t* ticker_dots[TICKER_MAX_CARDS] = {};
static QuoteData ticker_quotes[MAX_QUOTES] = {};
static int       ticker_quote_count = 0;
static char      ticker_qod_text[MAX_QOD_TEXT] = "";
static char      ticker_qod_author[MAX_QOD_AUTHOR] = "";
static int       ticker_card = 0;        // index into the live card list
static uint32_t  ticker_card_ms = 0;     // when the current card came up
static int       ticker_clock_sec = -1;  // last second rendered on the clock card
static bool      ticker_dirty = true;    // re-render pending (new card or new data)
#define TICKER_CARD_MS 6000              // dwell per card
// The quote card is a paragraph, not a number — 6s isn't enough to read one.
#define TICKER_QOD_MS  12000
#define TICKER_FADE_MS 300

// ---- Battery indicator (shared, on top) ----
static lv_obj_t* battery_img;
static lv_obj_t* logo_img;
static lv_image_dsc_t battery_dscs[5];  // empty, low, medium, full, charging

// ---- Media/volume control bar (BoardCaps.has_media_controls) ----
static lv_image_dsc_t control_icon_dscs[5];  // vol down, mute, vol up, play/pause, next

// ---- Live-data freshness → which usage sub-view to show ----
// usage panels when data is flowing, an idle "Zzz" screen when the host is
// connected but no usage update landed within DATA_FRESH_MS, the pairing hint
// when BLE is down. Re-evaluated every loop in ui_tick_anim().
static lv_obj_t* idle_group;            // the "Zzz" idle screen
static uint32_t  last_data_ms = 0;      // lv_tick when the last valid usage update landed
static bool      data_received = false; // any valid update since boot
static int       view_state = -1;       // -1 unknown / 0 pair / 1 idle / 2 usage
static const uint32_t DATA_FRESH_MS = 90000;  // usage counts as "live" within this window (daemon sends ~60s)

// ---- Shared ----
static lv_image_dsc_t logo_dsc;
static bool     s_ble_connected = false;   // cached BLE connection state
static uint32_t connected_at_ms = 0;       // when we last entered CONNECTED ("Connected" dwell)

// Animation state
static uint32_t anim_last_ms = 0;
static uint8_t anim_spinner_idx = 0;
static uint8_t anim_phase = 0;
static uint8_t anim_msg_idx = 0;
static uint32_t anim_msg_start = 0;
#define ANIM_MSG_MS     4000

static const char* const spinner_frames[] = {
    "\xC2\xB7", "\xE2\x9C\xBB", "\xE2\x9C\xBD",
    "\xE2\x9C\xB6", "\xE2\x9C\xB3", "\xE2\x9C\xA2",
};
#define SPINNER_COUNT 6
#define SPINNER_PHASES (2 * (SPINNER_COUNT - 1))  // 10: ping-pong 0..5..0

static const uint16_t spinner_ms[SPINNER_COUNT] = {
    260, 130, 130, 130, 130, 260,
};

static const char* const anim_messages[] = {
    "Accomplishing", "Elucidating", "Perusing",
    "Actioning", "Enchanting", "Philosophising",
    "Actualizing", "Envisioning", "Pondering",
    "Baking", "Finagling", "Pontificating",
    "Booping", "Flibbertigibbeting", "Processing",
    "Brewing", "Forging", "Puttering",
    "Calculating", "Forming", "Puzzling",
    "Cerebrating", "Frolicking", "Reticulating",
    "Channelling", "Generating", "Ruminating",
    "Churning", "Germinating", "Scheming",
    "Clauding", "Hatching", "Schlepping",
    "Coalescing", "Herding", "Shimmying",
    "Cogitating", "Honking", "Shucking",
    "Combobulating", "Hustling", "Simmering",
    "Computing", "Ideating", "Smooshing",
    "Concocting", "Imagining", "Spelunking",
    "Conjuring", "Incubating", "Spinning",
    "Considering", "Inferring", "Stewing",
    "Contemplating", "Jiving", "Sussing",
    "Cooking", "Manifesting", "Synthesizing",
    "Crafting", "Marinating", "Thinking",
    "Creating", "Meandering", "Tinkering",
    "Crunching", "Moseying", "Transmuting",
    "Deciphering", "Mulling", "Unfurling",
    "Deliberating", "Mustering", "Unravelling",
    "Determining", "Musing", "Vibing",
    "Discombobulating", "Noodling", "Wandering",
    "Divining", "Percolating", "Whirring",
    "Doing", "Wibbling",
    "Effecting", "Wizarding",
    "Working", "Wrangling",
};
#define ANIM_MSG_COUNT (sizeof(anim_messages) / sizeof(anim_messages[0]))

// Sets fill + color on either a rectangular bar or a round-display arc gauge —
// the two share the same lv_obj_t* pointer slot (bar_session/bar_weekly), so
// callers don't need to know which one the active board built.
static void set_gauge(lv_obj_t* gauge, int pct, lv_color_t color) {
    if (L.is_round) {
        lv_arc_set_value(gauge, pct);
        lv_obj_set_style_arc_color(gauge, color, LV_PART_INDICATOR);
    } else {
        lv_bar_set_value(gauge, pct, LV_ANIM_ON);
        lv_obj_set_style_bg_color(gauge, color, LV_PART_INDICATOR);
    }
}

static lv_color_t pct_color(float pct) {
    if (pct >= 80.0f) return COL_RED;
    if (pct >= 50.0f) return COL_AMBER;
    // Teal on every board. The rectangular layouts used to use COL_GREEN here while
    // only the round display used COL_TEAL — two different accent colours for the same
    // element with no real reason, so they're unified on the round display's teal.
    return COL_TEAL;
}

static void format_reset_time(int mins, char* buf, size_t len) {
    if (mins < 0) {
        snprintf(buf, len, "---");
    } else if (mins < 60) {
        snprintf(buf, len, "Resets in %dm", mins);
    } else if (mins < 1440) {
        snprintf(buf, len, "Resets in %dh %dm", mins / 60, mins % 60);
    } else {
        snprintf(buf, len, "Resets in %dd %dh", mins / 1440, (mins % 1440) / 60);
    }
}

static lv_obj_t* make_panel(lv_obj_t* parent, int x, int y, int w, int h) {
    lv_obj_t* panel = lv_obj_create(parent);
    lv_obj_set_pos(panel, x, y);
    lv_obj_set_size(panel, w, h);
    lv_obj_set_style_bg_color(panel, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(panel, 8, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_pad_left(panel, L.panel_pad_x, 0);
    lv_obj_set_style_pad_right(panel, L.panel_pad_x, 0);
    lv_obj_set_style_pad_top(panel, L.panel_pad_y, 0);
    lv_obj_set_style_pad_bottom(panel, L.panel_pad_y, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_EVENT_BUBBLE);
    return panel;
}

static lv_obj_t* make_bar(lv_obj_t* parent, int x, int y, int w, int h) {
    lv_obj_t* bar = lv_bar_create(parent);
    lv_obj_set_pos(bar, x, y);
    lv_obj_set_size(bar, w, h);
    lv_bar_set_range(bar, 0, 100);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(bar, COL_BAR_BG, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, 6, LV_PART_MAIN);
    // Initial fill colour before any data arrives; set_gauge() recolours per
    // percentage. Matches the round display's arc indicator (see make_gauge_arc).
    lv_obj_set_style_bg_color(bar, COL_TEAL, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, 6, LV_PART_INDICATOR);
    return bar;
}

// Round-display progress gauge: a semicircle arc (0..100 value range mapped
// onto [start_angle, end_angle]) instead of a rectangular bar. Two of these,
// covering the top and bottom halves respectively, form one ring split into
// independent current/weekly fills. Non-interactive — knob removed, not
// clickable — so it behaves like the bar it replaces: taps on the numbers do
// nothing at all.
static lv_obj_t* make_gauge_arc(lv_obj_t* parent, int32_t start_angle, int32_t end_angle) {
    lv_obj_t* arc = lv_arc_create(parent);
    lv_obj_set_size(arc, 2 * L.round_r_out, 2 * L.round_r_out);
    lv_obj_set_pos(arc, L.round_cx - L.round_r_out, L.round_cy - L.round_r_out);
    lv_arc_set_bg_angles(arc, start_angle, end_angle);
    lv_arc_set_range(arc, 0, 100);
    lv_arc_set_value(arc, 0);
    lv_obj_set_style_arc_width(arc, L.round_arc_w, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, L.round_arc_w, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, COL_BAR_BG, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, COL_TEAL, LV_PART_INDICATOR);  // round-only helper
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, 0);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    return arc;
}

// One gauge half: the arc plus its centered pct/label/reset text stack. Text
// is parented directly to `parent` (not the arc) and placed via LV_ALIGN_CENTER
// offsets so it sits in the safe inner disk the arc never draws into.
static lv_obj_t* make_usage_gauge_round(lv_obj_t* parent, int32_t angle_start, int32_t angle_end,
                                         int16_t y_off_caption, int16_t y_off_pct, int16_t y_off_reset,
                                         const char* pill_text,
                                         lv_obj_t** out_pct, lv_obj_t** out_pill, lv_obj_t** out_reset) {
    lv_obj_t* arc = make_gauge_arc(parent, angle_start, angle_end);

    *out_pct = lv_label_create(parent);
    lv_label_set_text(*out_pct, "---%");
    lv_obj_set_style_text_font(*out_pct, L.round_pct_font, 0);
    lv_obj_set_style_text_color(*out_pct, COL_TEXT, 0);
    lv_obj_align(*out_pct, LV_ALIGN_CENTER, 0, y_off_pct);

    *out_pill = lv_label_create(parent);
    lv_label_set_text(*out_pill, pill_text);
    lv_obj_set_style_text_font(*out_pill, L.round_pill_font, 0);
    lv_obj_set_style_text_color(*out_pill, COL_DIM, 0);
    lv_obj_align(*out_pill, LV_ALIGN_CENTER, 0, y_off_caption);

    *out_reset = lv_label_create(parent);
    lv_label_set_text(*out_reset, "---");
    lv_obj_set_style_text_font(*out_reset, L.round_sub_font, 0);
    lv_obj_set_style_text_color(*out_reset, COL_DIM, 0);
    lv_obj_align(*out_reset, LV_ALIGN_CENTER, 0, y_off_reset);

    return arc;
}

static void init_icon_dsc_rgb565a8(lv_image_dsc_t* dsc, int w, int h, const uint8_t* data) {
    dsc->header.w = w;
    dsc->header.h = h;
    dsc->header.cf = LV_COLOR_FORMAT_RGB565A8;
    dsc->header.stride = w * 2;
    dsc->data = data;
    dsc->data_size = w * h * 3;
}

static lv_obj_t* make_pill(lv_obj_t* parent, const char* text, const lv_font_t* font) {
    lv_obj_t* lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, COL_TEXT, 0);
    lv_obj_set_style_bg_color(lbl, COL_BAR_BG, 0);
    lv_obj_set_style_bg_opa(lbl, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(lbl, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_left(lbl, L.pill_pad_x, 0);
    lv_obj_set_style_pad_right(lbl, L.pill_pad_x, 0);
    lv_obj_set_style_pad_top(lbl, L.pill_pad_y, 0);
    lv_obj_set_style_pad_bottom(lbl, L.pill_pad_y, 0);
    return lbl;
}

static void init_battery_icons(void) {
    if (L.small_icons) {
        init_icon_dsc_rgb565a8(&battery_dscs[0], ICON_BATTERY_SMALL_W, ICON_BATTERY_SMALL_H, icon_battery_small_data);
        init_icon_dsc_rgb565a8(&battery_dscs[1], ICON_BATTERY_LOW_SMALL_W, ICON_BATTERY_LOW_SMALL_H, icon_battery_low_small_data);
        init_icon_dsc_rgb565a8(&battery_dscs[2], ICON_BATTERY_MEDIUM_SMALL_W, ICON_BATTERY_MEDIUM_SMALL_H, icon_battery_medium_small_data);
        init_icon_dsc_rgb565a8(&battery_dscs[3], ICON_BATTERY_FULL_SMALL_W, ICON_BATTERY_FULL_SMALL_H, icon_battery_full_small_data);
        init_icon_dsc_rgb565a8(&battery_dscs[4], ICON_BATTERY_CHARGING_SMALL_W, ICON_BATTERY_CHARGING_SMALL_H, icon_battery_charging_small_data);
        return;
    }
    init_icon_dsc_rgb565a8(&battery_dscs[0], ICON_BATTERY_W, ICON_BATTERY_H, icon_battery_data);
    init_icon_dsc_rgb565a8(&battery_dscs[1], ICON_BATTERY_LOW_W, ICON_BATTERY_LOW_H, icon_battery_low_data);
    init_icon_dsc_rgb565a8(&battery_dscs[2], ICON_BATTERY_MEDIUM_W, ICON_BATTERY_MEDIUM_H, icon_battery_medium_data);
    init_icon_dsc_rgb565a8(&battery_dscs[3], ICON_BATTERY_FULL_W, ICON_BATTERY_FULL_H, icon_battery_full_data);
    init_icon_dsc_rgb565a8(&battery_dscs[4], ICON_BATTERY_CHARGING_W, ICON_BATTERY_CHARGING_H, icon_battery_charging_data);
}

// Order matches the on-screen left-to-right button order: Vol-, Mute, Vol+, Play/Pause, Next.
static const ble_consumer_key_t CONTROL_BAR_KEYS[5] = {
    BLE_CONSUMER_VOLUME_DOWN, BLE_CONSUMER_MUTE, BLE_CONSUMER_VOLUME_UP,
    BLE_CONSUMER_PLAY_PAUSE, BLE_CONSUMER_NEXT_TRACK,
};

static void init_control_bar_icons(void) {
    init_icon_dsc_rgb565a8(&control_icon_dscs[0], ICON_VOLUME_DOWN_W, ICON_VOLUME_DOWN_H, icon_volume_down_data);
    init_icon_dsc_rgb565a8(&control_icon_dscs[1], ICON_VOLUME_X_W, ICON_VOLUME_X_H, icon_volume_x_data);
    init_icon_dsc_rgb565a8(&control_icon_dscs[2], ICON_VOLUME_UP_W, ICON_VOLUME_UP_H, icon_volume_up_data);
    init_icon_dsc_rgb565a8(&control_icon_dscs[3], ICON_PLAY_PAUSE_W, ICON_PLAY_PAUSE_H, icon_play_pause_data);
    init_icon_dsc_rgb565a8(&control_icon_dscs[4], ICON_NEXT_TRACK_W, ICON_NEXT_TRACK_H, icon_next_track_data);
}

// Buttons are plain lv_obj_t (not lv_btn_create()), matching this file's existing
// hand-styled-panel convention.
static void control_btn_event_cb(lv_event_t* e) {
    lv_obj_t* btn = (lv_obj_t*)lv_event_get_target(e);
    ble_consumer_key_t key = (ble_consumer_key_t)(intptr_t)lv_obj_get_user_data(btn);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) ble_consumer_press(key);
    else                          ble_consumer_release();  // RELEASED or PRESS_LOST
}

static lv_obj_t* control_bar = nullptr;   // media/volume bar, owned by usage_container


static void build_control_bar(lv_obj_t* parent) {
    lv_obj_t* bar = lv_obj_create(parent);
    control_bar = bar;
    lv_obj_set_size(bar, L.scr_w, L.control_bar_h);
    lv_obj_set_pos(bar, 0, L.control_bar_y);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    // Buttons tile the full width edge-to-edge, in the row order CONTROL_BAR_KEYS
    // already uses: three volume keys, then the two transport keys. The gutter is
    // carved out of each slot rather than added between slots, so "a third" and
    // "a half" stay exact and both rows stay flush with the screen edges. (An
    // earlier version inset the whole bar by 100px, blaming an unreliable GT911
    // X-axis near the edges — that was the field-misread bug in this board's
    // touch.cpp, since fixed, so the space now goes to the buttons.)
    const int row_counts[2] = { 3, 2 };
    const int16_t gap = L.control_btn_gap;
    int key_idx = 0;
    for (int row = 0; row < 2; row++) {
        const int n = row_counts[row];
        const int16_t slot_w = L.scr_w / n;
        const int16_t row_y  = row * L.control_btn_h;
        for (int i = 0; i < n; i++, key_idx++) {
            const int16_t x = slot_w * i;
            // The last slot in a row takes the rounding remainder, so an odd screen
            // width can't leave a sliver of background down the right edge.
            const int16_t w = (i == n - 1) ? (int16_t)(L.scr_w - x) : slot_w;

            lv_obj_t* btn = lv_obj_create(bar);
            lv_obj_set_size(btn, w - gap, L.control_btn_h - gap);
            lv_obj_set_pos(btn, x + gap / 2, row_y + gap / 2);
            lv_obj_set_style_radius(btn, 8, 0);   // matches make_panel's corner
            lv_obj_set_style_bg_color(btn, COL_BAR_BG, 0);
            lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(btn, 0, 0);
            lv_obj_set_style_pad_all(btn, 0, 0);
            lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
            // Plain lv_obj_t has no themed press feedback at all, so without this
            // a tap is otherwise silent — no highlight, no click, nothing to tell
            // the user their touch registered. LVGL applies this automatically on
            // LV_STATE_PRESSED; no extra event wiring needed.
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a3a38), LV_STATE_PRESSED);
            lv_obj_set_user_data(btn, (void*)(intptr_t)CONTROL_BAR_KEYS[key_idx]);
            lv_obj_add_event_cb(btn, control_btn_event_cb, LV_EVENT_PRESSED, NULL);
            lv_obj_add_event_cb(btn, control_btn_event_cb, LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(btn, control_btn_event_cb, LV_EVENT_PRESS_LOST, NULL);

            lv_obj_t* icon = lv_image_create(btn);
            lv_image_set_src(icon, &control_icon_dscs[key_idx]);
            // Scale off the shared button *height*, not width, so all five glyphs
            // render at one size even though the rows have different widths.
            // Capped at 1.5x the 48px source: past that the upscale of a bitmap
            // icon starts to look visibly blocky. (LVGL zoom: 256 = 1:1, applied
            // around the image's own centre, so lv_obj_center() is unaffected.)
            int32_t icon_target = (L.control_btn_h * 2) / 5;
            const int32_t icon_max = (ICON_VOLUME_UP_W * 3) / 2;
            if (icon_target > icon_max) icon_target = icon_max;
            if (icon_target > ICON_VOLUME_UP_W) {
                lv_image_set_scale(icon, (256 * icon_target) / ICON_VOLUME_UP_W);
            }
            lv_obj_center(icon);
        }
    }
}

// ======== Center rotator ========

// Local wall-clock epoch, from the daemon's last one advanced by lv_tick. It is
// already tz-shifted host-side, so gmtime_r on it reads as local time.
static long clock_now_epoch(void) {
    return clock_base_epoch + (long)((lv_tick_get() - clock_base_ms) / 1000);
}

static bool clock_now(struct tm* out) {
    if (clock_base_epoch <= 0) return false;
    time_t cur = (time_t)clock_now_epoch();
    gmtime_r(&cur, out);
    return true;
}

// "14:23" / "2:23 PM", following the daemon's hour format. Used for the
// secondary zones, so no seconds — only the local time gets those.
static void format_hh_mm(long epoch, char* buf, size_t len) {
    time_t t = (time_t)epoch;
    struct tm tmv;
    gmtime_r(&t, &tmv);
    if (clock_fmt == 12) {
        int h12 = tmv.tm_hour % 12;
        if (h12 == 0) h12 = 12;
        snprintf(buf, len, "%d:%02d %s", h12, tmv.tm_min, tmv.tm_hour < 12 ? "AM" : "PM");
    } else {
        snprintf(buf, len, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    }
}

enum ticker_kind_t { TICKER_CLOCK, TICKER_QOD, TICKER_QUOTE };

static bool ticker_has_clock(void) { return clock_base_epoch > 0; }
static bool ticker_has_qod(void)   { return ticker_qod_text[0] != '\0'; }

static int ticker_card_count(void) {
    return (ticker_has_clock() ? 1 : 0) + (ticker_has_qod() ? 1 : 0) + ticker_quote_count;
}

// Which kind of card index `i` of the live list is, and for market quotes which
// one. Keeps the ordering rule in exactly one place.
static ticker_kind_t ticker_card_kind(int i, int* quote_idx) {
    if (ticker_has_clock()) {
        if (i == 0) return TICKER_CLOCK;
        i--;
    }
    if (ticker_has_qod()) {
        if (i == 0) return TICKER_QOD;
        i--;
    }
    *quote_idx = i;
    return TICKER_QUOTE;
}

// Tapping the rotator advances to the next card — defined below, once the
// render/dot helpers it calls exist.
static void ticker_click_cb(lv_event_t* e);

// One panel cycling the clock and each quote the daemon sent: caption, big
// value, sub-line, plus page dots. The text stack lives in its own transparent
// box so a card change can fade the text in without pulsing the panel itself.
static void build_ticker_panel(lv_obj_t* parent) {
    ticker_panel = make_panel(parent, L.margin, L.ticker_y, L.content_w, L.ticker_h);
    // The panel is the one interactive thing on this screen: tap it to skip
    // ahead instead of waiting out the dwell. Its children all bubble their
    // events up here (make_panel/build below set LV_OBJ_FLAG_EVENT_BUBBLE), so
    // a tap anywhere inside the panel counts.
    lv_obj_add_flag(ticker_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ticker_panel, ticker_click_cb, LV_EVENT_CLICKED, NULL);

    ticker_card_box = lv_obj_create(ticker_panel);
    lv_obj_set_size(ticker_card_box, LV_PCT(100), LV_PCT(100));
    lv_obj_center(ticker_card_box);
    lv_obj_set_style_bg_opa(ticker_card_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ticker_card_box, 0, 0);
    lv_obj_set_style_pad_all(ticker_card_box, 0, 0);
    lv_obj_clear_flag(ticker_card_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(ticker_card_box, LV_OBJ_FLAG_EVENT_BUBBLE);

    // Thirds of the panel height: caption above center, value on it, sub below.
    const int16_t off = L.ticker_h / 4;

    lbl_ticker_label = lv_label_create(ticker_card_box);
    lv_label_set_text(lbl_ticker_label, "");
    lv_obj_set_style_text_font(lbl_ticker_label, L.ticker_label_font, 0);
    lv_obj_set_style_text_color(lbl_ticker_label, COL_DIM, 0);
    lv_obj_align(lbl_ticker_label, LV_ALIGN_CENTER, 0, -off);

    lbl_ticker_value = lv_label_create(ticker_card_box);
    lv_label_set_text(lbl_ticker_value, "");
    lv_obj_set_style_text_font(lbl_ticker_value, L.ticker_value_font, 0);
    lv_obj_set_style_text_color(lbl_ticker_value, COL_TEXT, 0);
    lv_obj_align(lbl_ticker_value, LV_ALIGN_CENTER, 0, 0);

    lbl_ticker_sub = lv_label_create(ticker_card_box);
    lv_label_set_text(lbl_ticker_sub, "");
    lv_obj_set_style_text_font(lbl_ticker_sub, L.ticker_sub_font, 0);
    lv_obj_set_style_text_color(lbl_ticker_sub, COL_DIM, 0);
    lv_obj_align(lbl_ticker_sub, LV_ALIGN_CENTER, 0, off);

    // Small print under the clock: the same instant in US Eastern and UTC.
    // Hidden on every other card (and on the clock card when the daemon didn't
    // send the offsets) — see render_ticker_card().
    lbl_ticker_zones = lv_label_create(ticker_card_box);
    lv_label_set_text(lbl_ticker_zones, "");
    lv_obj_set_style_text_font(lbl_ticker_zones, L.ticker_zone_font, 0);
    lv_obj_set_style_text_color(lbl_ticker_zones, COL_DIM, 0);
    lv_obj_add_flag(lbl_ticker_zones, LV_OBJ_FLAG_HIDDEN);

    // Page dots — parented to the panel, not the fading box, so they stay put
    // while the card behind them crossfades. Positioned in layout_ticker_dots()
    // once the live card count is known.
    for (int i = 0; i < TICKER_MAX_CARDS; i++) {
        lv_obj_t* dot = lv_obj_create(ticker_panel);
        lv_obj_set_size(dot, 10, 10);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, COL_BAR_BG, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(dot, 0, 0);
        lv_obj_clear_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(dot, LV_OBJ_FLAG_EVENT_BUBBLE);
        ticker_dots[i] = dot;
    }
}

// Show `count` dots, centered as a row, and highlight the active one. A single
// card means no dots at all — one dot conveys nothing.
static void layout_ticker_dots(int count, int active) {
    const int16_t d = 10, gap = 10;
    const int16_t total = count * d + (count - 1) * gap;
    for (int i = 0; i < TICKER_MAX_CARDS; i++) {
        if (!ticker_dots[i]) continue;
        if (i >= count || count < 2) {
            lv_obj_add_flag(ticker_dots[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(ticker_dots[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(ticker_dots[i], LV_ALIGN_BOTTOM_MID,
                     -total / 2 + i * (d + gap) + d / 2, -12);
        lv_obj_set_style_bg_color(ticker_dots[i],
                                  i == active ? COL_ACCENT : COL_BAR_BG, 0);
    }
}

// Font for a quote of `len` characters. Longer quotes step down a size rather
// than being cut off — the panel is a fixed box, so something has to give, and
// losing the second half of an aphorism is worse than reading it a bit smaller.
// Thresholds are chars-per-line x lines for each size at this panel's width.
static const lv_font_t* pick_qod_font(size_t len) {
    if (len <= 90)  return L.ticker_qod_font;        // ~3 lines at the large size
    if (len <= 190) return L.ticker_qod_font_small;
    return L.ticker_qod_font_tiny;
}

// Single-line cards (clock, market quote) versus the wrapped paragraph of the
// quote-of-the-day card. Switching between them retargets the same three labels
// rather than building a second widget tree.
static void set_ticker_card_shape(bool wrapped) {
    // Only the clock card shows it, and only when the daemon sent the offsets;
    // that branch un-hides it after this runs.
    lv_obj_add_flag(lbl_ticker_zones, LV_OBJ_FLAG_HIDDEN);
    if (wrapped) {
        lv_obj_add_flag(lbl_ticker_label, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_long_mode(lbl_ticker_value, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(lbl_ticker_value, L.content_w - 48);
        lv_obj_set_style_text_align(lbl_ticker_value, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl_ticker_value, pick_qod_font(strlen(ticker_qod_text)), 0);
        lv_obj_set_style_text_font(lbl_ticker_sub, L.ticker_qod_author_font, 0);
        // Nudged up so the wrapped block and the author line together sit
        // centered, instead of the block's own center being the panel's.
        lv_obj_align(lbl_ticker_value, LV_ALIGN_CENTER, 0, -14);
        lv_obj_align(lbl_ticker_sub, LV_ALIGN_BOTTOM_MID, 0, -34);
    } else {
        lv_obj_clear_flag(lbl_ticker_label, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_long_mode(lbl_ticker_value, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(lbl_ticker_value, LV_SIZE_CONTENT);
        lv_obj_set_style_text_font(lbl_ticker_value, L.ticker_value_font, 0);
        lv_obj_set_style_text_font(lbl_ticker_sub, L.ticker_sub_font, 0);
        lv_obj_align(lbl_ticker_value, LV_ALIGN_CENTER, 0, 0);
        lv_obj_align(lbl_ticker_sub, LV_ALIGN_CENTER, 0, L.ticker_h / 4);
    }
}

static void render_ticker_card(void) {
    const int n = ticker_card_count();
    if (n <= 0) return;
    if (ticker_card >= n) ticker_card = 0;

    int quote_idx = 0;
    const ticker_kind_t kind = ticker_card_kind(ticker_card, &quote_idx);
    set_ticker_card_shape(kind == TICKER_QOD);
    char buf[MAX_QOD_TEXT + 8];

    if (kind == TICKER_QOD) {
        // Every font here is an ASCII-only subset (0x20-0x7E), so straight
        // quotes and a hyphen — no curly quotes, em dash or ellipsis, which
        // would render as missing glyphs. The daemon trims with "..." for the
        // same reason.
        snprintf(buf, sizeof(buf), "\"%s\"", ticker_qod_text);
        lv_label_set_text(lbl_ticker_value, buf);
        lv_obj_set_style_text_color(lbl_ticker_value, COL_TEXT, 0);
        if (ticker_qod_author[0]) {
            snprintf(buf, sizeof(buf), "- %s", ticker_qod_author);
            lv_label_set_text(lbl_ticker_sub, buf);
        } else {
            lv_label_set_text(lbl_ticker_sub, "");
        }
        lv_obj_set_style_text_color(lbl_ticker_sub, COL_DIM, 0);
        return;
    }

    if (kind == TICKER_CLOCK) {
        struct tm tmv;
        if (!clock_now(&tmv)) return;
        ticker_clock_sec = tmv.tm_sec;
        strftime(buf, sizeof(buf), "%A", &tmv);
        lv_label_set_text(lbl_ticker_label, buf);
        // Seconds included deliberately: this is the one element on screen that
        // can prove at a glance the device is alive between 60s payloads.
        if (clock_fmt == 12) {
            int h12 = tmv.tm_hour % 12;
            if (h12 == 0) h12 = 12;
            snprintf(buf, sizeof(buf), "%d:%02d:%02d %s", h12, tmv.tm_min, tmv.tm_sec,
                     tmv.tm_hour < 12 ? "AM" : "PM");
        } else {
            snprintf(buf, sizeof(buf), "%02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
        }
        lv_label_set_text(lbl_ticker_value, buf);
        strftime(buf, sizeof(buf), "%b %d", &tmv);
        lv_label_set_text(lbl_ticker_sub, buf);
        lv_obj_set_style_text_color(lbl_ticker_sub, COL_DIM, 0);

        // Small print: the same instant in US Eastern and UTC. Each is dropped
        // when its offset is zero — that's either "the host is already in this
        // zone" or "the daemon doesn't send offsets", and printing the local
        // time again under a different label would just read as a bug.
        const long local_epoch = clock_now_epoch();
        char zbuf[48] = "";
        if (clock_et_off_min != 0) {
            char t[16];
            format_hh_mm(local_epoch + clock_et_off_min * 60L, t, sizeof(t));
            snprintf(zbuf, sizeof(zbuf), "ET %s", t);
        }
        if (clock_utc_off_min != 0) {
            char t[16];
            format_hh_mm(local_epoch + clock_utc_off_min * 60L, t, sizeof(t));
            size_t n = strlen(zbuf);
            snprintf(zbuf + n, sizeof(zbuf) - n, "%sUTC %s", n ? "   " : "", t);
        }
        if (zbuf[0]) {
            // The three-line stack shifts up to make room, rather than the
            // zones line being squeezed against the page dots.
            lv_label_set_text(lbl_ticker_zones, zbuf);
            lv_obj_clear_flag(lbl_ticker_zones, LV_OBJ_FLAG_HIDDEN);
            lv_obj_align(lbl_ticker_value, LV_ALIGN_CENTER, 0, -14);
            lv_obj_align(lbl_ticker_sub, LV_ALIGN_CENTER, 0, L.ticker_h / 4 - 14);
            lv_obj_align(lbl_ticker_zones, LV_ALIGN_CENTER, 0, L.ticker_h / 4 + 26);
        }
        return;
    }

    const QuoteData* q = &ticker_quotes[quote_idx];
    lv_label_set_text(lbl_ticker_label, q->sym);
    lv_label_set_text(lbl_ticker_value, q->price);
    if (q->has_chg) {
        snprintf(buf, sizeof(buf), "%+.2f%%", q->chg_pct);
        lv_label_set_text(lbl_ticker_sub, buf);
        lv_obj_set_style_text_color(lbl_ticker_sub,
                                    q->chg_pct < 0 ? COL_RED : COL_GREEN, 0);
    } else {
        lv_label_set_text(lbl_ticker_sub, "");
    }
}

// Advance to the next card. Shared by the tap gesture and — implicitly, via the
// dwell timer — by ticker_tick(). Restarts the dwell so a tapped card gets its
// full time on screen rather than however much was left of the previous one.
static void ticker_advance(void) {
    const int n = ticker_card_count();
    if (n <= 1) return;
    ticker_card = (ticker_card + 1) % n;
    ticker_card_ms = lv_tick_get();
    ticker_dirty = false;
    render_ticker_card();
    layout_ticker_dots(n, ticker_card);
    lv_obj_fade_in(ticker_card_box, TICKER_FADE_MS, 0);
}

static void ticker_click_cb(lv_event_t* e) {
    (void)e;
    ticker_advance();
}

// Called every loop from ui_tick_anim(). Advances the card on its own dwell,
// keeps the clock card's seconds moving, and hides the panel outright when the
// daemon sent no clock, no quote of the day and no market quotes — i.e. every
// card is opt-in and none were opted into.
static void ticker_tick(uint32_t now) {
    if (!ticker_panel) return;
    static int shown_count = -1;

    const int n = ticker_card_count();
    if (n <= 0) {
        lv_obj_add_flag(ticker_panel, LV_OBJ_FLAG_HIDDEN);
        shown_count = 0;
        return;
    }
    lv_obj_clear_flag(ticker_panel, LV_OBJ_FLAG_HIDDEN);

    if (n != shown_count) {
        shown_count = n;
        if (ticker_card >= n) ticker_card = 0;
        ticker_dirty = true;
    }
    int cur_quote_idx = 0;
    const ticker_kind_t cur_kind = ticker_card_kind(ticker_card, &cur_quote_idx);
    const uint32_t dwell = (cur_kind == TICKER_QOD) ? TICKER_QOD_MS : TICKER_CARD_MS;
    if (n > 1 && now - ticker_card_ms >= dwell) {
        ticker_advance();
        return;
    }

    // New data for the card already on screen — repaint in place, no fade.
    if (ticker_dirty) {
        ticker_dirty = false;
        render_ticker_card();
        layout_ticker_dots(n, ticker_card);
        return;
    }
    // Between switches only the clock card needs repainting, once per second.
    if (cur_kind == TICKER_CLOCK) {
        struct tm tmv;
        if (clock_now(&tmv) && tmv.tm_sec != ticker_clock_sec) render_ticker_card();
    }
}

// ======== Usage Screen ========

static lv_obj_t* make_usage_panel(lv_obj_t* parent, int y, const char* pill_text,
                                  lv_obj_t** out_pct, lv_obj_t** out_pill,
                                  lv_obj_t** out_bar, lv_obj_t** out_reset) {
    lv_obj_t* panel = make_panel(parent, L.margin, y, L.content_w, L.usage_panel_h);

    *out_pct = lv_label_create(panel);
    lv_label_set_text(*out_pct, "---%");
    lv_obj_set_style_text_font(*out_pct, L.pct_font, 0);
    lv_obj_set_style_text_color(*out_pct, COL_TEXT, 0);
    lv_obj_set_pos(*out_pct, 0, 0);

    *out_pill = make_pill(panel, pill_text, &font_styrene_28);
    lv_obj_align(*out_pill, LV_ALIGN_TOP_RIGHT, 0, 1);

    *out_bar = make_bar(panel, 0, L.usage_bar_y,
                        L.content_w - 2 * L.panel_pad_x, L.bar_h);

    *out_reset = lv_label_create(panel);
    lv_label_set_text(*out_reset, "---");
    lv_obj_set_style_text_font(*out_reset, L.reset_font, 0);
    lv_obj_set_style_text_color(*out_reset, COL_DIM, 0);
    lv_obj_set_pos(*out_reset, 0, L.usage_reset_y);

    return panel;
}

// ======== Pomodoro timer (combined-layout boards only) ========
// A single always-running 25:00 countdown centered in the combined usage
// panel. lbl_pomodoro stays null on every board that doesn't set
// L.combined_layout, and every function below no-ops in that case, so this
// costs nothing on boards without room for it.
#define POMODORO_START_SEC      (25 * 60)
#define POMODORO_FLASH_MS       500
#define POMODORO_DOUBLE_TAP_MS  400

static lv_obj_t* lbl_pomodoro = nullptr;
static int32_t   pomodoro_remaining_sec = POMODORO_START_SEC;
static uint32_t  pomodoro_last_tick_ms = 0;
static bool      pomodoro_flashing = false;
static bool      pomodoro_flash_on = true;
static uint32_t  pomodoro_flash_last_ms = 0;
static uint32_t  pomodoro_last_click_ms = 0;  // hand-rolled double-tap detection
static bool      pomodoro_stopped = false;    // long-press toggle — see pomodoro_longpress_cb

static void render_pomodoro(void) {
    if (!lbl_pomodoro) return;
    char buf[8];
    snprintf(buf, sizeof(buf), "%02d:%02d",
             (int)(pomodoro_remaining_sec / 60), (int)(pomodoro_remaining_sec % 60));
    lv_label_set_text(lbl_pomodoro, buf);
}

// Dims the digits while stopped so the frozen readout doesn't look like a
// live countdown that's simply not moving.
static void pomodoro_set_stopped_visual(bool stopped) {
    if (!lbl_pomodoro) return;
    lv_obj_set_style_text_color(lbl_pomodoro, stopped ? COL_DIM : COL_TEXT, 0);
}

// Flips the whole screen background plus the combined panel's own background
// (which covers most of the visible area on these boards) between normal and
// alarm-red — a text-only flash on a 32pt readout wasn't a strong enough cue
// to notice from across a desk. panel_session is null the very first time
// this runs (pomodoro_reset() fires from inside make_combined_usage_panel(),
// before init_usage_screen() has assigned it), so it's guarded.
static void pomodoro_set_flash(bool on) {
    lv_obj_set_style_bg_color(lv_screen_active(), on ? COL_RED : COL_BG, 0);
    if (panel_session) lv_obj_set_style_bg_color(panel_session, on ? COL_RED : COL_PANEL, 0);
}

// Also clears the long-press-stopped state: double-tapping to reset is
// meant to hand back a fresh, running 25:00, not a fresh-but-still-paused one.
static void pomodoro_reset(void) {
    pomodoro_remaining_sec = POMODORO_START_SEC;
    pomodoro_flashing = false;
    pomodoro_flash_on = false;
    pomodoro_set_flash(false);
    pomodoro_last_tick_ms = lv_tick_get();
    pomodoro_stopped = false;
    pomodoro_set_stopped_visual(false);
    render_pomodoro();
}

// A tap while flashing (timer hit zero) resets it immediately. Otherwise a
// tap only resets on the second half of a double-tap — a stray single tap
// during a normal countdown shouldn't be able to wipe out progress. LVGL
// still fires LV_EVENT_SHORT_CLICKED after a long-press release goes through
// pomodoro_longpress_cb below, so this never double-fires with that gesture.
static void pomodoro_click_cb(lv_event_t* e) {
    (void)e;
    uint32_t now = lv_tick_get();
    if (pomodoro_flashing) {
        pomodoro_reset();
        pomodoro_last_click_ms = 0;
        return;
    }
    if (pomodoro_last_click_ms != 0 && now - pomodoro_last_click_ms <= POMODORO_DOUBLE_TAP_MS) {
        pomodoro_reset();
        pomodoro_last_click_ms = 0;
    } else {
        pomodoro_last_click_ms = now;
    }
}

// Long press toggles the timer off/on — the only way to silence it if you
// don't want a pomodoro alarm running at all right now. Stopping mid-alarm
// freezes at 0:00 and silences the flash; stopping mid-countdown just
// freezes wherever it was. Resuming re-anchors pomodoro_last_tick_ms to now
// rather than wherever it was left, so a long pause doesn't get "caught up"
// in one instant burst of decrements when it's turned back on — and if it
// was already expired when stopped, resuming immediately resumes the alarm
// too, since the timer is still just as expired as it was.
static void pomodoro_longpress_cb(lv_event_t* e) {
    (void)e;
    pomodoro_stopped = !pomodoro_stopped;
    if (pomodoro_stopped) {
        pomodoro_flashing = false;
        pomodoro_flash_on = false;
        pomodoro_set_flash(false);
    } else {
        pomodoro_last_tick_ms = lv_tick_get();
        if (pomodoro_remaining_sec <= 0) {
            pomodoro_flashing = true;
            pomodoro_flash_last_ms = lv_tick_get();
            pomodoro_flash_on = true;
            pomodoro_set_flash(true);
        }
    }
    pomodoro_set_stopped_visual(pomodoro_stopped);
}

// Called every loop from ui_tick_anim(). Counts down once per second while
// running; once it reaches zero it stops counting and just flashes the whole
// screen red (see pomodoro_set_flash) until pomodoro_click_cb() resets it.
// No-ops entirely while pomodoro_longpress_cb() has stopped the timer.
static void pomodoro_tick(uint32_t now) {
    if (!lbl_pomodoro || pomodoro_stopped) return;
    if (pomodoro_flashing) {
        if (now - pomodoro_flash_last_ms >= POMODORO_FLASH_MS) {
            pomodoro_flash_last_ms = now;
            pomodoro_flash_on = !pomodoro_flash_on;
            pomodoro_set_flash(pomodoro_flash_on);
        }
        return;
    }
    if (now - pomodoro_last_tick_ms < 1000) return;
    pomodoro_last_tick_ms += 1000;
    if (pomodoro_remaining_sec > 0) pomodoro_remaining_sec--;
    render_pomodoro();
    if (pomodoro_remaining_sec <= 0) {
        pomodoro_flashing = true;
        pomodoro_flash_last_ms = now;
        pomodoro_flash_on = true;
        pomodoro_set_flash(true);   // paint the first flash now, not after the first interval
    }
}

// The mm:ss readout plus its (generously sized, larger than the glyphs
// themselves) invisible tap target — a label alone has too small a hit box
// to reliably catch a fingertip.
static void build_pomodoro(lv_obj_t* parent, int16_t y) {
    lv_obj_t* hit = lv_obj_create(parent);
    lv_obj_set_size(hit, 120, 64);
    lv_obj_set_pos(hit, (L.content_w - 120) / 2, y);
    lv_obj_set_style_bg_opa(hit, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hit, 0, 0);
    lv_obj_set_style_pad_all(hit, 0, 0);
    lv_obj_clear_flag(hit, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    // SHORT_CLICKED (not CLICKED) so a long-press release doesn't also fire
    // the tap/double-tap reset logic — LVGL fires CLICKED regardless of
    // whether the press was long, but SHORT_CLICKED only when it wasn't.
    lv_obj_add_event_cb(hit, pomodoro_click_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(hit, pomodoro_longpress_cb, LV_EVENT_LONG_PRESSED, NULL);

    lbl_pomodoro = lv_label_create(hit);
    lv_obj_set_style_text_font(lbl_pomodoro, &font_mono_32, 0);
    lv_obj_set_style_text_color(lbl_pomodoro, COL_TEXT, 0);
    lv_obj_center(lbl_pomodoro);

    // Anchors pomodoro_last_tick_ms to now — left at its zero-init value, the
    // first few ui_tick_anim() calls would read boot-up time itself as
    // elapsed countdown seconds and skip the timer forward that much.
    pomodoro_reset();
}

// Combined Current/Weekly panel — square "large" boards only (see
// compute_layout). Current sits left, Weekly sits right, their bars stack
// directly on top of each other instead of living in two separate panels,
// and the pomodoro timer occupies the middle of the number row. One shared
// set of internal offsets serves every board that sets L.combined_layout;
// `h` differs slightly per board (see compute_layout) but ~154px of content
// fits comfortably under any of them.
#define COMBINED_PCT_Y      34
#define COMBINED_POMODORO_Y 42
#define COMBINED_BAR1_Y     96
#define COMBINED_BAR_H      14
#define COMBINED_BAR_GAP    4
#define COMBINED_RESET_Y    138

static lv_obj_t* make_combined_usage_panel(lv_obj_t* parent, int y, int h) {
    lv_obj_t* panel = make_panel(parent, L.margin, y, L.content_w, h);
    const int16_t bar_w = L.content_w - 2 * L.panel_pad_x;

    lbl_session_label = make_pill(panel, "Current", &font_styrene_20);
    lv_obj_align(lbl_session_label, LV_ALIGN_TOP_LEFT, 0, 0);

    lbl_weekly_label = make_pill(panel, "Weekly", &font_styrene_20);
    lv_obj_align(lbl_weekly_label, LV_ALIGN_TOP_RIGHT, 0, 0);

    lbl_session_pct = lv_label_create(panel);
    lv_label_set_text(lbl_session_pct, "---%");
    lv_obj_set_style_text_font(lbl_session_pct, L.pct_font, 0);
    lv_obj_set_style_text_color(lbl_session_pct, COL_TEXT, 0);
    lv_obj_align(lbl_session_pct, LV_ALIGN_TOP_LEFT, 0, COMBINED_PCT_Y);

    lbl_weekly_pct = lv_label_create(panel);
    lv_label_set_text(lbl_weekly_pct, "---%");
    lv_obj_set_style_text_font(lbl_weekly_pct, L.pct_font, 0);
    lv_obj_set_style_text_color(lbl_weekly_pct, COL_TEXT, 0);
    lv_obj_align(lbl_weekly_pct, LV_ALIGN_TOP_RIGHT, 0, COMBINED_PCT_Y);

    build_pomodoro(panel, COMBINED_POMODORO_Y);

    // Current on top, weekly directly beneath it — "on top of each other"
    // rather than the wide vertical gap the two-panel layout used.
    bar_session = make_bar(panel, 0, COMBINED_BAR1_Y, bar_w, COMBINED_BAR_H);
    bar_weekly  = make_bar(panel, 0, COMBINED_BAR1_Y + COMBINED_BAR_H + COMBINED_BAR_GAP,
                           bar_w, COMBINED_BAR_H);

    lbl_session_reset = lv_label_create(panel);
    lv_label_set_text(lbl_session_reset, "---");
    lv_obj_set_style_text_font(lbl_session_reset, L.reset_font, 0);
    lv_obj_set_style_text_color(lbl_session_reset, COL_DIM, 0);
    lv_obj_align(lbl_session_reset, LV_ALIGN_TOP_LEFT, 0, COMBINED_RESET_Y);

    lbl_weekly_reset = lv_label_create(panel);
    lv_label_set_text(lbl_weekly_reset, "---");
    lv_obj_set_style_text_font(lbl_weekly_reset, L.reset_font, 0);
    lv_obj_set_style_text_color(lbl_weekly_reset, COL_DIM, 0);
    lv_obj_align(lbl_weekly_reset, LV_ALIGN_TOP_RIGHT, 0, COMBINED_RESET_Y);

    // Enterprise-only overlays, same roles as make_usage_panel()'s — parented
    // here and anchored under the left (Current/Spending) side since that's
    // where the spending number lives in this layout too.
    lbl_session_pct_sym = lv_label_create(panel);
    lv_label_set_text(lbl_session_pct_sym, "%");
    lv_obj_set_style_text_font(lbl_session_pct_sym, &font_styrene_20, 0);
    lv_obj_set_style_text_color(lbl_session_pct_sym, COL_TEXT, 0);
    lv_obj_add_flag(lbl_session_pct_sym, LV_OBJ_FLAG_HIDDEN);

    lbl_spending_desc = lv_label_create(panel);
    lv_label_set_text(lbl_spending_desc, "of your monthly budget");
    lv_obj_set_style_text_font(lbl_spending_desc, &font_styrene_14, 0);
    lv_obj_set_style_text_color(lbl_spending_desc, COL_DIM, 0);
    lv_obj_align(lbl_spending_desc, LV_ALIGN_TOP_LEFT, 0, COMBINED_RESET_Y);
    lv_obj_add_flag(lbl_spending_desc, LV_OBJ_FLAG_HIDDEN);

    lbl_spending_status = lv_label_create(panel);
    lv_label_set_text(lbl_spending_status, "");
    lv_obj_set_style_text_font(lbl_spending_status, &font_styrene_12, 0);
    lv_obj_align(lbl_spending_status, LV_ALIGN_TOP_LEFT, 0, COMBINED_RESET_Y + 16);
    lv_obj_add_flag(lbl_spending_status, LV_OBJ_FLAG_HIDDEN);

    return panel;
}

// Pairing hint — shown when disconnected so the screen isn't empty and the
// user knows how to (re)pair. Wording matches the 3-second release gesture.
static void build_pair_group(lv_obj_t* parent) {
    pair_group = lv_obj_create(parent);
    lv_obj_set_size(pair_group, L.scr_w, L.scr_h - L.content_y);
    lv_obj_set_pos(pair_group, 0, L.content_y);
    lv_obj_set_style_bg_opa(pair_group, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(pair_group, 0, 0);
    lv_obj_set_style_pad_all(pair_group, 0, 0);
    lv_obj_clear_flag(pair_group, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(pair_group, LV_OBJ_FLAG_EVENT_BUBBLE);

    // Round panels are widest near the vertical center and narrow toward the
    // top edge, so the three lines sit lower (and closer together) than on a
    // rectangular panel to stay clear of the circular bezel.
    int16_t y1 = L.is_round ? 90  : 40;
    int16_t y2 = L.is_round ? 160 : 120;
    int16_t y3 = L.is_round ? 200 : 160;

    lv_obj_t* l1 = lv_label_create(pair_group);
    lv_label_set_text(l1, "To pair");
    lv_obj_set_style_text_font(l1, L.bt_status_font, 0);
    lv_obj_set_style_text_color(l1, COL_TEXT, 0);
    lv_obj_align(l1, LV_ALIGN_TOP_MID, 0, y1);

    lv_obj_t* l2 = lv_label_create(pair_group);
    lv_label_set_text(l2, "hold the power button");
    lv_obj_set_style_text_font(l2, L.bt_device_font, 0);
    lv_obj_set_style_text_color(l2, COL_DIM, 0);
    lv_obj_align(l2, LV_ALIGN_TOP_MID, 0, y2);

    lv_obj_t* l3 = lv_label_create(pair_group);
    lv_label_set_text(l3, "for 3 seconds, then release");
    lv_obj_set_style_text_font(l3, L.bt_device_font, 0);
    lv_obj_set_style_text_color(l3, COL_DIM, 0);
    lv_obj_align(l3, LV_ALIGN_TOP_MID, 0, y3);

    lv_obj_add_flag(pair_group, LV_OBJ_FLAG_HIDDEN);  // ui_update_ble_status decides
}

// Idle "Zzz" screen — shown when the host is connected but no usage update has
// landed recently (token expired, daemon down, host asleep…). Full-screen, like
// the pairing hint, so we never render hours-old numbers as if they were live.
static void build_idle_group(lv_obj_t* parent) {
    idle_group = lv_obj_create(parent);
    lv_obj_set_size(idle_group, L.scr_w, L.scr_h - L.content_y);
    lv_obj_set_pos(idle_group, 0, L.content_y);
    lv_obj_set_style_bg_opa(idle_group, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(idle_group, 0, 0);
    lv_obj_set_style_pad_all(idle_group, 0, 0);
    lv_obj_clear_flag(idle_group, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(idle_group, LV_OBJ_FLAG_EVENT_BUBBLE);

    // A shrunk-down sleeping creature (reused claudepix "expression sleep" art)
    // sits between the header and the status line; the animated "Listening…"
    // status line carries the words, so no extra text is needed here.
    lv_obj_t* creature = creature_create(idle_group, "expression sleep", L.idle_px);
    if (creature) lv_obj_align(creature, LV_ALIGN_CENTER, 0, L.idle_offset_y);

    lv_obj_add_flag(idle_group, LV_OBJ_FLAG_HIDDEN);  // update_view_state decides
}

static void init_usage_screen(lv_obj_t* scr) {
    usage_container = lv_obj_create(scr);
    lv_obj_set_size(usage_container, L.scr_w, L.scr_h);
    lv_obj_set_pos(usage_container, 0, 0);
    lv_obj_set_style_bg_opa(usage_container, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(usage_container, 0, 0);
    lv_obj_set_style_pad_all(usage_container, 0, 0);
    lv_obj_clear_flag(usage_container, LV_OBJ_FLAG_SCROLLABLE);
    // No handler here: taps on the usage numbers are deliberately inert. Only the
    // media buttons and the center rotator react to touch.

    lbl_title = lv_label_create(usage_container);
    lv_label_set_text(lbl_title, "Usage");
    lv_obj_set_style_text_color(lbl_title, COL_TEXT, 0);
    if (L.is_round) {
        // Round header has room for the battery meter or a title, not both —
        // the meter wins. Kept alive (not destroyed) so the clock-text code in
        // ui_tick_anim() still has a valid target; it just never renders.
        lv_obj_set_style_text_font(lbl_title, L.round_title_font, 0);
        lv_obj_align(lbl_title, LV_ALIGN_TOP_MID, 0, 10);
        lv_obj_add_flag(lbl_title, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_style_text_font(lbl_title, &font_tiempos_56, 0);
        lv_obj_align(lbl_title, LV_ALIGN_TOP_MID, 16, L.title_y);
        // Kept alive (not destroyed) for the same reason as the round case
        // above — ui_tick_anim()'s clock-text code always has a valid target
        // — just hidden so the whole header band is free for the panels.
        if (L.minimal_header) lv_obj_add_flag(lbl_title, LV_OBJ_FLAG_HIDDEN);
    }

    // Usage panels (shown when connected) live in a transparent full-size group
    // so they can be toggled against the pairing hint as one unit.
    usage_group = lv_obj_create(usage_container);
    lv_obj_set_size(usage_group, L.scr_w, L.scr_h);
    lv_obj_set_pos(usage_group, 0, 0);
    lv_obj_set_style_bg_opa(usage_group, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(usage_group, 0, 0);
    lv_obj_set_style_pad_all(usage_group, 0, 0);
    lv_obj_clear_flag(usage_group, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(usage_group, LV_OBJ_FLAG_EVENT_BUBBLE);

    if (L.is_round) {
        // Top semicircle (9 o'clock -> 12 o'clock -> 3 o'clock) = current.
        panel_session = make_usage_gauge_round(usage_group, 180, 360,
                         /*caption*/ -86, /*pct*/ -58, /*reset*/ -34, "Current",
                         &lbl_session_pct, &lbl_session_label, &lbl_session_reset);
        bar_session = panel_session;

        // Enterprise-only overlays — hidden until enterprise data arrives. Parented
        // to usage_group (not the arc) and pinned to the same slot as the reset/
        // caption labels they stand in for.
        lbl_session_pct_sym = lv_label_create(usage_group);
        lv_label_set_text(lbl_session_pct_sym, "%");
        lv_obj_set_style_text_font(lbl_session_pct_sym, &font_styrene_16, 0);
        lv_obj_set_style_text_color(lbl_session_pct_sym, COL_TEXT, 0);
        lv_obj_add_flag(lbl_session_pct_sym, LV_OBJ_FLAG_HIDDEN);

        lbl_spending_desc = lv_label_create(usage_group);
        lv_label_set_text(lbl_spending_desc, "of your monthly budget");
        lv_obj_set_style_text_font(lbl_spending_desc, L.round_sub_font, 0);
        lv_obj_set_style_text_color(lbl_spending_desc, COL_DIM, 0);
        lv_obj_align(lbl_spending_desc, LV_ALIGN_CENTER, 0, -14);
        lv_obj_add_flag(lbl_spending_desc, LV_OBJ_FLAG_HIDDEN);

        lbl_spending_status = lv_label_create(usage_group);
        lv_label_set_text(lbl_spending_status, "");
        lv_obj_set_style_text_font(lbl_spending_status, L.round_sub_font, 0);
        lv_obj_align(lbl_spending_status, LV_ALIGN_CENTER, 0, 4);
        lv_obj_add_flag(lbl_spending_status, LV_OBJ_FLAG_HIDDEN);

        // Bottom semicircle (3 o'clock -> 6 o'clock -> 9 o'clock) = weekly.
        panel_weekly = make_usage_gauge_round(usage_group, 0, 180,
                         /*caption*/ 86, /*pct*/ 58, /*reset*/ 34, "Weekly",
                         &lbl_weekly_pct, &lbl_weekly_label, &lbl_weekly_reset);
        bar_weekly = panel_weekly;

        // Two dividers (not one) flanking the center gap, created last so they
        // draw on top of both arcs. The gap between them houses the animated
        // status line (see below) instead of the two gauges reading as one blob.
        const int16_t rule_ys[2] = {-18, 18};
        for (int16_t rule_y : rule_ys) {
            lv_obj_t* divider = lv_obj_create(usage_group);
            lv_obj_set_size(divider, 2 * L.round_r_out, 3);
            lv_obj_set_pos(divider, L.round_cx - L.round_r_out, L.round_cy + rule_y - 1);
            lv_obj_set_style_bg_color(divider, COL_DIM, 0);
            lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(divider, 0, 0);
            lv_obj_set_style_radius(divider, 0, 0);
            lv_obj_clear_flag(divider, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_clear_flag(divider, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(divider, LV_OBJ_FLAG_EVENT_BUBBLE);
        }
    } else if (L.combined_layout) {
        // Current + Weekly + pomodoro all in one panel — see
        // make_combined_usage_panel(). panel_session/panel_weekly both point
        // at the same object so the show/hide calls in ui_update() (written
        // for the two-separate-panels layout) stay harmless no-ops here.
        panel_session = make_combined_usage_panel(usage_group, L.content_y, L.combined_panel_h);
        panel_weekly = panel_session;

        // No center rotator on combined-layout boards: the pomodoro timer
        // already occupies the one bit of prime real estate a rotator would
        // want, and neither board that sets combined_layout clears the 240px
        // slack build_ticker_panel needs anyway (L.ticker_h stays 0).
    } else {
        panel_session = make_usage_panel(usage_group, L.content_y, "Current",
                         &lbl_session_pct, &lbl_session_label,
                         &bar_session, &lbl_session_reset);

        // Enterprise-only overlays inside panel_session — hidden until enterprise data arrives
        lbl_session_pct_sym = lv_label_create(panel_session);
        lv_label_set_text(lbl_session_pct_sym, "%");
        lv_obj_set_style_text_font(lbl_session_pct_sym, &font_styrene_28, 0);
        lv_obj_set_style_text_color(lbl_session_pct_sym, COL_TEXT, 0);
        lv_obj_add_flag(lbl_session_pct_sym, LV_OBJ_FLAG_HIDDEN);

        lbl_spending_desc = lv_label_create(panel_session);
        lv_label_set_text(lbl_spending_desc, "of your monthly budget");
        lv_obj_set_style_text_font(lbl_spending_desc, &font_styrene_28, 0);
        lv_obj_set_style_text_color(lbl_spending_desc, COL_DIM, 0);
        lv_obj_set_pos(lbl_spending_desc, 0, L.usage_reset_y);
        lv_obj_add_flag(lbl_spending_desc, LV_OBJ_FLAG_HIDDEN);

        lbl_spending_status = lv_label_create(panel_session);
        lv_label_set_text(lbl_spending_status, "");
        lv_obj_set_style_text_font(lbl_spending_status, &font_styrene_16, 0);
        lv_obj_set_pos(lbl_spending_status, 0, L.usage_reset_y + 20);
        lv_obj_add_flag(lbl_spending_status, LV_OBJ_FLAG_HIDDEN);

        panel_weekly = make_usage_panel(usage_group,
                         L.content_y + L.usage_panel_h + L.usage_panel_gap, "Weekly",
                         &lbl_weekly_pct, &lbl_weekly_label,
                         &bar_weekly, &lbl_weekly_reset);
    }

    // Center rotator, in usage_group (unlike the media bar below): its quotes are
    // only as fresh as the payload that carried them, so it belongs with the
    // numbers that go away when data goes stale. L.ticker_h stays 0 on round and
    // combined-layout boards (neither clears the slack it needs), so this is a
    // no-op there.
    if (L.ticker_h > 0) build_ticker_panel(usage_group);

    // Parented to usage_container, NOT usage_group: the media/volume controls have
    // nothing to do with usage data, but usage_group is hidden whenever data goes
    // stale — which made the buttons disappear behind the idle "Listening…" screen
    // exactly when you'd still want to change the volume. update_view_state() hides
    // this only when BLE is down (the pairing view), where presses can't work anyway.
    // Applies to the combined-layout branch too (S3-Touch-LCD-4's bottom half).
    if (board_caps().has_media_controls) build_control_bar(usage_container);

    // Recolor enabled so enterprise period box can color pace and reset separately
    lv_label_set_recolor(lbl_weekly_reset, true);

    build_pair_group(usage_container);
    build_idle_group(usage_container);

    // pair_group/idle_group are created after the control bar and are both full-width
    // panels covering everything below the header, so in LVGL's create-order z-stacking
    // they sit ON TOP of the bar and silently swallow every tap aimed at it. Lift the
    // bar back to the front so its buttons are actually hittable on the idle screen.
    if (control_bar) lv_obj_move_foreground(control_bar);

    // Status line — always visible on the usage view. Driven by ui_tick_anim().
    lbl_anim = lv_label_create(usage_container);
    lv_label_set_text(lbl_anim, "");
    lv_obj_set_style_text_color(lbl_anim, COL_ACCENT, 0);
    if (L.is_round) {
        // Small mono font (has the spinner glyphs; styrene doesn't). Dead center,
        // in the gap between the two divider rules — not at the bottom edge,
        // which the much-thicker ring/fill leaves almost no clearance against.
        lv_obj_set_style_text_font(lbl_anim, &font_mono_18, 0);
        lv_obj_align(lbl_anim, LV_ALIGN_CENTER, 0, 0);
    } else {
        lv_obj_set_style_text_font(lbl_anim, &font_mono_32, 0);
        lv_obj_align(lbl_anim, LV_ALIGN_BOTTOM_MID, 0, -15);
        // minimal_header boards drop the whimsical status line entirely — kept
        // alive (not destroyed) since ui_tick_anim() always writes through it,
        // same pattern as the hidden title/logo/battery above.
        if (L.minimal_header) lv_obj_add_flag(lbl_anim, LV_OBJ_FLAG_HIDDEN);
    }

}

// ======== Public API ========

void ui_init(void) {
    compute_layout(board_caps());

    lv_obj_t* scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, COL_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    if (L.small_icons) init_icon_dsc_rgb565a8(&logo_dsc, LOGO_SMALL_WIDTH, LOGO_SMALL_HEIGHT, logo_small_data);
    else               init_icon_dsc_rgb565a8(&logo_dsc, LOGO_WIDTH, LOGO_HEIGHT, logo_data);
    init_battery_icons();
    if (board_caps().has_media_controls) init_control_bar_icons();

    init_usage_screen(scr);

    logo_img = lv_image_create(scr);
    lv_image_set_src(logo_img, &logo_dsc);
    if (L.is_round || L.minimal_header) {
        // No room for an 80px decorative logo in the round header — the
        // battery meter lives there instead (replacing the title text too).
        // minimal_header boards drop it outright for the same reason: every
        // pixel of the header band goes to the usage panels.
        lv_obj_add_flag(logo_img, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_pos(logo_img, L.margin, L.title_y - 10);
    }

    battery_img = lv_image_create(scr);
    lv_image_set_src(battery_img, &battery_dscs[0]);
    if (L.is_round) {
        // Dead-center top, where the title used to be. Scaled down to ~2/3 size
        // (LVGL zooms around the image's own center, so the logical 48x48 box
        // stays centered on round_cx even though the visible pixels shrink).
        // Hidden for now — the ring runs edge-to-edge and there's no header
        // band left for it — but positioned so it's ready to re-enable.
        lv_image_set_scale(battery_img, 171);
        lv_obj_set_pos(battery_img, L.round_cx - 24, 22);
        lv_obj_add_flag(battery_img, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_pos(battery_img, L.scr_w - 48 - L.margin, L.title_y);
        if (L.minimal_header) lv_obj_add_flag(battery_img, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_update(const UsageData* data) {
    if (!data->valid) return;
    last_data_ms = lv_tick_get();   // a valid usage update just landed → dot goes green
    data_received = true;

    if (data->clock_epoch > 0) {    // daemon supplied wall-clock time → drive the clock
        clock_base_epoch = data->clock_epoch;
        clock_base_ms = last_data_ms;
        clock_fmt = data->clock_fmt;
        clock_et_off_min = data->clock_et_off_min;
        clock_utc_off_min = data->clock_utc_off_min;
    } else if (clock_base_epoch != 0) {   // clock turned off daemon-side → revert title to "Usage"
        clock_base_epoch = 0;
        clock_last_min = -1;
        clock_et_off_min = clock_utc_off_min = 0;
        lv_label_set_text(lbl_title, "Usage");
    }

    // Market quotes for the center rotator. Copied wholesale (including a drop to
    // zero when the host stops sending them) so the card list always matches the
    // latest payload rather than accumulating stale symbols.
    ticker_quote_count = (data->quote_count < MAX_QUOTES) ? data->quote_count : MAX_QUOTES;
    for (int i = 0; i < ticker_quote_count; i++) ticker_quotes[i] = data->quotes[i];
    strlcpy(ticker_qod_text, data->qod_text, sizeof(ticker_qod_text));
    strlcpy(ticker_qod_author, data->qod_author, sizeof(ticker_qod_author));
    ticker_dirty = true;   // refresh the visible card in place if it's a quote

    int s_pct = (int)(data->session_pct + 0.5f);

    if (data->enterprise) {
        // Spending box: big number-only label + small "%" symbol + desc + pace
        lv_obj_set_style_text_font(lbl_session_pct, L.is_round ? L.round_pct_font : &font_tiempos_56, 0);
        lv_label_set_text(lbl_session_label, "Spending");
        lv_obj_add_flag(lbl_session_reset, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lbl_session_pct_sym, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lbl_spending_desc,   LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lbl_spending_status,   LV_OBJ_FLAG_HIDDEN);
        if (panel_weekly) lv_obj_clear_flag(panel_weekly, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_style_text_font(lbl_session_pct, L.is_round ? L.round_pct_font : &font_styrene_48, 0);
        lv_label_set_text(lbl_session_label, "Current");
        lv_obj_clear_flag(lbl_session_reset, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lbl_session_pct_sym, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lbl_spending_desc,   LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lbl_spending_status, LV_OBJ_FLAG_HIDDEN);
        if (panel_weekly) lv_obj_clear_flag(panel_weekly, LV_OBJ_FLAG_HIDDEN);
    }

    char buf[48];

    // Pace vars used in both enterprise blocks below
    const char* pace_text = "Under pace";
    lv_color_t  pace_color = COL_GREEN;
    const char* pace_hex   = "788c5d";   // matches THEME_GREEN
    if (data->session_pct > (float)data->time_pct + 15.0f) {
        pace_text = "Over pace";  pace_color = COL_RED;   pace_hex = "c0392b";
    } else if (data->session_pct > (float)data->time_pct - 15.0f) {
        pace_text = "On pace";    pace_color = COL_AMBER; pace_hex = "e8734a";  // == THEME_AMBER
    }

    if (data->enterprise) {
        lv_label_set_text_fmt(lbl_session_pct, "%d", s_pct);
        lv_obj_align_to(lbl_session_pct_sym, lbl_session_pct,
                        LV_ALIGN_OUT_RIGHT_TOP, 4, 12);
    } else {
        lv_label_set_text_fmt(lbl_session_pct, "%d%%", s_pct);
        format_reset_time(data->session_reset_mins, buf, sizeof(buf));
        lv_label_set_text(lbl_session_reset, buf);
    }

    set_gauge(bar_session, s_pct, pct_color(data->session_pct));

    if (data->enterprise) {
        // Period box: time % + dynamic pace color + "Resets <date>" label
        lv_label_set_text(lbl_weekly_label, "Period");
        lv_label_set_text_fmt(lbl_weekly_pct, "%d%%", data->time_pct);
        lv_color_t bar_pace = (data->session_pct <= (float)data->time_pct) ? COL_TEAL :
                              (data->session_pct <= (float)data->time_pct + 15.0f) ? COL_AMBER :
                              COL_RED;
        set_gauge(bar_weekly, data->time_pct, bar_pace);
        snprintf(buf, sizeof(buf), "#%s %s# - #faf9f5 Resets %s#",
                 pace_hex, pace_text, data->reset_date);
        lv_label_set_text(lbl_weekly_reset, buf);
    } else {
        int w_pct = (int)(data->weekly_pct + 0.5f);
        lv_label_set_text_fmt(lbl_weekly_pct, "%d%%", w_pct);
        set_gauge(bar_weekly, w_pct, pct_color(data->weekly_pct));
        format_reset_time(data->weekly_reset_mins, buf, sizeof(buf));
        lv_label_set_text(lbl_weekly_reset, buf);
    }
}

// Pick the usage-view sub-screen: pairing hint (BLE down), the idle "Zzz" screen
// (connected but data has gone stale), or the live usage panels. Only re-lays-out
// on an actual change. The animated status line stays visible everywhere — it
// reads "Listening…" on the idle screen, keeping it alive rather than frozen.
static void update_view_state(void) {
    if (!usage_group || !pair_group || !idle_group) return;
    int v;
    if (!s_ble_connected) {
        v = 0;  // pairing hint
    } else if (data_received && (lv_tick_get() - last_data_ms) < DATA_FRESH_MS) {
        v = 2;  // live usage
    } else {
        v = 1;  // idle / Zzz
    }
    if (v == view_state) return;
    view_state = v;
    lv_obj_add_flag(pair_group, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(idle_group, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(usage_group, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(v == 0 ? pair_group : v == 1 ? idle_group : usage_group,
                      LV_OBJ_FLAG_HIDDEN);
    // Media controls stay usable whenever there's a link (live usage OR idle/stale
    // data); only the pairing view hides them, since nothing can be sent with BLE down.
    if (control_bar) {
        if (v == 0) lv_obj_add_flag(control_bar, LV_OBJ_FLAG_HIDDEN);
        else        lv_obj_clear_flag(control_bar, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_tick_anim(void) {
    update_view_state();
    if (view_state == 1) creature_tick();   // animate the sleeping creature on the idle screen

    uint32_t now = lv_tick_get();

    ticker_tick(now);
    pomodoro_tick(now);

    // Title clock: once the daemon has sent wall-clock time, replace "Usage" with
    // the live time, advanced locally so it ticks every minute between payloads.
    // Skipped on boards with a center rotator — that panel already shows the time,
    // in a much bigger font, and the same clock twice on one screen reads as a bug.
    struct tm tmv;
    if (clock_base_epoch > 0 && !ticker_panel && clock_now(&tmv)) {
        if (tmv.tm_min != clock_last_min) {   // only rewrite the title when the minute changes
            clock_last_min = tmv.tm_min;
            char tbuf[12];
            if (clock_fmt == 12) {
                int h12 = tmv.tm_hour % 12;
                if (h12 == 0) h12 = 12;
                snprintf(tbuf, sizeof(tbuf), "%d:%02d %s", h12, tmv.tm_min,
                         tmv.tm_hour < 12 ? "AM" : "PM");
            } else {
                snprintf(tbuf, sizeof(tbuf), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
            }
            lv_label_set_text(lbl_title, tbuf);
        }
    }

    if (now - anim_msg_start >= ANIM_MSG_MS) {
        anim_msg_idx = (anim_msg_idx + 1) % ANIM_MSG_COUNT;
        anim_msg_start = now;
    }

    if (now - anim_last_ms < spinner_ms[anim_spinner_idx]) return;
    anim_last_ms = now;
    anim_phase = (anim_phase + 1) % SPINNER_PHASES;
    anim_spinner_idx = (anim_phase < SPINNER_COUNT) ? anim_phase
                                                    : (SPINNER_PHASES - anim_phase);

    // Status text by priority. Whimsical messages only when connected & settled.
    const char* text;
    if (!s_ble_connected) {
        text = "Waiting";              // advertising / waiting for a host connection
    } else if (view_state == 1) {      // idle — alternate so it reads as alive AND data-less
        text = (anim_msg_idx & 1) ? "No data" : "Listening";
    } else if (now - connected_at_ms < 5000) {
        text = "Connected";
    } else {
        text = anim_messages[anim_msg_idx];
    }

    // All states share the whimsical style: "<glyph> <Title-case word>…"
    static char buf[80];
    snprintf(buf, sizeof(buf), "%s %s\xE2\x80\xA6",
             spinner_frames[anim_spinner_idx], text);
    lv_label_set_text(lbl_anim, buf);
}

void ui_update_ble_status(ble_state_t state, const char* name, const char* mac) {
    (void)name; (void)mac;
    bool was_connected = s_ble_connected;
    s_ble_connected = (state == BLE_STATE_CONNECTED);

    if (s_ble_connected && !was_connected) connected_at_ms = lv_tick_get();
    // pair / idle / usage — picked from connection + data freshness.
    update_view_state();
}

void ui_update_battery(int percent, bool charging) {
    if (!battery_img) return;
    int idx;
    if (charging) {
        idx = 4;
    } else if (percent < 0) {
        idx = 0;
    } else if (percent <= 10) {
        idx = 0;
    } else if (percent <= 35) {
        idx = 1;
    } else if (percent <= 75) {
        idx = 2;
    } else {
        idx = 3;
    }
    lv_image_set_src(battery_img, &battery_dscs[idx]);
}
