/* Included by fm1-base after the platform, gfx and touch drivers. */
#include "engine.h"
#include "fastmath.h"
#include "prisme_splash.c"

/* Screens. FX has two sections (PD / FILTER), GLO five (play, sound,
 * bend, MIDI, read-only diagnostic), all reachable with SELECT. */
enum { S_HOME, S_EDIT, S_PD, S_FILTER, S_ENV, S_LFO, S_G_PLAY, S_G_SOUND, S_G_BEND, S_G_MIDI, S_G_DSP, N_SCREENS };
static const uint8_t glo_order[5] = {S_G_PLAY, S_G_SOUND, S_G_BEND, S_G_MIDI, S_G_DSP};
static const uint8_t glo_sound_g[4] = {FILTER_MODEL, ENV_MODE, SPREAD, BEND_RANGE};
static const uint8_t home_params[4] = {INDEX, AMOUNT, MIX, RATIO};
static const uint8_t edit_params[6] = {RATIO, FINE, MIX, PM_SRC, INDEX, PM_MOD};
static const uint8_t pd_params[5] = {AMOUNT, DEPTH, PD_SRC, WAVE_A, WAVE_B};
static const uint8_t env_params[4] = {ATTACK, DECAY, SUSTAIN, RELEASE};
static const uint8_t lfo_params[3] = {RATE, SHAPE, RESET};
static const char *const patches[] = {"GLASS", "FLINT", "MIST", "SINE"};
static const char *const sources[] = {"OFF",  "OSC1", "OSC2", "OSC3", "OSC4", "E1", "E2", "E3", "E4", "L1",
                                      "L2",   "L3",   "L4",   "VEL",  "KEY",  "X1", "X2", "X3", "X4"};
static const char *const bends[] = {"SAW", "SQR", "IMP", "2P", "HALF", "SAME"};
static const char *const waves[] = {"SIN", "TRI", "SAW", "SQR"};
static Bank bank;
static struct {
    int screen, row[N_SCREENS], focus, octave, slot, dirty, source, sel_used, sel_prev;
    int fx_last, glo_last, announce;
    int prev_id[4], direction[4], lastslot[4];
    uint32_t when[4], btn, keys, message_at, refreshed;
    char message[24];
    unsigned redraw, voices, volume, vol_at;
} pr_ui;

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

enum { HEADER = 1, TITLE = 2, GRAPH = 4, CAPTION = 8, DIAL = 16, ALL = 255 };
#define BIT(x) (1u << (x))
#define CURRENT (bank.slot[pr_ui.slot])

/* The main loop is the only publisher. The audio IRQ can preempt it,
   never the reverse. Publish a complete preset and bank CC map together. */
typedef struct {
    Patch patch;
    uint8_t extcc[4];
} Snapshot;
static Snapshot mailbox[2];
static volatile uint32_t revision;
static uint32_t applied;
static int bank_migrated;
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
        engine_set(&m->patch);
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
    uint8_t raw[sizeof(Bank) > sizeof(BankV1) ? sizeof(Bank) : sizeof(BankV1)];
    int size = plat_store_size(OBJ_BANK);
    if (size <= 0 || size > (int)sizeof raw) {
        bank_defaults(&bank);
        return 0;
    }
    int n = plat_store_load(OBJ_BANK, raw, sizeof raw);
    if (n != size) {
        bank_defaults(&bank);
        return 0;
    }
    int kind = bank_decode(&bank, raw, (uint32_t)n);
    if (!kind)
        bank_defaults(&bank);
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
    pr_ui = (__typeof__(pr_ui)){0};
    pr_ui.glo_last = S_G_PLAY;
    revision = applied = gates = prev_gates = audition = prev_audition = peak_ticks = voice_count = 0;
    midi_note_seq = pr_input_seq = 0;
    bank_migrated = load_bank() == 2;
    engine_init(&CURRENT);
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
typedef enum { IT_NONE, IT_V, IT_G, IT_BEND, IT_EXTCC, IT_DIAG } ItemKind;
typedef struct {
    int kind, idx, col;
} Item;
static Item item_none(void) { return (Item){IT_NONE, 0, 0}; }
static Item item_v(int p, int c) { return (Item){IT_V, p, c}; }
static Item item_g(int g) { return (Item){IT_G, g, 0}; }
static Item item_bend(int c) { return (Item){IT_BEND, BEND_TARGETS, c}; }
static Item item_extcc(int c) { return (Item){IT_EXTCC, 0, c}; }
static Item item_diag(int c) { return (Item){IT_DIAG, 0, c}; }
static int item_uid(Item it) { return ((it.kind * 32 + it.idx + 1) << 2) | (it.col & 3); }

static int screen_is_mixed(int s) { return s == S_G_PLAY || s == S_G_SOUND; }
static int screen_is_glo(int s) { return s >= S_G_PLAY && s <= S_G_DSP; }
static int screen_is_fx(int s) { return s == S_PD || s == S_FILTER; }

static int row_count(int s)
{
    switch (s) {
    case S_HOME:
    case S_ENV:
    case S_G_PLAY:
    case S_G_SOUND:
        return 4;
    case S_EDIT:
        return 6;
    case S_PD:
        return 5;
    case S_FILTER:
    case S_LFO:
        return 3;
    default:
        return 1;
    }
}
static int row_param(int s, int row)
{
    switch (s) {
    case S_HOME:
        return home_params[row];
    case S_EDIT:
        return edit_params[row];
    case S_PD:
        return pd_params[row];
    case S_ENV:
        return env_params[row];
    case S_LFO:
        return lfo_params[row];
    default:
        return INDEX;
    }
}
static int glo_col_g(int s, int col)
{
    return s == S_G_PLAY ? PLAY_MODE + col : glo_sound_g[col & 3];
}
static int has_shortcut(int s, int row)
{
    if (s == S_HOME)
        return row == 0 || row == 1;
    if (s == S_EDIT)
        return row == 4 || row == 5;
    if (s == S_PD)
        return row == 0 || row == 1;
    if (s == S_FILTER)
        return row == 1;
    return 0;
}
static int shortcut_active(void)
{
    int s = pr_ui.screen, row = pr_ui.row[s];
    return has_shortcut(s, row) && (pr_ui.source || (pr_ui.btn & BIT(B_SEL)));
}
static Item plain_item(int s, int row, int col)
{
    if (screen_is_mixed(s)) {
        Item it = item_g(glo_col_g(s, col));
        it.col = col;
        return it;
    }
    if (s == S_HOME || s == S_EDIT || s == S_PD || s == S_ENV || s == S_LFO)
        return item_v(row_param(s, row), col);
    if (s == S_FILTER) {
        if (row == 0) {
            static const uint8_t fg[4] = {CUTOFF, RESONANCE, DRIVE, FILTER_ON};
            Item it = item_g(fg[col & 3]);
            it.col = col;
            return it;
        }
        if (row == 1) {
            Item it = item_g(CUT1_DEPTH + col);
            it.col = col;
            return it;
        }
        Item it = item_g(CUT1_SRC + col);
        it.col = col;
        return it;
    }
    if (s == S_G_BEND)
        return item_bend(col);
    if (s == S_G_MIDI)
        return item_extcc(col);
    if (s == S_G_DSP)
        return item_diag(col);
    return item_none();
}
static Item shortcut_item(int s, int row, int col)
{
    if (s == S_HOME && row == 0)
        return item_v(PM_SRC, col);
    if (s == S_HOME && row == 1)
        return item_v(PD_SRC, col);
    if (s == S_EDIT && row == 4)
        return item_v(PM_SRC, col);
    if (s == S_EDIT && row == 5)
        return item_v(PM_MOD_SRC, col);
    if (s == S_PD && (row == 0 || row == 1))
        return item_v(PD_SRC, col);
    if (s == S_FILTER && row == 1) {
        Item it = item_g(CUT1_SRC + col);
        it.col = col;
        return it;
    }
    return item_none();
}
static Item cell_item(int col)
{
    int s = pr_ui.screen, row = pr_ui.row[s];
    if (shortcut_active())
        return shortcut_item(s, row, col);
    return plain_item(s, row, col);
}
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
        return CURRENT.v[it.idx][it.col];
    case IT_G:
        return CURRENT.g[it.idx];
    case IT_BEND:
        return (CURRENT.g[BEND_TARGETS] >> it.col) & 1;
    case IT_EXTCC:
        return bank.extcc[it.col];
    case IT_DIAG:
        return diag_value(it.col);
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
    } else {
        *lo = 0;
        *hi = 0;
    }
}
static int item_readonly(Item it) { return it.kind == IT_DIAG; }
static int item_enabled(Item it)
{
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
    return (it.kind == IT_V && it.idx == PM_MOD_SRC) ||
           (it.kind == IT_G && it.idx >= CUT1_SRC && it.idx <= CUT4_SRC);
}
static int item_discrete(Item it)
{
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
    if (it.kind == IT_V)
        CURRENT.v[it.idx][it.col] = (int8_t)x;
    else if (it.kind == IT_G)
        CURRENT.g[it.idx] = (int8_t)x;
    else if (it.kind == IT_BEND) {
        int m = CURRENT.g[BEND_TARGETS];
        if (x)
            m |= 1 << it.col;
        else
            m &= ~(1 << it.col);
        CURRENT.g[BEND_TARGETS] = (int8_t)m;
    } else if (it.kind == IT_EXTCC)
        bank.extcc[it.col] = (uint8_t)x;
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
    pr_ui.source = 0;
    if (screen_is_fx(s))
        pr_ui.fx_last = s == S_FILTER;
    if (screen_is_glo(s))
        pr_ui.glo_last = s;
    pr_ui.redraw = ALL;
    pr_ui.announce = 1;
}
#ifdef PLAT_HOST
static uint32_t host_lit, host_dim;
#endif
static int family_key(int s)
{
    switch (s) {
    case S_HOME:
        return B_HOME;
    case S_EDIT:
        return B_EDIT;
    case S_PD:
    case S_FILTER:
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
    pr_ui.source = 0;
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
    Item it;
    if (screen_is_mixed(s))
        it = plain_item(s, row, i);
    else if (shortcut_active())
        it = shortcut_item(s, row, i);
    else
        it = plain_item(s, row, i);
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
        if (screen_is_mixed(s))
            mask = ALL;
    }
    pr_ui.redraw |= mask;
}
static void pr_input(void)
{
    int gesture = 0;
    touch_poll();
    uint32_t keys = touch_keys(), btn = plat_buttons(), down = btn & ~pr_ui.btn, up = pr_ui.btn & ~btn;
    pr_ui.btn = btn;
    if (down || up)
        gesture = 1;
    if (down & BIT(B_OCTDN))
        pr_ui.octave = clamp(pr_ui.octave - 1, -3, 3);
    if (down & BIT(B_OCTUP))
        pr_ui.octave = clamp(pr_ui.octave + 1, -3, 3);
    if (down & (BIT(B_OCTDN) | BIT(B_OCTUP)))
        pr_ui.redraw |= HEADER;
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
    if (down & BIT(B_HOME)) {
        pr_ui.row[S_HOME] = 0;
        switch_screen(S_HOME);
    }
    if (down & BIT(B_EDIT))
        switch_screen(S_EDIT);
    if (down & BIT(B_ENV))
        switch_screen(S_ENV);
    if (down & BIT(B_LFO))
        switch_screen(S_LFO);
    if (down & BIT(B_FX)) {
        if (screen_is_fx(pr_ui.screen))
            switch_screen(pr_ui.screen == S_PD ? S_FILTER : S_PD);
        else
            switch_screen(pr_ui.fx_last ? S_FILTER : S_PD);
    }
    if ((down & BIT(B_GLO)) && !screen_is_glo(pr_ui.screen))
        switch_screen(pr_ui.glo_last);
    int shortcut_here = has_shortcut(pr_ui.screen, pr_ui.row[pr_ui.screen]);
    if (down & BIT(B_SEL)) {
        pr_ui.sel_used = 0;
        pr_ui.sel_prev = pr_ui.source;
        if (shortcut_here) {
            pr_ui.redraw = ALL;
            pr_ui.announce = 1;
        }
    }
    if ((up & BIT(B_SEL)) && shortcut_here) {
        if (!pr_ui.sel_used)
            pr_ui.source = !pr_ui.sel_prev;
        else
            pr_ui.source = pr_ui.sel_prev;
        pr_ui.redraw = ALL;
        pr_ui.announce = 1;
    }
    int d = plat_enc(EN_SELECT);
    if (d) {
        gesture = 1;
        select_move(d);
    }
    d = plat_enc(EN_ALGO);
    if (d) {
        gesture = 1;
        int old = pr_ui.focus, next = wrap_row(pr_ui.focus + d, 4);
        pr_ui.focus = next;
        pr_ui.announce = 1;
        pr_ui.redraw |= TITLE | GRAPH | CAPTION | (DIAL << old) | (DIAL << next);
    }
    d = plat_enc(EN_PRESET);
    if (d) {
        gesture = 1;
        pr_ui.slot = wrap_row(pr_ui.slot + d, 4);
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
    if (down & BIT(B_SAVE)) {
        if ((pr_ui.dirty || bank_migrated) && plat_store_save(OBJ_BANK, &bank, sizeof bank))
            app_say("SAVE", "ERROR");
        else {
            pr_ui.dirty = 0;
            bank_migrated = 0;
            app_say("BANK", "SAVED");
        }
    }
    uint32_t bright = btn | BIT(family_key(pr_ui.screen)) | (pr_ui.dirty ? BIT(B_SAVE) : 0u) |
                      ((pr_ui.source || (btn & BIT(B_SEL))) ? BIT(B_SEL) : 0u);
    uint32_t dim = BIT(B_HOME) | BIT(B_EDIT) | BIT(B_ENV) | BIT(B_LFO) | BIT(B_FX) | BIT(B_GLO);
    if (has_shortcut(pr_ui.screen, pr_ui.row[pr_ui.screen]))
        dim |= BIT(B_SEL);
#ifdef PLAT_HOST
    host_lit = bright;
    host_dim = dim;
#endif
    plat_lights(bright, keys, dim, 0, 1);
}
void app_input_only(void)
{
    pr_input();
    uint32_t now = plat_ms();
    if (splash_step(now) == SP_STEP_DONE)
        ui_present(now);   /* présentation unique (dessin, voix/volume, annonces) : redraw remis à 0 */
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
    else if (!strcmp(what, "fxlast"))
        *got = pr_ui.fx_last;
    else if (!strcmp(what, "glo"))
        *got = pr_ui.glo_last;
    else if (!strcmp(what, "cell0"))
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
    else if (!strcmp(what, "voices"))
        *got = voice_count;
    else if (!strcmp(what, "bankver"))
        *got = (int)bank.version;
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
        *got = revision != 0 && memcmp(&mailbox[revision & 1].patch, &CURRENT, sizeof(Patch)) == 0 &&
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
    if (strcmp(cmd, "setcc"))
        return 0;
    int i = atoi(a), v = atoi(b);
    if (i < 1 || i > 4 || v < 0 || v > 119) {
        printf("FAIL setcc %s %s: X1..X4 0..119\n", a, b);
        return 1;
    }
    bank.extcc[i - 1] = (uint8_t)v;
    pr_ui.dirty = 1;
    pr_ui.redraw |= HEADER;
    publish();
    printf("  ok setcc X%d = %d\n", i, v);
    return 1;
}
#endif
