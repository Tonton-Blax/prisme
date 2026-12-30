/* Included by fm1-base after the platform, gfx and touch drivers. */
#include "engine.h"
#include "fastmath.h"
#include "prisme_splash.c"

/* Lot 12 families. HOME opens Perform then SELECT walks PM Amount, Color, Level.
 * EDIT alternates OSC / PD sections; FX alternates Filter / Chorus / Plate sections.
 * GLO keeps its five pages. Numeric page IDs: ENV=4, LFO=5, GLO=6..10 preserved;
 * EDIT OSC=1, EDIT PD=2, Filter=3, Chorus=11, Plate=12. */
enum {
    S_HOME = 0, S_EDIT_OSC = 1, S_EDIT_PD = 2, S_FILTER = 3,
    S_ENV = 4, S_LFO = 5,
    S_G_PLAY = 6, S_G_SOUND = 7, S_G_BEND = 8, S_G_MIDI = 9, S_G_DSP = 10,
    S_FX_CHORUS = 11, S_FX_PLATE = 12, N_SCREENS = 13
};
static const uint8_t glo_order[5] = {S_G_PLAY, S_G_SOUND, S_G_BEND, S_G_MIDI, S_G_DSP};
static const uint8_t edit_order[2] = {S_EDIT_OSC, S_EDIT_PD};
static const uint8_t fx_order[3] = {S_FILTER, S_FX_CHORUS, S_FX_PLATE};
static const uint8_t glo_sound_g[4] = {FILTER_MODEL, ENV_MODE, SPREAD, BEND_RANGE};
static const uint8_t env_params[4] = {ATTACK, DECAY, SUSTAIN, RELEASE};
static const uint8_t lfo_params[3] = {RATE, SHAPE, RESET};
static const char *const sources[] = {"OFF",  "OSC1", "OSC2", "OSC3", "OSC4", "E1", "E2", "E3", "E4", "L1",
                                      "L2",   "L3",   "L4",   "VEL",  "KEY",  "X1", "X2", "X3", "X4"};
static const char *const bends[] = {"SAW", "SQR", "IMP", "2P", "HALF", "SAME"};
static const char *const waves[] = {"SIN", "TRI", "SAW", "SQR"};
static BankV4 bank;
static int bank_load_kind, bank_save_ok, bank_save_err;
#ifdef PLAT_HOST
/* Host-only one-shot partial SAVE failure injection: let `fail_at` io saves succeed, fail the next
 * one once and disarm (-1 disarms immediately). Never present in target or Web firmware. */
static int host_save_fail_at = -1;
static uint32_t host_lit, host_dim, host_btn_once;
static int host_btn_once_valid;
static int host_store_save(uint32_t obj, const void *src, uint32_t len)
{
    if (host_save_fail_at == 0) {
        host_save_fail_at = -1;
        return -7;
    }
    if (host_save_fail_at > 0)
        host_save_fail_at--;
    return plat_store_save(obj, src, len);
}
static const BankStoreIO bank_store_io = {plat_store_load, plat_store_size, plat_store_head, host_store_save};
#else
static const BankStoreIO bank_store_io = {plat_store_load, plat_store_size, plat_store_head, plat_store_save};
#endif
typedef struct {
    int screen, row[N_SCREENS], focus, octave, slot, dirty, source, sel_used, sel_prev;
    int fx_last, glo_last, announce; /* fx_last: FX section 0 Filter / 1 Chorus / 2 Plate */
    int prev_id[4], direction[4], lastslot[4];
    uint32_t when[4], btn, keys, message_at, refreshed;
    char message[24];
    unsigned redraw, voices, volume, vol_at;
    int sel_state;             /* latched SEL state of current row: 0 = VALUE/base */
    int edit_last;             /* last EDIT section 0 OSC / 1 PD (first access OSC) */
    int init_dialog;           /* 1 while the INITIALIZE confirmation window is open */
    int init_armed;            /* 1 after a SAVE release scan, for a fresh SEL press */
    int save_hold;             /* 1 while a SAVE press is tracked for short/long release */
    int sel_block;             /* swallow the SEL release after a modal confirm/cancel */
    uint32_t save_at;          /* SAVE press timestamp (ms) */
} PrUi;
static PrUi pr_ui;
_Static_assert(offsetof(PrUi, screen) == 0 && offsetof(PrUi, slot) == 64 &&
               offsetof(PrUi, dirty) == 68 && offsetof(PrUi, source) == 72 &&
               offsetof(PrUi, glo_last) == 88, "pr_ui RAM offsets read by benchmarks");
_Static_assert(offsetof(PrUi, sel_state) == 216 && offsetof(PrUi, edit_last) == 220,
               "pr_ui SEL state offsets read by benchmarks");

/* Splash « Signal » (lot 8B) : état distinct de pr_ui (offsets RAM des benchmarks
 * et de pr_bank préservés), jamais touché par le moteur audio ni l'écriture banque. */
static volatile uint32_t midi_note_seq;   /* note-ons MIDI consommés par app_render */
static uint32_t pr_input_seq;             /* gestes panneau/clavier dans pr_input */
enum { SPLASH_IDLE, SPLASH_RUN, SPLASH_DONE };
#define SPLASH_PERIOD_MS 62u              /* ~16 i/s (16,1 i/s), par temps écoulé */
#define SPLASH_END_MS 650u                /* HOME à 650 ms au plus du départ de l'animation */
enum { SP_STEP_NONE = 0, SP_STEP_RUN = 1, SP_STEP_DONE = 2 };
static volatile struct {
    uint32_t state;             /* SPLASH_IDLE / SPLASH_RUN / SPLASH_DONE (offset 0 en RAM) */
    uint32_t t0, prev_ms, last_draw;
    uint32_t gesture_seen, midi_seen;
    uint32_t starts, batches, band_draws;
} pr_sp;

static void pr_draw(unsigned mask);
static void ui_present(uint32_t now);
static int splash_step(uint32_t now);
static void init_target_label(char out[16]);

enum { HEADER = 1, TITLE = 2, GRAPH = 4, CAPTION = 8, DIAL = 16, ALL = 255 };
#define BIT(x) (1u << (x))
#define CURRENT (bank.group[(pr_ui.slot & (BANK_SLOTS - 1)) >> 4].p[pr_ui.slot & (GROUP_SLOTS - 1)])
_Static_assert(BANK_SLOTS == 128 && GROUP_SLOTS == 16 && sizeof(PatchV4) == 154, "128 x 16-slot v4 bank");

/* The main loop is the only publisher. The audio IRQ can preempt it,
   never the reverse. Publish a complete preset and bank CC map together. */
typedef struct {
    PatchV4 patch;
    uint8_t extcc[4];
} Snapshot;
_Static_assert(sizeof(Snapshot) == 158, "Snapshot holds one PatchV4 and extcc[4]");
_Static_assert(offsetof(BankV4, group[0].p[2]) == 16 + 2 * 154 && offsetof(BankV4, extcc) == 19944 &&
               offsetof(PatchV4, g) == 76 && offsetof(PatchV4, fx) == 121,
               "BankV4 offsets used by benchmark RAM probes");
static Snapshot mailbox[2];
static volatile uint32_t revision;
static uint32_t applied;
static void publish(void)
{
    uint32_t next = revision + 1;
    Snapshot *m = &mailbox[next & 1];
    m->patch = CURRENT;
    for (int i = 0; i < 4; i++)
        m->extcc[i] = bank.extcc[i];
    __asm__ volatile("" ::: "memory");
    revision = next;
}
static volatile uint32_t gates, audition, voice_count, peak_ticks;
static uint32_t prev_gates, prev_audition;
static uint8_t velocity[NKEYS], pitch[NKEYS];

static void midi_handle_packet(uint32_t pkt)
{
    uint32_t st = (pkt >> 8) & 0xFFu;
    if ((st & 0xF0u) == 0x90u && ((pkt >> 24) & 0x7Fu) != 0)
        midi_note_seq++;
    engine_midi(pkt);
}

void app_render(int32_t *lr, uint32_t n, uint32_t master)
{
    uint32_t start = plat_ticks24(), rev = revision, held = gates, a = audition;
    if (rev != applied) {
        Snapshot *m = &mailbox[rev & 1];
        engine_set_v4(&m->patch);
        engine_cc_map(m->extcc);
        applied = rev;
    }
    uint32_t changed = held ^ prev_gates;
    for (int k = 0; changed; k++, changed >>= 1)
        if (changed & 1)
            engine_note(k, pitch[k], held & BIT(k) ? velocity[k] : 0);
    prev_gates = held;
    if (a != prev_audition)
        engine_note(30, 57, a ? 96 : 0);
    prev_audition = a;
    uint32_t pkt;
    int port;
    for (int i = 0; i < 32 && plat_midi_in(&pkt, &port); i++)
        midi_handle_packet(pkt);
    engine_render(lr, n, master);
    voice_count = engine_count();
    uint32_t ticks = plat_ticks24() - start;
    if (ticks > peak_ticks)
        peak_ticks = ticks;
}
void app_panic(void)
{
    engine_stop();
}

static int load_bank(void)
{
    int kind = bank_v4_load_io(&bank, &bank_store_io);
    bank_load_kind = kind < 0 ? 0 : kind;
    return kind;
}
static int splash_band_y0;
static void splash_rect_cb(void *ctx, int x, int y, int w, int h, uint16_t col)
{
    (void)ctx;
    cv_rect(x, y - splash_band_y0, w, h, col);
}
static void splash_draw_bands(unsigned mask, uint32_t elapsed)
{
    prisme_splash_io io;
    io.rect = splash_rect_cb;
    io.ctx = 0;
    for (int b = 0; b < PRISME_SPLASH_BANDS; b++) {
        if (mask & (1u << b)) {
            int h = prisme_splash_band_height(b);
            splash_band_y0 = b * PRISME_SPLASH_BAND_H;
            cv_begin(240, (uint32_t)h, PRISME_C_SLATE);
            prisme_splash_band(&io, b, elapsed);
            cv_blit(0u, (uint32_t)splash_band_y0);
            pr_sp.band_draws++;
        }
    }
}

void app_splash(void)
{
    /* Premier écran statique avant app_init : aucun moteur, aucune banque, aucune attente.
     * Sur hôte comme sur cible, réinitialise l'état de cette mise sous tension. */
    pr_sp.state = SPLASH_IDLE;
    pr_sp.t0 = pr_sp.prev_ms = pr_sp.last_draw = 0;
    pr_sp.gesture_seen = pr_sp.midi_seen = 0;
    pr_sp.starts = pr_sp.batches = pr_sp.band_draws = 0;
    splash_draw_bands(PRISME_SPLASH_BANDS_ALL, 0);
    lcd_sync();
}

void app_init(void)
{
#ifdef PLAT_WEB
    /* wasi-libc initializes environ lazily on the first getenv() (plat_cpu2_run's host_env_n)
     * via WASI environ_sizes_get/environ_get; the browser worklet's minimal WASI stub returns 0
     * without writing those output pointers, which makes lazy environ init read stack garbage
     * and can abort. Bind a static empty environment before any getenv() on Web only. */
    static char *const prisme_web_empty_env[] = {0};
    extern char **environ;
    environ = (char **)prisme_web_empty_env;
#endif
    pr_ui = (__typeof__(pr_ui)){0};
    pr_ui.glo_last = S_G_PLAY;
    pr_ui.fx_last = 0;   /* first FX access = Filter */
    pr_ui.edit_last = 0; /* first EDIT access = OSC */
    revision = applied = gates = prev_gates = audition = prev_audition = peak_ticks = voice_count = 0;
    midi_note_seq = pr_input_seq = 0;
    bank_save_ok = bank_save_err = 0;
#ifdef PLAT_HOST
    host_save_fail_at = -1;
    host_btn_once_valid = 0;
#endif
    load_bank(); /* never writes flash; sets bank.dirty / bank.migrated / bank.degraded */
    pr_ui.dirty = bank.dirty;
    engine_init_v4(&CURRENT);
    engine_cc_map(bank.extcc);
#if FM1B_CPU2
    plat_cpu2_set(1);
#endif
}
void app_ui_init(void)
{
    touch_on(1);
    pr_ui.redraw = ALL;
    if (pr_sp.state == SPLASH_IDLE) {
        uint32_t now = plat_ms();
        pr_sp.t0 = now;
        pr_sp.gesture_seen = pr_input_seq;
        pr_sp.midi_seen = midi_note_seq;
        if (midi_note_seq != 0) {
            /* Note-on MIDI reçue entre app_init (IRQ actives) et app_ui_init : la voix est
             * déjà en cours ; ne pas lancer l'animation, afficher HOME tout de suite. */
            pr_sp.state = SPLASH_DONE;
            pr_ui.screen = S_HOME;
            pr_ui.redraw = ALL;
            ui_present(now);
            return;
        }
        pr_sp.state = SPLASH_RUN;
        pr_sp.last_draw = now;
        pr_sp.prev_ms = 0;
        pr_sp.starts++;
        pr_sp.batches++;
        /* Couvre aussi l'effacement noir que plat_host fait entre app_init et app_ui_init. */
        splash_draw_bands(PRISME_SPLASH_BANDS_ALL, 0);
    } else if (pr_sp.state == SPLASH_RUN) {
        /* Réinitialisation d'écran en cours d'animation : restitue l'instant courant sans rejouer. */
        uint32_t now = plat_ms(), elapsed = now - pr_sp.t0;
        pr_sp.batches++;
        splash_draw_bands(PRISME_SPLASH_BANDS_ALL, elapsed);
        pr_sp.prev_ms = elapsed;
        pr_sp.last_draw = now;
    }
    /* SPLASH_DONE : jamais de reprise (HOME, preset rappelé, reset d'affichage). */
}

static void pr_copy(char *out, const char *s, int max)
{
    for (int i = 0; i < max && s && *s; i++)
        *out++ = *s++;
    *out = 0;
}
void app_say(const char *a, const char *b)
{
    int j = 0;
    while (j < 20 && a && *a)
        pr_ui.message[j++] = *a++;
    if (b && *b)
        pr_ui.message[j++] = ' ';
    pr_copy(pr_ui.message + j, b, 22 - j);
    pr_ui.message_at = plat_ms();
    pr_ui.redraw |= HEADER;
    if (ann_on())
        ann_say(pr_ui.message, 0, ANN_NOW);
}
static int wrap_row(int v, int n)
{
    return (v % n + n) % n;
}

/* ------------------------------------------------------------- items --- */
/* One editable/displayed cell: a per-operator v[] parameter, a sound-wide
 * g[] setting, a bend target bit, a bank CC number or a read-only counter. */
typedef enum { IT_NONE, IT_V, IT_G, IT_BEND, IT_EXTCC, IT_DIAG, IT_FX, IT_MSRC, IT_MDEPTH,
               IT_ENV_VEL, IT_ENV_KEY, IT_AMP_VEL, IT_LFO_RSRC, IT_LFO_RDEPTH } ItemKind;
typedef struct {
    int kind, idx, col;
} Item;
static Item item_none(void) { return (Item){IT_NONE, 0, 0}; }
static Item item_v(int p, int c) { return (Item){IT_V, p, c}; }
static Item item_g(int g) { return (Item){IT_G, g, 0}; }
static Item item_bend(int c) { return (Item){IT_BEND, BEND_TARGETS, c}; }
static Item item_extcc(int c) { return (Item){IT_EXTCC, 0, c}; }
static Item item_diag(int c) { return (Item){IT_DIAG, 0, c}; }
static Item item_fx(int f, int c) { return (Item){IT_FX, f, c & 3}; }
static Item item_msrc(int r, int c) { return (Item){IT_MSRC, r, c & 3}; }
static Item item_mdepth(int r, int c) { return (Item){IT_MDEPTH, r, c & 3}; }
static Item item_env_vel(int c) { return (Item){IT_ENV_VEL, 0, c & 3}; }
static Item item_env_key(int c) { return (Item){IT_ENV_KEY, 0, c & 3}; }
static Item item_amp_vel(void) { return (Item){IT_AMP_VEL, 0, 0}; }
static Item item_lfo_rsrc(int c) { return (Item){IT_LFO_RSRC, 0, c & 3}; }
static Item item_lfo_rdepth(int c) { return (Item){IT_LFO_RDEPTH, 0, c & 3}; }
static int item_uid(Item it) { return ((it.kind * 32 + it.idx + 1) << 2) | (it.col & 3); }

static int screen_is_mixed(int s) { return s == S_G_PLAY || s == S_G_SOUND; }
static int screen_is_glo(int s) { return s >= S_G_PLAY && s <= S_G_DSP; }
static int screen_is_edit(int s) { return s == S_EDIT_OSC || s == S_EDIT_PD; }
static int screen_is_fx(int s) { return s == S_FILTER || s == S_FX_CHORUS || s == S_FX_PLATE; }
static int edit_section_of(int s) { return s == S_EDIT_PD ? 1 : 0; }
static int fx_section_of(int s) { return s == S_FX_CHORUS ? 1 : s == S_FX_PLATE ? 2 : 0; }

static int row_count(int s)
{
    switch (s) {
    case S_HOME:
    case S_EDIT_OSC:
    case S_ENV:
    case S_G_PLAY:
    case S_G_SOUND:
        return 4;
    case S_EDIT_PD:
    case S_LFO:
        return 3;
    default:
        return 1;
    }
}
static int glo_col_g(int s, int col)
{
    return s == S_G_PLAY ? PLAY_MODE + col : glo_sound_g[col & 3];
}

/* Number of cyclic SEL states on a row (0 = row has no SEL action). */
static int row_sel_states(int s, int row)
{
    if (s == S_HOME)
        return row == 1 ? 4 : row == 0 ? 0 : 3; /* Perform none, PM 4, Color 3, Level 3 */
    if (s == S_EDIT_OSC)
        return row == 3 ? 4 : 3;               /* Ratio/Fine/Level 3, PM Amount 4 */
    if (s == S_EDIT_PD)
        return row == 0 ? 3 : 0;               /* Color 3, Shape A/B none */
    if (s == S_FILTER)
        return 3;                              /* Base -> 4 sources -> 4 depths -> Base */
    if (s == S_ENV || s == S_G_PLAY)
        return 2;                              /* ADSR/Play <-> Response/Amp Velocity */
    if (s == S_LFO)
        return row == 0 ? 3 : 0;               /* Rate: Value -> Source -> Depth -> Value */
    return 0;
}
/* Rows where holding SEL from VALUE temporarily borrows SOURCE (not Filter base:
 * Filter base SEL explicitly cycles its three fixed states; SEL+K stays fine there). */
static int row_borrows_source(int s, int row)
{
    if (s == S_HOME)
        return row >= 1 && row <= 3;
    if (s == S_EDIT_OSC)
        return 1;
    if (s == S_EDIT_PD)
        return row == 0;
    if (s == S_LFO)
        return row == 0;                       /* SEL+K temporarily borrows Rate Source */
    return 0;
}
/* v3 route index 0 Ratio / 1 Fine / 2 Level on rows that expose v3 routes, else -1. */
static int row_route_kind(int s, int row)
{
    if (s == S_EDIT_OSC)
        return row <= 2 ? row : -1;
    if (s == S_HOME && row == 3)
        return MSRC_LEVEL;
    return -1;
}
static int is_pm_row(int s, int row)
{
    return (s == S_HOME && row == 1) || (s == S_EDIT_OSC && row == 3);
}
static int is_color_row(int s, int row)
{
    return (s == S_HOME && row == 2) || (s == S_EDIT_PD && row == 0);
}

/* Shared alias row item tables: HOME and EDIT call the exact same builders, so HOME
 * rows and EDIT rows alias values, routes and SEL sub-states without any copy. */
static Item pm_row_item(int st, int col)
{
    if (st == 1)
        return item_v(PM_SRC, col);
    if (st == 2)
        return item_v(PM_MOD_SRC, col); /* Index Control */
    if (st == 3)
        return item_v(PM_MOD, col);     /* Control Depth */
    return item_v(INDEX, col);          /* PM Amount value */
}
static Item level_row_item(int st, int col)
{
    if (st == 1)
        return item_msrc(MSRC_LEVEL, col);
    if (st == 2)
        return item_mdepth(MSRC_LEVEL, col);
    return item_v(MIX, col);
}
static Item color_row_item(int st, int col)
{
    if (st == 1)
        return item_v(PD_SRC, col);
    if (st == 2)
        return item_v(DEPTH, col);      /* PD Amount signed historical depth */
    return item_v(AMOUNT, col);         /* Color */
}
static Item ratio_row_item(int st, int col)
{
    if (st == 1)
        return item_msrc(MSRC_RATIO, col);
    if (st == 2)
        return item_mdepth(MSRC_RATIO, col);
    return item_v(RATIO, col);
}
static Item fine_row_item(int st, int col)
{
    if (st == 1)
        return item_msrc(MSRC_FINE, col);
    if (st == 2)
        return item_mdepth(MSRC_FINE, col);
    return item_v(FINE, col);
}

static int eff_sel_state(void)
{
    int s = pr_ui.screen, r = pr_ui.row[s];
    int st = pr_ui.sel_state;
    if (st == 0 && (pr_ui.btn & BIT(B_SEL)) && row_borrows_source(s, r))
        st = 1;
    int nst = row_sel_states(s, r);
    return (nst > 0 && st >= 0 && st < nst) ? st : 0;
}
static int response_subpage(int s)
{
    return (s == S_ENV || s == S_G_PLAY) && eff_sel_state() != 0;
}
static int focus_count(int s)
{
    if (!response_subpage(s))
        return 4;
    return s == S_ENV ? 2 : 1;
}
static int view_is_mixed(int s, int r, int st)
{
    if (screen_is_mixed(s))
        return 1;
    if (s == S_HOME && r == 0)
        return 1;
    if (s == S_FX_CHORUS || s == S_FX_PLATE)
        return 1;
    if (s == S_FILTER && st == 0)
        return 1;
    return 0;
}

static Item row_item(int s, int row, int st, int col)
{
    col &= 3;
    if (s == S_HOME) {
        if (row == 0) {
            if (col == 0) { Item it = item_g(CUTOFF); it.col = col; return it; }
            if (col == 1) { Item it = item_g(RESONANCE); it.col = col; return it; }
            if (col == 2) return item_fx(FX_CH_MIX, col);
            return item_fx(FX_PL_MIX, col);
        }
        if (row == 1)
            return pm_row_item(st, col);
        if (row == 2)
            return color_row_item(st, col);
        return level_row_item(st, col);
    }
    if (s == S_EDIT_OSC) {
        if (row == 0)
            return ratio_row_item(st, col);
        if (row == 1)
            return fine_row_item(st, col);
        if (row == 2)
            return level_row_item(st, col);
        return pm_row_item(st, col);
    }
    if (s == S_EDIT_PD) {
        if (row == 0)
            return color_row_item(st, col);
        return item_v(row == 1 ? WAVE_A : WAVE_B, col);
    }
    if (s == S_FILTER) {
        if (st == 1) {
            Item it = item_g(CUT1_SRC + col);
            it.col = col;
            return it;
        }
        if (st == 2) {
            Item it = item_g(CUT1_DEPTH + col);
            it.col = col;
            return it;
        }
        static const uint8_t fg[4] = {CUTOFF, RESONANCE, DRIVE, FILTER_ON};
        Item it = item_g(fg[col]);
        it.col = col;
        return it;
    }
    if (s == S_FX_CHORUS)
        return item_fx(FX_CH_RATE + col, col);
    if (s == S_FX_PLATE)
        return item_fx(FX_PL_SIZE + col, col);
    if (s == S_G_PLAY && st == 1)
        return col == 0 ? item_amp_vel() : item_none();
    if (s == S_ENV && st == 1) {
        if (col == 0)
            return item_env_vel(row);
        if (col == 1)
            return item_env_key(row);
        return item_none();
    }
    if (screen_is_mixed(s)) {
        Item it = item_g(glo_col_g(s, col));
        it.col = col;
        return it;
    }
    if (s == S_ENV) {
        /* ENV destination is the SELECT row (E1..E4), while the physical
         * column/focus chooses the phase. Keep those roles distinct in Item:
         * idx is the A/D/S/R parameter and col is the envelope written by
         * the generic item_raw/item_write accessors. */
        return item_v(env_params[col], row);
    }
    if (s == S_LFO) {
        if (row == 0 && st == 1)
            return item_lfo_rsrc(col);
        if (row == 0 && st == 2)
            return item_lfo_rdepth(col);
        return item_v(lfo_params[row], col);
    }
    if (s == S_G_BEND)
        return item_bend(col);
    if (s == S_G_MIDI)
        return item_extcc(col);
    if (s == S_G_DSP)
        return item_diag(col);
    return item_none();
}
static Item cell_item(int col) { return row_item(pr_ui.screen, pr_ui.row[pr_ui.screen], eff_sel_state(), col); }
static Item selected_item(void) { return cell_item(pr_ui.focus); }

static int diag_value(int col)
{
    switch (col) {
    case 0:
        return (int)plat_cpu_pct();
    case 1:
        return (int)(peak_ticks * 100u / 69660u);
    case 2:
        return (int)plat_xruns();
    default:
        return (int)pr_ui.volume;
    }
}
static int item_raw(Item it)
{
    switch (it.kind) {
    case IT_V:
        return CURRENT.v[it.idx][it.col & 3];
    case IT_G:
        return CURRENT.g[it.idx];
    case IT_BEND:
        return (CURRENT.g[BEND_TARGETS] >> (it.col & 3)) & 1;
    case IT_EXTCC:
        return bank.extcc[it.col & 3];
    case IT_DIAG:
        return diag_value(it.col);
    case IT_FX:
        return CURRENT.fx[it.idx];
    case IT_MSRC:
        return CURRENT.msrc[it.idx][it.col & 3];
    case IT_MDEPTH:
        return CURRENT.mdepth[it.idx][it.col & 3];
    case IT_ENV_VEL:
        return CURRENT.env_vel[it.col & 3];
    case IT_ENV_KEY:
        return CURRENT.env_key[it.col & 3];
    case IT_AMP_VEL:
        return CURRENT.amp_vel;
    case IT_LFO_RSRC:
        return CURRENT.lfo_rsrc[it.col & 3];
    case IT_LFO_RDEPTH:
        return CURRENT.lfo_rdepth[it.col & 3];
    default:
        return 0;
    }
}
static void item_range(Item it, int *lo, int *hi)
{
    if (it.kind == IT_V) {
        *lo = minimum[it.idx];
        *hi = maximum[it.idx];
    } else if (it.kind == IT_G) {
        *lo = gminimum[it.idx];
        *hi = gmaximum[it.idx];
    } else if (it.kind == IT_BEND) {
        *lo = 0;
        *hi = 1;
    } else if (it.kind == IT_EXTCC) {
        *lo = 0;
        *hi = 119;
    } else if (it.kind == IT_MSRC) {
        *lo = NONE;
        *hi = X4;
    } else if (it.kind == IT_MDEPTH) {
        int lim = it.idx == MSRC_RATIO ? 24 : 100;
        *lo = -lim;
        *hi = lim;
    } else if (it.kind == IT_FX || it.kind == IT_AMP_VEL) {
        *lo = 0;
        *hi = 100;
    } else if (it.kind == IT_ENV_VEL || it.kind == IT_ENV_KEY || it.kind == IT_LFO_RDEPTH) {
        *lo = -100;
        *hi = 100;
    } else if (it.kind == IT_LFO_RSRC) {
        *lo = NONE;
        *hi = X4;
    } else {
        *lo = 0;
        *hi = 0;
    }
}
static int item_readonly(Item it) { return it.kind == IT_DIAG; }
static int item_enabled(Item it)
{
    if (it.kind == IT_NONE)
        return 0;
    if (it.kind == IT_G) {
        if (it.idx == STEAL_MODE)
            return CURRENT.g[PLAY_MODE] == PLAY_POLY;
        if (it.idx == LEGATO || it.idx == GLIDE)
            return CURRENT.g[PLAY_MODE] == PLAY_MONO;
        if (it.idx == SPREAD)
            return CURRENT.g[PLAY_MODE] == PLAY_POLY;
    }
    return 1;
}
static int item_control_source(Item it)
{
    return it.kind == IT_MSRC || it.kind == IT_LFO_RSRC ||
           (it.kind == IT_V && it.idx == PM_MOD_SRC) ||
           (it.kind == IT_G && it.idx >= CUT1_SRC && it.idx <= CUT4_SRC);
}
static int item_discrete(Item it)
{
    if (it.kind == IT_MSRC || it.kind == IT_LFO_RSRC)
        return 1;
    if (it.kind == IT_MDEPTH || it.kind == IT_FX || it.kind == IT_ENV_VEL ||
        it.kind == IT_ENV_KEY || it.kind == IT_AMP_VEL || it.kind == IT_LFO_RDEPTH)
        return 0;
    if (it.kind == IT_V)
        return !(it.idx == INDEX || it.idx == AMOUNT || it.idx == DEPTH || it.idx == MIX || it.idx == FINE ||
                 it.idx == ATTACK || it.idx == DECAY || it.idx == SUSTAIN || it.idx == RELEASE ||
                 it.idx == RATE || it.idx == PM_MOD);
    if (it.kind == IT_G)
        return !(it.idx == CUTOFF || it.idx == RESONANCE || it.idx == DRIVE || it.idx == SPREAD ||
                 it.idx == GLIDE || (it.idx >= CUT1_DEPTH && it.idx <= CUT4_DEPTH));
    return 1; /* bend bits, bank CC numbers */
}
static const uint8_t control_choices[] = {NONE, E1, E2, E3, E4, L1, L2, L3, L4, VEL, KEY, X1, X2, X3, X4};
static int step_discrete(Item it, int old, int delta)
{
    int lo, hi;
    item_range(it, &lo, &hi);
    if (item_control_source(it)) {
        int n = (int)(sizeof control_choices / sizeof control_choices[0]), at = -1;
        for (int k = 0; k < n; k++)
            if (control_choices[k] == old)
                at = k;
        if (at < 0)
            at = 0;
        at = clamp(at + delta, 0, n - 1);
        return control_choices[at];
    }
    return clamp(old + delta, lo, hi);
}
static void item_write(Item it, int x)
{
    if (it.kind == IT_V) {
        CURRENT.v[it.idx][it.col & 3] = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_G) {
        CURRENT.g[it.idx] = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_BEND) {
        int m = CURRENT.g[BEND_TARGETS];
        if (x)
            m |= 1 << (it.col & 3);
        else
            m &= ~(1 << (it.col & 3));
        CURRENT.g[BEND_TARGETS] = (int8_t)m;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_EXTCC) {
        bank.extcc[it.col & 3] = (uint8_t)x;
        bank_v4_touch_cc(&bank);
    } else if (it.kind == IT_FX) {
        CURRENT.fx[it.idx] = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_MSRC) {
        CURRENT.msrc[it.idx][it.col & 3] = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_MDEPTH) {
        CURRENT.mdepth[it.idx][it.col & 3] = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_ENV_VEL) {
        CURRENT.env_vel[it.col & 3] = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_ENV_KEY) {
        CURRENT.env_key[it.col & 3] = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_AMP_VEL) {
        CURRENT.amp_vel = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_LFO_RSRC) {
        CURRENT.lfo_rsrc[it.col & 3] = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    } else if (it.kind == IT_LFO_RDEPTH) {
        CURRENT.lfo_rdepth[it.col & 3] = (int8_t)x;
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
    }
}
static int edit_step(int enc, Item it, int delta, int fine)
{
    int dir = delta > 0 ? 1 : -1, uid = item_uid(it), step = delta;
    uint32_t now = plat_ms();
    int discrete = item_discrete(it);
    if (!discrete && !fine && pr_ui.prev_id[enc] == uid && pr_ui.direction[enc] == dir &&
        pr_ui.lastslot[enc] == pr_ui.slot) {
        uint32_t elapsed = now - pr_ui.when[enc];
        if (elapsed < 30)
            step *= 5;
        else if (elapsed < 62)
            step *= 2;
    }
    pr_ui.lastslot[enc] = pr_ui.slot;
    pr_ui.direction[enc] = dir;
    pr_ui.prev_id[enc] = uid;
    pr_ui.when[enc] = now;
    int old = item_raw(it);
    if (discrete)
        return step_discrete(it, old, step);
    int lo, hi;
    item_range(it, &lo, &hi);
    int x = clamp(old + step, lo, hi);
    if (lo < 0 && old * x < 0)
        x = 0;
    return x;
}

static void switch_screen(int s)
{
    pr_ui.screen = s;
    pr_ui.sel_state = 0;
    pr_ui.source = 0;
    if ((pr_ui.btn & BIT(B_SEL)) != 0)
        pr_ui.sel_used = 1; /* row/section changed while SEL held: release must not step SEL */
    if (screen_is_fx(s))
        pr_ui.fx_last = fx_section_of(s);
    if (screen_is_edit(s))
        pr_ui.edit_last = edit_section_of(s);
    if (screen_is_glo(s))
        pr_ui.glo_last = s;
    pr_ui.redraw = ALL;
    pr_ui.announce = 1;
}

static int family_key(int s)
{
    switch (s) {
    case S_HOME:
        return B_HOME;
    case S_EDIT_OSC:
    case S_EDIT_PD:
        return B_EDIT;
    case S_FILTER:
    case S_FX_CHORUS:
    case S_FX_PLATE:
        return B_FX;
    case S_ENV:
        return B_ENV;
    case S_LFO:
        return B_LFO;
    default:
        return B_GLO;
    }
}
static void select_move(int d)
{
    if (!d)
        return;
    /* ENV SELECT changes E1..E4 without leaving Response. Other rows/pages
     * keep their existing VALUE reset semantics. */
    if (pr_ui.screen != S_ENV || pr_ui.sel_state == 0) {
        pr_ui.sel_state = 0;
        pr_ui.source = 0;
    }
    if ((pr_ui.btn & BIT(B_SEL)) != 0)
        pr_ui.sel_used = 1;
    if (screen_is_glo(pr_ui.screen)) {
        int k = 0;
        while (k < 4 && glo_order[k] != pr_ui.screen)
            k++;
        int ns = glo_order[wrap_row(k + d, 5)];
        pr_ui.screen = ns;
        pr_ui.glo_last = ns;
        pr_ui.redraw = ALL;
        pr_ui.announce = 1;
        return;
    }
    int dir = d > 0 ? 1 : -1, n = d < 0 ? -d : d;
    while (n--) {
        int s = pr_ui.screen, r = pr_ui.row[s], cnt = row_count(s);
        pr_ui.row[s] = wrap_row(r + dir, cnt);
        pr_ui.redraw = ALL;
        pr_ui.announce = 1;
    }
}
static void edit_dial(int i, int delta)
{
    int s = pr_ui.screen, row = pr_ui.row[s];
    int held = (pr_ui.btn & BIT(B_SEL)) != 0;
    if (held)
        pr_ui.sel_used = 1;
    Item it = cell_item(i);
    if (it.kind == IT_NONE)
        return; /* inactive K3/K4 (and K2..K4 on Amp Velocity) never take focus */
    int oldfocus = pr_ui.focus;
    pr_ui.focus = i;
    pr_ui.announce = 1;
    unsigned mask = TITLE | GRAPH | CAPTION | (DIAL << i) | (DIAL << oldfocus);
    if (item_readonly(it) || !item_enabled(it)) {
        pr_ui.redraw |= mask;
        return;
    }
    int old = item_raw(it), nv = edit_step(i, it, delta, held);
    if (nv != old) {
        item_write(it, nv);
        if (!pr_ui.dirty)
            pr_ui.redraw |= HEADER;
        pr_ui.dirty = 1;
        publish();
        if (view_is_mixed(s, row, eff_sel_state()))
            mask = ALL;
    }
    pr_ui.redraw |= mask;
}
static void pr_update_lights(uint32_t btn, uint32_t keys)
{
    int nst = row_sel_states(pr_ui.screen, pr_ui.row[pr_ui.screen]);
    uint32_t bright = btn | BIT(family_key(pr_ui.screen)) | (pr_ui.dirty ? BIT(B_SAVE) : 0u) |
                      ((pr_ui.sel_state || (btn & BIT(B_SEL))) ? BIT(B_SEL) : 0u);
    uint32_t dim = BIT(B_HOME) | BIT(B_EDIT) | BIT(B_ENV) | BIT(B_LFO) | BIT(B_FX) | BIT(B_GLO);
    if (nst)
        dim |= BIT(B_SEL);
#ifdef PLAT_HOST
    host_lit = bright;
    host_dim = dim;
#endif
    plat_lights(bright, keys, dim, 0, 1);
}

static void pr_save_bank(void)
{
    int rc = bank_v4_save_io(&bank, &bank_store_io);
    pr_ui.dirty = bank.dirty;
    if (rc < 0) {
        bank_save_err++;
        app_say("SAVE", "ERROR"); /* RAM edits, dirty and migrated flags kept for retry */
    } else {
        if (rc > 0)
            bank_save_ok++;
        app_say("BANK", "SAVED");
    }
}

static void pr_init_confirm(void)
{
    char target[16];
    init_target_label(target);
    patch_v4_defaults(&CURRENT);
    bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & (BANK_SLOTS - 1)) >> 4));
    pr_ui.dirty = bank.dirty;
    publish();
    app_say("INIT", target);
}

static void pr_input(void)
{
    int gesture = 0;
    touch_poll();
    uint32_t keys = touch_keys(), btn = plat_buttons();
#ifdef PLAT_HOST
    if (host_btn_once_valid) {
        btn = host_btn_once;
        host_btn_once_valid = 0;
    }
#endif
    uint32_t down = btn & ~pr_ui.btn, up = pr_ui.btn & ~btn;
    uint32_t now = plat_ms();
    pr_ui.btn = btn;
    if (down || up)
        gesture = 1;
    if (keys != pr_ui.keys) {
        gesture = 1;
        for (int k = 0; k < NKEYS; k++)
            if ((keys ^ pr_ui.keys) & BIT(k)) {
                int on = (keys & BIT(k)) != 0;
                if (on) {
                    pitch[k] = (uint8_t)(53 + k + 12 * pr_ui.octave);
                    velocity[k] = (uint8_t)touch_vel(k);
                }
                plat_midi_send((on ? 0x9009u : 0x8008u) | ((uint32_t)pitch[k] << 16) |
                                   (on ? (uint32_t)velocity[k] << 24 : 0u),
                               TO_USB);
            }
        pr_ui.keys = keys;
        __asm__ volatile("" ::: "memory");
        gates = keys;
    }
    audition = !!(btn & BIT(B_PLAY));
    /* Classify a tracked SAVE press by elapsed time, including its release front:
     * < 1500 ms writes on release; >= 1500 ms opens INITIALIZE and never writes,
     * even if the first scan reaching 1500 ms is the release scan. */
    int opened = 0;
    if (!pr_ui.init_dialog && pr_ui.save_hold) {
        uint32_t elapsed = now - pr_ui.save_at;
        if (elapsed >= 1500u) {
            pr_ui.save_hold = 0;
            pr_ui.init_dialog = 1;
            pr_ui.init_armed = 0; /* no SEL confirmation during the opening frame */
            if (btn & BIT(B_SEL))
                pr_ui.sel_block = 1; /* SEL already held must not confirm on release */
            pr_ui.redraw = ALL;
            pr_ui.announce = 1;
            gesture = 1;
            opened = 1;
        } else if (up & BIT(B_SAVE)) {
            pr_ui.save_hold = 0;
            pr_save_bank();
        }
    }
    if (pr_ui.init_dialog) {
        int nav = 0, save_now = (btn & BIT(B_SAVE)) != 0;
        /* Arm only on a scan after SAVE release and after the opening frame. */
        pr_ui.init_armed = (!opened && !save_now && !(up & BIT(B_SAVE))) ? 1 : 0;
        if (down & BIT(B_SAVE)) {
            /* Fresh SAVE cancels and is swallowed (no save on its release, no reopen). */
            pr_ui.init_dialog = 0;
            pr_ui.sel_block = (btn & BIT(B_SEL)) != 0;
            pr_ui.redraw = ALL;
            gesture = 1;
        } else if (pr_ui.init_armed && (down & BIT(B_SEL))) {
            /* Fresh SEL after SAVE release confirms once; its release must not cycle SEL. */
            pr_ui.init_dialog = 0;
            pr_ui.sel_block = 1;
            pr_ui.sel_used = 1;
            pr_ui.sel_prev = pr_ui.sel_state;
            pr_init_confirm();
            pr_ui.redraw = ALL;
            gesture = 1;
        } else {
            if (down & ~(BIT(B_SAVE) | BIT(B_SEL) | BIT(B_PLAY)))
                nav = 1;
            if (!nav) {
                int e;
                e = plat_enc(EN_SELECT);
                if (e) nav = 1;
                e = plat_enc(EN_ALGO);
                if (e) nav = 1;
                e = plat_enc(EN_PRESET);
                if (e) nav = 1;
                for (int i = 0; i < 4; i++) {
                    e = plat_enc(EN_K1 + i);
                    if (e) nav = 1;
                }
            }
            if (nav) {
                /* Navigation cancels without running the underlying command. */
                pr_ui.init_dialog = 0;
                pr_ui.sel_block = (btn & BIT(B_SEL)) != 0;
                pr_ui.redraw = ALL;
                gesture = 1;
            } else {
                if (down & BIT(B_SEL))
                    pr_ui.sel_block = 1; /* pressed while SAVE held or on opening/release front */
                if (pr_ui.sel_block && (up & BIT(B_SEL)))
                    pr_ui.sel_block = 0;
            }
        }
        if (gesture)
            pr_input_seq++;
        pr_update_lights(btn, keys);
        return;
    }
    if (down & BIT(B_SAVE)) {
        pr_ui.save_hold = 1;
        pr_ui.save_at = now;
    }
    if (down & BIT(B_OCTDN))
        pr_ui.octave = clamp(pr_ui.octave - 1, -3, 3);
    if (down & BIT(B_OCTUP))
        pr_ui.octave = clamp(pr_ui.octave + 1, -3, 3);
    if (down & (BIT(B_OCTDN) | BIT(B_OCTUP)))
        pr_ui.redraw |= HEADER;
    if (down & BIT(B_HOME)) {
        pr_ui.row[S_HOME] = 0;
        switch_screen(S_HOME);
    }
    if (down & BIT(B_EDIT)) {
        if (screen_is_edit(pr_ui.screen))
            switch_screen(edit_order[1 - (pr_ui.edit_last & 1)]);
        else
            switch_screen(edit_order[pr_ui.edit_last & 1]);
    }
    if (down & BIT(B_ENV))
        switch_screen(S_ENV);
    if (down & BIT(B_LFO))
        switch_screen(S_LFO);
    if (down & BIT(B_FX)) {
        if (screen_is_fx(pr_ui.screen))
            switch_screen(fx_order[(pr_ui.fx_last + 1) % 3]);
        else
            switch_screen(fx_order[pr_ui.fx_last % 3]);
    }
    if ((down & BIT(B_GLO)) && !screen_is_glo(pr_ui.screen))
        switch_screen(pr_ui.glo_last);

    int nst = row_sel_states(pr_ui.screen, pr_ui.row[pr_ui.screen]);
    if (pr_ui.sel_block) {
        if (up & BIT(B_SEL)) {
            pr_ui.sel_block = 0;
            pr_ui.redraw = ALL; /* clear any borrowed-source display from the held SEL */
        }
    } else {
        if (down & BIT(B_SEL)) {
            pr_ui.sel_used = 0;
            pr_ui.sel_prev = pr_ui.sel_state;
            if (nst) {
                pr_ui.redraw = ALL;
                pr_ui.announce = 1;
            }
        }
        if (up & BIT(B_SEL)) {
            if (nst) {
                int base = (pr_ui.sel_prev >= 0 && pr_ui.sel_prev < nst) ? pr_ui.sel_prev : 0;
                pr_ui.sel_state = pr_ui.sel_used ? base : (base + 1) % nst;
            }
            int fc = focus_count(pr_ui.screen);
            if (pr_ui.focus >= fc)
                pr_ui.focus = fc - 1;
            pr_ui.source = pr_ui.sel_state != 0;
            if (nst) {
                pr_ui.redraw = ALL;
                pr_ui.announce = 1;
            }
        }
    }
    int d = plat_enc(EN_SELECT);
    if (d) {
        gesture = 1;
        select_move(d);
    }
    d = plat_enc(EN_ALGO);
    if (d) {
        gesture = 1;
        int old = pr_ui.focus, next = wrap_row(pr_ui.focus + d, focus_count(pr_ui.screen));
        pr_ui.focus = next;
        pr_ui.announce = 1;
        pr_ui.redraw |= TITLE | GRAPH | CAPTION | (DIAL << old) | (DIAL << next);
    }
    d = plat_enc(EN_PRESET);
    if (d) {
        /* PRESETS unit step (+-1); SEL held + PRESETS jumps +-16 slots, never
         * triggering a SEL state step on release. */
        int sel_held = (btn & BIT(B_SEL)) != 0;
        gesture = 1;
        pr_ui.slot = wrap_row(pr_ui.slot + (sel_held ? d * 16 : d), BANK_SLOTS);
        if (sel_held)
            pr_ui.sel_used = 1;
        pr_ui.redraw = ALL;
        pr_ui.announce = 1;
        publish();
    }
    for (int i = 0; i < 4; i++) {
        d = plat_enc(EN_K1 + i);
        if (d) {
            gesture = 1;
            edit_dial(i, d);
        }
    }
    if (gesture)
        pr_input_seq++;
    pr_update_lights(btn, keys);
}
void app_input_only(void)
{
    pr_input();
    uint32_t now = plat_ms();
    if (splash_step(now) == SP_STEP_DONE)
        ui_present(now);   /* présentation unique (dessin, voix/volume, annonces) : redraw remis à 0 */
}
/* Fixed 8-byte space-padded preset name, trimmed of trailing spaces for display. */
static void preset_name8(char out[9])
{
    int len = 0;
    for (int i = 0; i < 8; i++) {
        char c = CURRENT.name[i];
        if (c < 0x20 || c > 0x7E)
            c = ' ';
        out[i] = c;
        if (c != ' ')
            len = i + 1;
    }
    out[len] = 0;
}

/* "001 GLASS" .. "128 INIT" (at most 12 chars + NUL) for English announcements. */
static void preset_label(char out[16])
{
    int n = (pr_ui.slot & (BANK_SLOTS - 1)) + 1;
    out[0] = (char)('0' + (n / 100) % 10);
    out[1] = (char)('0' + (n / 10) % 10);
    out[2] = (char)('0' + n % 10);
    out[3] = ' ';
    char nm[9];
    preset_name8(nm);
    int j = 0;
    while (nm[j] && 4 + j < 15) {
        out[4 + j] = nm[j];
        j++;
    }
    out[4 + j] = 0;
}

/* "001 INIT" .. "128 INIT" for the INITIALIZE window and its confirmation. */
static void init_target_label(char out[16])
{
    int n = (pr_ui.slot & (BANK_SLOTS - 1)) + 1;
    out[0] = (char)('0' + (n / 100) % 10);
    out[1] = (char)('0' + (n / 10) % 10);
    out[2] = (char)('0' + n % 10);
    out[3] = ' ';
    out[4] = 'I';
    out[5] = 'N';
    out[6] = 'I';
    out[7] = 'T';
    out[8] = 0;
}

#include "display.h"

/* Un seul appel après pr_input() par passage de boucle. Gère l'arrêt (interruption ou 650 ms)
 * et le redessin incrémental des seules bandes sales à ~16 i/s, sans rien bloquer. */
static int splash_step(uint32_t now)
{
    uint32_t elapsed, mask;
    if (pr_sp.state != SPLASH_RUN)
        return SP_STEP_NONE;
    elapsed = now - pr_sp.t0;
    if (pr_input_seq != pr_sp.gesture_seen || midi_note_seq != pr_sp.midi_seen || elapsed >= SPLASH_END_MS) {
        /* Le geste/note a déjà été traité par pr_input()/midi_handle_packet : conserver la
         * page demandée par le geste (HOME pour une note ou un bouton neutre). */
        pr_sp.state = SPLASH_DONE;
        pr_sp.gesture_seen = pr_input_seq;
        pr_sp.midi_seen = midi_note_seq;
        pr_ui.redraw = ALL;
        return SP_STEP_DONE;
    }
    if (now - pr_sp.last_draw >= SPLASH_PERIOD_MS) {
        mask = prisme_splash_dirty_bands(pr_sp.prev_ms, elapsed);
        splash_draw_bands(mask, elapsed);
        pr_sp.batches++;
        pr_sp.prev_ms = elapsed;
        pr_sp.last_draw = now;
    }
    return SP_STEP_RUN;
}

/* Chemin de présentation commun à app_frame et aux fins de splash sur passage input-only.
 * Consomme pr_ui.redraw (donc pas de second dessin complet à l'appel suivant), met à jour
 * voix/volume, conserve messages, annonces et ann_tick. */
static void ui_present(uint32_t now)
{
    uint32_t voices = voice_count, volume = (plat_master() * 100 + 2048) / 4096;
    if (pr_ui.message[0] && now - pr_ui.message_at > 1200) {
        pr_ui.message[0] = 0;
        pr_ui.redraw |= HEADER;
    }
    if (pr_ui.voices != voices) {
        pr_ui.voices = voices;
        pr_ui.redraw |= HEADER;
        if (pr_ui.screen == S_G_PLAY)
            pr_ui.redraw |= GRAPH;
    }
    if (volume != pr_ui.volume) {
        if (now > 700) {
            pr_ui.vol_at = now;
            pr_ui.redraw |= HEADER;
        }
        pr_ui.volume = volume;
        if (pr_ui.screen == S_G_DSP)
            pr_ui.redraw = ALL;
    }
    if (pr_ui.vol_at && now - pr_ui.vol_at > 700) {
        pr_ui.vol_at = 0;
        pr_ui.redraw |= HEADER;
    }
    if (pr_ui.screen == S_G_DSP && now - pr_ui.refreshed > 250) {
        pr_ui.redraw = ALL;
        pr_ui.refreshed = now;
    }
    int where = ann_on() && ann_where();
    if (ann_on() && (where || (pr_ui.announce && (pr_ui.redraw & TITLE)))) {
        char msg[120];
        if (pr_ui.init_dialog)
            announce_init_dialog(msg, sizeof msg);
        else
            announce_screen(msg, sizeof msg);
        ann_say(msg, 0, ANN_NOW);
    }
    pr_ui.announce = 0;
    if (pr_ui.redraw) {
        pr_draw(pr_ui.redraw);
        pr_ui.redraw = 0;
    }
    ann_tick(now);
}

void app_frame(void)
{
    pr_input();
    uint32_t now = plat_ms();
    if (splash_step(now) == SP_STEP_RUN) {
        ann_tick(now);
        return;
    }
    ui_present(now);
}
#ifdef PLAT_HOST
static int param_code(Item it)
{
    if (it.kind == IT_V)
        return it.idx;
    if (it.kind == IT_G)
        return 100 + it.idx;
    if (it.kind == IT_BEND)
        return 200;
    if (it.kind == IT_EXTCC)
        return 210 + it.col;
    if (it.kind == IT_DIAG)
        return 220 + it.col;
    if (it.kind == IT_FX)
        return 240 + it.idx;
    if (it.kind == IT_MSRC)
        return 250 + it.idx;
    if (it.kind == IT_MDEPTH)
        return 260 + it.idx;
    if (it.kind == IT_ENV_VEL)
        return 270 + it.col;
    if (it.kind == IT_ENV_KEY)
        return 280 + it.col;
    if (it.kind == IT_AMP_VEL)
        return 290;
    if (it.kind == IT_LFO_RSRC)
        return 300 + it.col;
    if (it.kind == IT_LFO_RDEPTH)
        return 310 + it.col;
    return -1;
}
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "page"))
        *got = pr_ui.screen;
    else if (!strcmp(what, "param"))
        *got = param_code(selected_item());
    else if (!strcmp(what, "row"))
        *got = pr_ui.row[pr_ui.screen];
    else if (!strcmp(what, "focus"))
        *got = pr_ui.focus;
    else if (!strcmp(what, "value"))
        *got = item_raw(selected_item());
    else if (!strcmp(what, "source"))
        *got = pr_ui.source;
    else if (!strcmp(what, "selstate"))
        *got = pr_ui.sel_state;
    else if (!strcmp(what, "seleff"))
        *got = eff_sel_state();
    else if (!strcmp(what, "selstates"))
        *got = row_sel_states(pr_ui.screen, pr_ui.row[pr_ui.screen]);
    else if (!strcmp(what, "editlast"))
        *got = pr_ui.edit_last;
    else if (!strcmp(what, "fxlast"))
        *got = pr_ui.fx_last;
    else if (!strcmp(what, "glo"))
        *got = pr_ui.glo_last;
    else if (!strncmp(what, "env", 3) && strlen(what) == 5 &&
             what[3] >= '1' && what[3] <= '4') {
        /* Host-only direct matrix probes: env1a..env4r, independently of the
         * current SELECT row and physical focus. */
        int phase;
        switch (what[4]) {
        case 'a': phase = 0; break;
        case 'd': phase = 1; break;
        case 's': phase = 2; break;
        case 'r': phase = 3; break;
        default: return 0;
        }
        *got = CURRENT.v[env_params[phase]][what[3] - '1'];
    } else if (!strcmp(what, "cell0"))
        *got = item_raw(cell_item(0));
    else if (!strcmp(what, "cell1"))
        *got = item_raw(cell_item(1));
    else if (!strcmp(what, "cell2"))
        *got = item_raw(cell_item(2));
    else if (!strcmp(what, "cell3"))
        *got = item_raw(cell_item(3));
    else if (!strcmp(what, "led_home"))
        *got = !!(host_lit & BIT(B_HOME));
    else if (!strcmp(what, "led_edit"))
        *got = !!(host_lit & BIT(B_EDIT));
    else if (!strcmp(what, "led_fx"))
        *got = !!(host_lit & BIT(B_FX));
    else if (!strcmp(what, "led_env"))
        *got = !!(host_lit & BIT(B_ENV));
    else if (!strcmp(what, "led_lfo"))
        *got = !!(host_lit & BIT(B_LFO));
    else if (!strcmp(what, "led_glo"))
        *got = !!(host_lit & BIT(B_GLO));
    else if (!strcmp(what, "led_sel"))
        *got = !!(host_lit & BIT(B_SEL));
    else if (!strcmp(what, "led_save"))
        *got = !!(host_lit & BIT(B_SAVE));
    else if (!strcmp(what, "dim_sel"))
        *got = !!(host_dim & BIT(B_SEL));
    else if (!strcmp(what, "slot"))
        *got = pr_ui.slot;
    else if (!strcmp(what, "dirty"))
        *got = pr_ui.dirty;
    else if (!strcmp(what, "initdialog"))
        *got = pr_ui.init_dialog;
    else if (!strcmp(what, "initarmed"))
        *got = pr_ui.init_armed;
    else if (!strcmp(what, "isinit")) {
        PatchV4 ref;
        patch_v4_defaults(&ref);
        *got = memcmp(&CURRENT, &ref, sizeof ref) == 0;
    }
    else if (!strcmp(what, "voices"))
        *got = voice_count;
    else if (!strcmp(what, "bankver"))
        *got = (int)BANK_VERSION_V4;
    else if (!strcmp(what, "ampvel"))
        *got = CURRENT.amp_vel;
    else if (!strncmp(what, "envvel", 6) && what[6] >= '1' && what[6] <= '4' && what[7] == '\0')
        *got = CURRENT.env_vel[what[6] - '1'];
    else if (!strncmp(what, "envkey", 6) && what[6] >= '1' && what[6] <= '4' && what[7] == '\0')
        *got = CURRENT.env_key[what[6] - '1'];
    else if (!strncmp(what, "lforatesrc", 10) && what[10] >= '1' && what[10] <= '4' && what[11] == '\0')
        *got = CURRENT.lfo_rsrc[what[10] - '1'];
    else if (!strncmp(what, "lforatedep", 10) && what[10] >= '1' && what[10] <= '4' && what[11] == '\0')
        *got = CURRENT.lfo_rdepth[what[10] - '1'];
    else if (!strcmp(what, "cc1"))
        *got = bank.extcc[0];
    else if (!strcmp(what, "cc2"))
        *got = bank.extcc[1];
    else if (!strcmp(what, "cc3"))
        *got = bank.extcc[2];
    else if (!strcmp(what, "cc4"))
        *got = bank.extcc[3];
    else if (!strcmp(what, "x1"))
        *got = engine_probe_x(0);
    else if (!strcmp(what, "x2"))
        *got = engine_probe_x(1);
    else if (!strcmp(what, "x3"))
        *got = engine_probe_x(2);
    else if (!strcmp(what, "x4"))
        *got = engine_probe_x(3);
    else if (!strcmp(what, "bend"))
        *got = engine_probe_bend();
    else if (!strcmp(what, "synced"))
        *got = revision == applied;
    else if (!strcmp(what, "snapshot"))
        *got = revision != 0 && memcmp(&mailbox[revision & 1].patch, &CURRENT, sizeof(PatchV4)) == 0 &&
               memcmp(mailbox[revision & 1].extcc, bank.extcc, 4) == 0;
    else if (!strcmp(what, "splash"))
        *got = pr_sp.state;
    else if (!strcmp(what, "splash_ms"))
        *got = (int)pr_sp.prev_ms;
    else if (!strcmp(what, "splash_starts"))
        *got = (int)pr_sp.starts;
    else if (!strcmp(what, "splash_bands"))
        *got = (int)pr_sp.band_draws;
    else if (!strcmp(what, "ui_redraw"))
        *got = (int)pr_ui.redraw;
    else if (!strcmp(what, "preset"))
        *got = (pr_ui.slot & (BANK_SLOTS - 1)) + 1;
    else if (!strcmp(what, "migrated"))
        *got = bank.migrated;
    else if (!strcmp(what, "degraded"))
        *got = bank.degraded;
    else if (!strcmp(what, "loadkind"))
        *got = bank_load_kind;
    else if (!strcmp(what, "active_set"))
        *got = bank.active_set;
    else if (!strcmp(what, "manifestgen"))
        *got = (int)(bank.manifest_gen & 0x7fffffffu);
    else if (!strcmp(what, "selused"))
        *got = pr_ui.sel_used;
    else if (!strcmp(what, "saves_ok"))
        *got = bank_save_ok;
    else if (!strcmp(what, "saves_fail"))
        *got = bank_save_err;
    else if (!strcmp(what, "name0"))
        *got = (unsigned char)CURRENT.name[0];
    else if (!strcmp(what, "patch3size"))
        *got = (int)sizeof(PatchV3);
    else if (!strcmp(what, "patch4size"))
        *got = (int)sizeof(PatchV4);
    else if (!strcmp(what, "bank4size"))
        *got = (int)sizeof(BankV4);
    else if (!strcmp(what, "groupobjsize") || !strcmp(what, "groupobj4size"))
        *got = (int)sizeof(GroupObjV4);
    else if (!strcmp(what, "groupdirty"))
        *got = (int)bank.group_dirty;
    else
        return 0;
    return 1;
}
int app_host_cmd(const char *cmd, const char *a, const char *b, const char *c, const char *d)
{
    (void)c;
    (void)d;
    if (!strcmp(cmd, "early_midi_boot")) {
        /* Test de régression du cas cible : app_splash -> app_init -> (IRQ actives : note-on
         * reçue et traitée par le chemin normal) -> effacement noir hôte -> app_ui_init. */
        app_splash();
        app_init();
        midi_handle_packet(0x09u | (0x90u << 8) | (0x3Cu << 16) | (0x64u << 24));
        lcd_fill(0, 0, 240, 240, 0);
        app_ui_init();
        printf("  ok early_midi_boot (note C4 reçue avant app_ui_init)\n");
        return 1;
    }
    if (!strcmp(cmd, "ui_reinit")) {
        /* Test hôte : la plateforme rappelle app_ui_init (restauration écran), avec ou sans
         * effacement noir du panneau. Ne réinitialise jamais app_init ni la banque. */
        if (!strcmp(a, "black"))
            lcd_fill(0, 0, 240, 240, 0);
        app_ui_init();
        printf("  ok ui_reinit %s\n", a);
        return 1;
    }
    if (!strcmp(cmd, "failsave")) {
        host_save_fail_at = atoi(a);
        if (host_save_fail_at < -1)
            host_save_fail_at = -1;
        printf("  ok failsave at %d\n", host_save_fail_at);
        return 1;
    }
    if (!strcmp(cmd, "setv4")) {
        /* Test-only writer for migration/storage coverage. ENV/Amp gestures are
         * tested in response.txt; LFO Rate UI arrives separately in P2.3.
         * setv4 FIELD COL VAL with FIELD ev|ek|ls|ld (COL 0..3) or av (Amp Velocity). */
        int v = atoi(b), x = atoi(c);
        if (!strcmp(a, "av") && v == 0) {
            if (x < 0 || x > 100) {
                printf("FAIL setv4 av range 0..100\n");
                return 1;
            }
            CURRENT.amp_vel = (int8_t)x;
        } else if (v >= 0 && v < 4) {
            if (!strcmp(a, "ev") && x >= -100 && x <= 100)
                CURRENT.env_vel[v] = (int8_t)x;
            else if (!strcmp(a, "ek") && x >= -100 && x <= 100)
                CURRENT.env_key[v] = (int8_t)x;
            else if (!strcmp(a, "ls") && (x == NONE || (x >= E1 && x <= X4)))
                CURRENT.lfo_rsrc[v] = (int8_t)x;
            else if (!strcmp(a, "ld") && x >= -100 && x <= 100)
                CURRENT.lfo_rdepth[v] = (int8_t)x;
            else {
                printf("FAIL setv4 domain %s %d %d\n", a, v, x);
                return 1;
            }
        } else {
            printf("FAIL setv4 field/col %s %d\n", a, v);
            return 1;
        }
        bank_v4_touch_group(&bank, (uint32_t)((pr_ui.slot & 127) >> 4));
        pr_ui.dirty = bank.dirty;
        pr_ui.redraw |= HEADER;
        publish();
        printf("  ok setv4 %s %d = %d\n", a, v, x);
        return 1;
    }
    if (!strcmp(cmd, "btnonce")) {
        host_btn_once = (uint32_t)strtoul(a, 0, 0);
        host_btn_once_valid = 1;
        printf("  ok btnonce %u\n", host_btn_once);
        return 1;
    }
    if (strcmp(cmd, "setcc"))
        return 0;
    int i = atoi(a), v = atoi(b);
    if (i < 1 || i > 4 || v < 0 || v > 119) {
        printf("FAIL setcc %s %s: X1..X4 0..119\n", a, b);
        return 1;
    }
    bank.extcc[i - 1] = (uint8_t)v;
    bank_v4_touch_cc(&bank);
    pr_ui.dirty = bank.dirty;
    pr_ui.redraw |= HEADER;
    publish();
    printf("  ok setcc X%d = %d\n", i, v);
    return 1;
}
#endif

#ifdef PLAT_HOST
/* Read-only test hooks for WASM/host verification of the production BankV4 RAM image. */
void *app_bank3_ram_ptr(void) { return (void *)&bank; }
uint32_t app_bank3_ram_size(void) { return (uint32_t)sizeof(BankV4); }
int app_bank3_load_kind(void) { return bank_load_kind; }
int app_test_slot_ui(void) { return (int)pr_ui.slot; }
int app_test_source_ui(void) { return (int)pr_ui.source; }
int app_test_voices_ui(void) { return (int)engine_count(); }
#endif
