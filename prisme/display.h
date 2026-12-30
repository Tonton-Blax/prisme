/* Private to app.c. Screen coordinates are local to each DMA strip. */
#define INK RGB(9, 13, 18)
#define LAYER RGB(23, 30, 39)
#define GRID RGB(44, 57, 70)
#define DISABLED RGB(96, 108, 120)
#define MUTE RGB(163, 180, 197)
#define PAPER RGB(244, 247, 252)
#define GOLD RGB(255, 176, 49)
#define TRACE RGB(93, 232, 208) /* #5DE8D0: trace and SEL source marker */
#define SEL_DEPTH RGB(196, 154, 255) /* #C49AFF: SEL depth marker */
#define SEL_SOURCE_DIM RGB(51, 128, 114) /* attenuated unfocused source */
#define SEL_DEPTH_DIM RGB(108, 85, 140) /* attenuated unfocused depth */
#define UI_FILTER_SPAN 8.491853096f
static const char *const op_labels[] = {"OSC1", "OSC2", "OSC3", "OSC4"};
static const char *const e_labels[] = {"E1", "E2", "E3", "E4"};
static const char *const l_labels[] = {"L1", "L2", "L3", "L4"};
static const char *const m_labels[] = {"M1", "M2", "M3", "M4"};
static const char *const x_labels[] = {"X1", "X2", "X3", "X4"};
static const char *const diag_labels[] = {"BLOCK", "PEAK", "XRUN", "MASTER"};
static const char *const stage_labels[] = {"A", "D", "S", "R"};
static const char *const env_phase_labels[] = {"ATTACK", "DECAY", "SUSTAIN", "RELEASE"};
static const char *const fx_labels[] = {
    "Chorus Rate", "Chorus Depth", "Chorus Width", "Chorus Mix",
    "Plate Size", "Plate Decay", "Plate Tone", "Plate Mix"
};
static const char *const fx_cell[] = {
    "CH RATE", "CH DEPTH", "CH WIDTH", "CH MIX",
    "PL SIZE", "PL DECAY", "PL TONE", "PL MIX"
};
static const char *const src_item_labels[] = {"Ratio Source", "Fine Source", "Level Source"};
static const char *const dep_item_labels[] = {"Ratio Depth", "Fine Depth", "Level Depth"};

static void txt_copy(char *d, const char *s)
{
    while (s && *s)
        *d++ = *s++;
    *d = 0;
}
static char *txt_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (s && *s)
        *d++ = *s++;
    *d = 0;
    return d;
}
static void number(char *out, int n, int sign, int decimals)
{
    char rev[12];
    int k = 0;
    if (n < 0) {
        *out++ = '-';
        n = -n;
    } else if (sign && n)
        *out++ = '+';
    do {
        rev[k++] = (char)('0' + n % 10);
        n /= 10;
    } while (n || k <= decimals);
    while (k) {
        if (k == decimals)
            *out++ = '.';
        *out++ = rev[--k];
    }
    *out = 0;
}
static void cc_text(char *dst, int cc)
{
    dst[0] = 'C';
    dst[1] = 'C';
    number(dst + 2, cc, 0, 0);
}
static const char *source_name(int x)
{
    return x >= 0 && x < SOURCES ? sources[x] : "OFF";
}
static int cutoff_hz(int x)
{
    x = clamp(x, 0, 100);
    return (int)(50.f * fm_exp2f(x * 0.01f * UI_FILTER_SPAN) + 0.5f);
}
static void freq_text(char *v, char *u, int hz)
{
    if (hz < 1000) {
        number(v, hz, 0, 0);
        txt_copy(u, "Hz");
    } else {
        number(v, (hz + 5) / 10, 0, 2);
        txt_copy(u, "kHz");
    }
}
static void duration_text(char *v, char *u, int ms)
{
    if (ms >= 1000) {
        number(v, (ms + 5) / 10, 0, 2);
        txt_copy(u, "s");
    } else {
        number(v, ms, 0, 0);
        txt_copy(u, "ms");
    }
}
static const char *screen_title(int s)
{
    switch (s) {
    case S_HOME:
        return "HOME";
    case S_EDIT_OSC:
        return "EDIT OSC";
    case S_EDIT_PD:
        return "EDIT PD";
    case S_FILTER:
        return "FX FILTER";
    case S_FX_CHORUS:
        return "FX CHORUS";
    case S_FX_PLATE:
        return "FX PLATE";
    case S_ENV:
        return "ENV";
    case S_LFO:
        return "LFO";
    case S_G_PLAY:
        return "GLO PLAY";
    case S_G_SOUND:
        return "GLO SOUND";
    case S_G_BEND:
        return "GLO BEND";
    case S_G_MIDI:
        return "GLO MIDI";
    default:
        return "GLO DSP";
    }
}
static const char *item_label(Item it)
{
    if (it.kind == IT_ENV_VEL)
        return "Velocity";
    if (it.kind == IT_ENV_KEY)
        return "Key Follow";
    if (it.kind == IT_AMP_VEL)
        return "Amp Velocity";
    if (it.kind == IT_LFO_RSRC)
        return "Rate Source";
    if (it.kind == IT_LFO_RDEPTH)
        return "Rate Depth";
    if (it.kind == IT_FX)
        return fx_labels[clamp(it.idx, 0, FX_PARAMS - 1)];
    if (it.kind == IT_MSRC)
        return src_item_labels[clamp(it.idx, 0, MSRC_ROWS - 1)];
    if (it.kind == IT_MDEPTH)
        return dep_item_labels[clamp(it.idx, 0, MSRC_ROWS - 1)];
    if (it.kind == IT_V) {
        switch (it.idx) {
        case INDEX:
            return "PM Amount";
        case PM_SRC:
            return "PM Source";
        case AMOUNT:
            return "Color";
        case DEPTH:
            return "PD Amount";
        case PD_SRC:
            return "PD Source";
        case WAVE_A:
            return "Shape A";
        case WAVE_B:
            return "Shape B";
        case MIX:
            return "Level";
        case RATIO:
            return "Ratio";
        case FINE:
            return "Fine";
        case ATTACK:
            return "Attack";
        case DECAY:
            return "Decay";
        case SUSTAIN:
            return "Sustain";
        case RELEASE:
            return "Release";
        case RATE:
            return "Rate";
        case SHAPE:
            return "Shape";
        case RESET:
            return "Start";
        case PM_MOD_SRC:
            return "Index Control";
        case PM_MOD:
            return "Control Depth";
        default:
            return "Param";
        }
    }
    if (it.kind == IT_G) {
        switch (it.idx) {
        case CUTOFF:
            return "Cutoff";
        case RESONANCE:
            return "Resonance";
        case DRIVE:
            return "Drive";
        case FILTER_ON:
            return "On/Off";
        case PLAY_MODE:
            return "Mode";
        case STEAL_MODE:
            return "Steal";
        case LEGATO:
            return "Legato";
        case GLIDE:
            return "Glide";
        case FILTER_MODEL:
            return "Filter";
        case ENV_MODE:
            return "Env Mode";
        case SPREAD:
            return "Spread";
        case BEND_RANGE:
            return "Bend Range";
        default:
            if (it.idx >= CUT1_SRC && it.idx <= CUT4_SRC)
                return "Cutoff Source";
            if (it.idx >= CUT1_DEPTH && it.idx <= CUT4_DEPTH)
                return "Cutoff Depth";
            return "Setting";
        }
    }
    if (it.kind == IT_BEND)
        return "Bend Targets";
    if (it.kind == IT_EXTCC)
        return "External CC";
    if (it.kind == IT_DIAG)
        return diag_labels[clamp(it.col, 0, 3)];
    return "";
}
static const char *cell_title(Item it, int col)
{
    col &= 3;
    if (it.kind == IT_ENV_VEL)
        return "VELOCITY";
    if (it.kind == IT_ENV_KEY)
        return "KEY FOLLOW";
    if (it.kind == IT_AMP_VEL)
        return "AMP VELOCITY";
    if (it.kind == IT_LFO_RSRC || it.kind == IT_LFO_RDEPTH)
        return l_labels[col];
    if (it.kind == IT_FX)
        return fx_cell[clamp(it.idx, 0, FX_PARAMS - 1)];
    if (it.kind == IT_MSRC || it.kind == IT_MDEPTH)
        return op_labels[col];
    if (it.kind == IT_V) {
        if (it.idx >= ATTACK && it.idx <= RELEASE)
            return env_phase_labels[col];
        if (it.idx == RATE || it.idx == SHAPE || it.idx == RESET)
            return l_labels[col];
        return op_labels[col];
    }
    if (it.kind == IT_G) {
        switch (it.idx) {
        case CUTOFF:
            return "CUTOFF";
        case RESONANCE:
            return "RES";
        case DRIVE:
            return "DRIVE";
        case FILTER_ON:
            return "ON/OFF";
        case PLAY_MODE:
            return "MODE";
        case STEAL_MODE:
            return "STEAL";
        case LEGATO:
            return "LEGATO";
        case GLIDE:
            return "GLIDE";
        case FILTER_MODEL:
            return "FILTER";
        case ENV_MODE:
            return "ENV MODE";
        case SPREAD:
            return "SPREAD";
        case BEND_RANGE:
            return "BEND RANGE";
        default:
            if (it.idx >= CUT1_SRC && it.idx <= CUT4_SRC)
                return m_labels[col];
            if (it.idx >= CUT1_DEPTH && it.idx <= CUT4_DEPTH)
                return m_labels[col];
            return "";
        }
    }
    if (it.kind == IT_BEND)
        return op_labels[col];
    if (it.kind == IT_EXTCC)
        return x_labels[col];
    if (it.kind == IT_DIAG)
        return diag_labels[col];
    return "";
}
static void item_text(Item it, char *v, char *u)
{
    int x = item_raw(it);
    u[0] = 0;
    if (it.kind == IT_MSRC || it.kind == IT_LFO_RSRC) {
        txt_copy(v, source_name(x));
        if (x >= X1 && x <= X4)
            cc_text(u, bank.extcc[x - X1]);
        return;
    }
    if (it.kind == IT_LFO_RDEPTH) {
        number(v, x, 1, 0);
        txt_copy(u, "%");
        return;
    }
    if (it.kind == IT_MDEPTH) {
        number(v, x, 1, 0);
        txt_copy(u, it.idx == MSRC_RATIO ? "ST" : it.idx == MSRC_FINE ? "ct" : "%");
        return;
    }
    if (it.kind == IT_FX || it.kind == IT_AMP_VEL) {
        number(v, x, 0, 0);
        txt_copy(u, "%");
        return;
    }
    if (it.kind == IT_ENV_VEL || it.kind == IT_ENV_KEY) {
        number(v, x, 1, 0);
        txt_copy(u, "%");
        return;
    }
    if (it.kind == IT_V) {
        int p = it.idx;
        if (p == PM_SRC || p == PD_SRC || p == PM_MOD_SRC) {
            txt_copy(v, source_name(x));
            if (x >= X1 && x <= X4)
                cc_text(u, bank.extcc[x - X1]);
            return;
        }
        if (p == WAVE_A || p == WAVE_B) {
            txt_copy(v, bends[clamp(x, 0, 5)]);
            return;
        }
        if (p == SHAPE) {
            txt_copy(v, waves[clamp(x, 0, 3)]);
            return;
        }
        if (p == RESET) {
            txt_copy(v, x ? "NOTE" : "FREE");
            return;
        }
        if (p == RATIO) {
            number(v, ratios[clamp(x, 0, 18)], 0, 2);
            txt_copy(u, "x");
            return;
        }
        if (p == RATE) {
            number(v, rate_centi(clamp(x, 0, 100)), 0, 2);
            txt_copy(u, "Hz");
            return;
        }
        if (p == ATTACK || p == DECAY || p == RELEASE) {
            int mode = clamp(CURRENT.g[ENV_MODE], ENV_NORMAL, ENV_ANALOG);
            int st = p == ATTACK ? ENV_STAGE_ATTACK : p == DECAY ? ENV_STAGE_DECAY : ENV_STAGE_RELEASE;
            duration_text(v, u, env_time_ms(mode, st, clamp(x, 0, 100)));
            return;
        }
        if (p == FINE) {
            number(v, x, 1, 0);
            txt_copy(u, "ct");
            return;
        }
        number(v, x, minimum[p] < 0, 0);
        txt_copy(u, "%");
        return;
    }
    if (it.kind == IT_G) {
        switch (it.idx) {
        case CUTOFF: {
            int hz = cutoff_hz(x);
            if (hz < 1000) {
                number(v, hz, 0, 0);
                txt_copy(u, "Hz");
            } else {
                number(v, (hz + 5) / 10, 0, 2);
                txt_copy(u, "kHz");
            }
            return;
        }
        case RESONANCE:
        case DRIVE:
            number(v, x, 0, 0);
            txt_copy(u, "%");
            return;
        case FILTER_ON:
            txt_copy(v, x ? "ON" : "OFF");
            return;
        case CUT1_SRC:
        case CUT2_SRC:
        case CUT3_SRC:
        case CUT4_SRC:
            txt_copy(v, source_name(x));
            if (x >= X1 && x <= X4)
                cc_text(u, bank.extcc[x - X1]);
            return;
        case CUT1_DEPTH:
        case CUT2_DEPTH:
        case CUT3_DEPTH:
        case CUT4_DEPTH:
            number(v, x, 1, 0);
            txt_copy(u, "%");
            return;
        case PLAY_MODE:
            txt_copy(v, x == PLAY_MONO ? "MONO" : "POLY");
            return;
        case STEAL_MODE:
            txt_copy(v, x == STEAL_QUIETEST ? "QUIETEST" : "OLDEST");
            return;
        case LEGATO:
            txt_copy(v, x ? "ON" : "OFF");
            return;
        case GLIDE:
            if (x <= 0)
                txt_copy(v, "OFF");
            else
                duration_text(v, u, glide_ms(x));
            return;
        case FILTER_MODEL:
            txt_copy(v, x == FILTER_LADDER ? "LADDER" : "K35");
            return;
        case ENV_MODE:
            txt_copy(v, x == ENV_SNAPPY ? "SNAPPY" : x == ENV_ANALOG ? "ANALOG" : "NORMAL");
            return;
        case SPREAD:
            number(v, x, 0, 0);
            txt_copy(u, "%");
            return;
        case BEND_RANGE:
            number(v, x, x > 0, 0);
            txt_copy(u, "ST");
            return;
        default:
            return;
        }
    }
    if (it.kind == IT_BEND) {
        txt_copy(v, x ? "ON" : "OFF");
        txt_copy(u, op_labels[clamp(it.col, 0, 3)]);
        return;
    }
    if (it.kind == IT_EXTCC) {
        cc_text(v, x);
        return;
    }
    if (it.kind == IT_DIAG) {
        number(v, x, 0, 0);
        if (it.col != 2)
            txt_copy(u, "%");
        return;
    }
    v[0] = 0;
}
static void cell_value(Item it, int col, char *main, char *bottom)
{
    char v[16], u[12];
    item_text(it, v, u);
    main[0] = bottom[0] = 0;
    if (it.kind == IT_MSRC || it.kind == IT_LFO_RSRC) {
        txt_copy(main, v);
        if (u[0] == 'C' && u[1] == 'C')
            txt_copy(bottom, u);
        else if (u[0])
            txt_cat(main, u);
        return;
    }
    if (it.kind == IT_MDEPTH || it.kind == IT_ENV_VEL || it.kind == IT_ENV_KEY ||
        it.kind == IT_AMP_VEL || it.kind == IT_LFO_RDEPTH) {
        txt_copy(main, v);
        if (u[0]) {
            txt_cat(main, " ");
            txt_cat(main, u);
        }
        return;
    }
    if (it.kind == IT_FX) {
        txt_copy(main, v);
        if (u[0])
            txt_cat(main, u);
        return;
    }
    if (it.kind == IT_V) {
        txt_copy(main, v);
        if (it.idx == ATTACK || it.idx == DECAY || it.idx == RELEASE)
            txt_copy(bottom, u);
        else if (u[0] == 'C' && u[1] == 'C')
            txt_copy(bottom, u);
        else if (u[0])
            txt_cat(main, u);
        return;
    }
    if (it.kind == IT_G) {
        if (it.idx == GLIDE) {
            txt_copy(main, v);
            if (u[0])
                txt_copy(bottom, u);
            return;
        }
        if (it.idx >= CUT1_SRC && it.idx <= CUT4_SRC) {
            txt_copy(main, v);
            if (u[0])
                txt_copy(bottom, u);
            return;
        }
        if (it.idx >= CUT1_DEPTH && it.idx <= CUT4_DEPTH) {
            txt_copy(main, v);
            txt_cat(main, u);
            int src = CURRENT.g[CUT1_SRC + (col & 3)];
            if (src >= X1 && src <= X4)
                cc_text(bottom, bank.extcc[src - X1]);
            return;
        }
        if (it.idx == CUTOFF) {
            txt_copy(main, v);
            txt_cat(main, u[0] == 'k' ? "k" : "Hz");
            return;
        }
        txt_copy(main, v);
        if (u[0])
            txt_cat(main, u);
        return;
    }
    txt_copy(main, v);
    if (it.kind == IT_DIAG && u[0])
        txt_cat(main, u);
}
static int item_bar(Item it, int col, int bottom_used)
{
    if (bottom_used || it.kind == IT_BEND || it.kind == IT_EXTCC || it.kind == IT_DIAG ||
        it.kind == IT_MSRC || it.kind == IT_LFO_RSRC)
        return 0;
    if (it.kind == IT_MDEPTH || it.kind == IT_FX || it.kind == IT_ENV_VEL ||
        it.kind == IT_ENV_KEY || it.kind == IT_AMP_VEL || it.kind == IT_LFO_RDEPTH)
        return 1;
    if (it.kind == IT_V)
        return !(it.idx == PM_SRC || it.idx == PD_SRC || it.idx == PM_MOD_SRC || it.idx == WAVE_A || it.idx == WAVE_B ||
                 it.idx == SHAPE || it.idx == RESET || it.idx == ATTACK || it.idx == DECAY || it.idx == RELEASE);
    if (it.kind == IT_G) {
        (void)col;
        return it.idx == CUTOFF || it.idx == RESONANCE || it.idx == DRIVE || it.idx == SPREAD || it.idx == BEND_RANGE ||
               it.idx == GLIDE || (it.idx >= CUT1_DEPTH && it.idx <= CUT4_DEPTH);
    }
    return 0;
}
static void centred(int x, int y, const felucca_font_t *font, const char *s, uint16_t col)
{
    cv_text(x - text_w(font, s) / 2, y, font, s, col);
}
static void hint_right(const char *s, uint16_t col)
{
    if (s && *s)
        cv_text(231 - text_w(&FONT_XS, s), 9, &FONT_XS, s, col);
}

static void top_bar(void)
{
    char s[14];
    cv_begin(240, 28, LAYER);
    if (*pr_ui.message)
        cv_text(9, 6, &FONT_B, pr_ui.message, GOLD);
    else {
        int pn = (pr_ui.slot & (BANK_SLOTS - 1)) + 1; /* 001..128 */
        char nm[9];
        preset_name8(nm);
        s[0] = (char)('0' + (pn / 100) % 10);
        s[1] = (char)('0' + (pn / 10) % 10);
        s[2] = (char)('0' + pn % 10);
        s[3] = 0;
        cv_text(9, 6, &FONT_B, s, GOLD);
        int x = cv_text(36, 6, &FONT_B, nm, PAPER);
        if (pr_ui.dirty)
            cv_rect(x + 5, 8, 4, 4, GOLD);
        number(s, pr_ui.vol_at ? (int)pr_ui.volume : pr_ui.octave, !pr_ui.vol_at, 0);
        cv_text(135, 7, &FONT_XS, pr_ui.vol_at ? "VOL" : "OCT", MUTE);
        cv_text(160, 6, &FONT_B, s, PAPER);
        for (int i = 0; i < 4; i++)
            cv_rect(198 + i * 9, 9, 6, 10, i < (int)pr_ui.voices ? TRACE : GRID);
    }
    cv_blit(0, 0);
}
static void heading(void)
{
    int s = pr_ui.screen, r = pr_ui.row[s];
    Item it = selected_item();
    int enabled = item_enabled(it);
    char v[16], u[12];
    item_text(it, v, u);
    cv_begin(240, 52, INK);
    int x = 9, cnt = row_count(s), active = r, dots_right = x;
    if (screen_is_fx(s)) {
        static const char *const tabs[3] = {"FILTER", "CHORUS", "PLATE"};
        int cur = s == S_FILTER ? 0 : s == S_FX_CHORUS ? 1 : 2;
        x = cv_text(x, 4, &FONT_XS, "FX", GOLD) + 6;
        for (int j = 0; j < 3; j++) {
            int tx = x;
            x = cv_text(x, 4, &FONT_XS, tabs[j], j == cur ? GOLD : MUTE);
            if (j == cur)
                cv_rect(tx, 19, x - tx, 2, GOLD);
            x += 8;
        }
        dots_right = x - 8;
        cnt = 0; /* section tabs show position; sections are single-row pages */
    } else if (screen_is_edit(s)) {
        static const char *const tabs[2] = {"OSC", "PD"};
        int cur = s == S_EDIT_PD ? 1 : 0;
        x = cv_text(x, 4, &FONT_XS, "EDIT", GOLD) + 8;
        for (int j = 0; j < 2; j++) {
            int tx = x;
            x = cv_text(x, 4, &FONT_XS, tabs[j], j == cur ? GOLD : MUTE);
            if (j == cur)
                cv_rect(tx, 19, x - tx, 2, GOLD);
            x += 8;
        }
        for (int j = 0; j < cnt; j++)
            cv_rect(x + 5 + 12 * j, 10, 9, 3, j == active ? GOLD : GRID);
        dots_right = x + 5 + 12 * cnt;
    } else if (s == S_ENV) {
        x = cv_text(x, 4, &FONT_XS, "ENV", GOLD) + 8;
        for (int j = 0; j < 4; j++) {
            int tx = x;
            x = cv_text(x, 4, &FONT_XS, e_labels[j], j == active ? GOLD : MUTE);
            if (j == active)
                cv_rect(tx, 19, x - tx, 2, GOLD);
            x += 8;
        }
        dots_right = x - 8;
        cnt = 0; /* E1..E4 tabs show the destination; columns remain phases. */
    } else {
        x = cv_text(x, 4, &FONT_XS, screen_title(s), GOLD) + 4;
        if (screen_is_glo(s)) {
            cnt = 5;
            active = 0;
            while (active < 4 && glo_order[active] != s)
                active++;
        }
        for (int j = 0; j < cnt; j++)
            cv_rect(x + 5 + 12 * j, 10, 9, 3, j == active ? GOLD : GRID);
        dots_right = x + 5 + 12 * cnt;
    }
    char hint[14];
    hint[0] = 0;
    uint16_t hc = MUTE;
    int nst = row_sel_states(s, r);
    if (s == S_ENV) {
        txt_copy(hint, eff_sel_state() ? "RESPONSE" : "ADSR");
        if (eff_sel_state())
            hc = GOLD;
    } else if (s == S_G_PLAY) {
        txt_copy(hint, eff_sel_state() ? "AMP VEL" : "PLAY");
        if (eff_sel_state())
            hc = GOLD;
    } else if (nst > 0) {
        int k = eff_sel_state() + 1;
        txt_copy(hint, "SEL ");
        int p = 0;
        while (hint[p])
            p++;
        hint[p++] = (char)('0' + k);
        hint[p++] = '/';
        hint[p++] = (char)('0' + nst);
        hint[p] = 0;
        if (k > 1 || (pr_ui.btn & BIT(B_SEL)))
            hc = GOLD;
    } else if (s == S_HOME && r == 0) {
        txt_copy(hint, "PERFORM");
        hc = MUTE;
    }
    if (hint[0]) {
        int hx = 231 - text_w(&FONT_XS, hint);
        if (hx > dots_right + 6)
            cv_text(hx, 4, &FONT_XS, hint, hc);
    }
    const char *name = item_label(it);
    const felucca_font_t *nf = &FONT_B;
    if (text_w(nf, name) > 108)
        nf = &FONT_S;
    if (text_w(nf, name) > 108)
        nf = &FONT_XS;
    int name_w = text_w(nf, name);
    cv_text(9, 31, nf, name, PAPER);
    int unit_w = u[0] ? text_w(&FONT_S, u) : 0;
    int unit_x = 231 - unit_w;
    int right = u[0] ? unit_x - 4 : 231;
    int avail = right - (9 + name_w + 8);
    if (avail < 20)
        avail = 20;
    const felucca_font_t *vf = &FONT_L;
    if (text_w(vf, v) > avail)
        vf = &FONT_M;
    if (text_w(vf, v) > avail)
        vf = &FONT_B;
    if (text_w(vf, v) > avail)
        vf = &FONT_XS;
    cv_text(right - text_w(vf, v), 51 - vf->h, vf, v, enabled ? GOLD : DISABLED);
    if (u[0])
        cv_text(unit_x, 31, &FONT_S, u, enabled ? MUTE : DISABLED);
    cv_blit(0, 28);
}

/* --------------------------------------------------------------- graph --- */
static void graph_grid(void)
{
    for (int x = 10; x <= 230; x += 11) {
        cv_rect(x, 32, 4, 1, GRID);
        if ((x - 10) % 55 == 0)
            cv_rect(x, 5, 1, 55, GRID);
        else
            for (int y = 8; y <= 56; y += 12)
                cv_pset(x, y, GRID);
    }
}
static void graph_corners(void)
{
    for (int j = 0; j < 4; j++) {
        int x = j & 1 ? 235 : 4, y = j & 2 ? 62 : 1;
        cv_rect(x - (j & 1 ? 6 : 0), y, 7, 1, MUTE);
        cv_rect(x, y - (j & 2 ? 6 : 0), 1, 7, MUTE);
    }
}
static int pd_shapes_distinct(int col)
{
    int b = CURRENT.v[WAVE_B][col];
    return b != SAME && b != CURRENT.v[WAVE_A][col];
}
static void graph_preview(int rparam, int i, int lfo)
{
    graph_grid();
    Patch pv;
    memcpy(&pv, &CURRENT, sizeof pv);
    int old = 0;
    float scale = (rparam == MIX ? CURRENT.v[MIX][i] * .01f : 1.f) * 25.f;
    for (int x = 0; x <= 220; x++) {
        float t = x * (2.f / 220.f);
        if (rparam == RATE)
            t *= .5f + .025f * CURRENT.v[RATE][i];
        if (rparam == RATIO || rparam == FINE)
            t *= .01f * ratios[clamp(CURRENT.v[RATIO][i], 0, 18)] *
                 fm_exp2f(CURRENT.v[FINE][i] / 1200.f);
        int y = (int)(32.f - preview(&pv, i, t, lfo) * scale);
        if (y < 2)
            y = 2;
        else if (y > 61)
            y = 61;
        if (x) {
            cv_line(x + 9, old, x + 10, y, TRACE);
            cv_line(x + 9, old + 1, x + 10, y + 1, TRACE);
        }
        old = y;
    }
}
static int env_plot_y(float lv, int top)
{
    int y = 58 - (int)(lv * (float)(58 - top) + 0.5f);
    return y < top ? top : y > 58 ? 58 : y;
}
static void env_stage_line(int x0, int x1, int mode, int stage, float s, uint16_t col, int top)
{
    int prev = -1;
    if (x1 <= x0)
        x1 = x0 + 1;
    for (int x = x0; x <= x1; x++) {
        float u = (float)(x - x0) / (float)(x1 - x0);
        float lv;
        if (stage == ENV_STAGE_ATTACK)
            lv = env_curve(mode, stage, u);
        else if (stage == ENV_STAGE_DECAY)
            lv = s + (1.f - s) * env_curve(mode, stage, u);
        else
            lv = s * env_curve(mode, stage, u);
        int y = env_plot_y(lv, top);
        if (prev >= 0)
            cv_line(x - 1, prev, x, y, col);
        prev = y;
    }
}
static void graph_env(int mode, int op, int highlight, int show_label)
{
    graph_grid();
    int top = show_label ? 17 : 10;
    int m = clamp(mode, ENV_NORMAL, ENV_ANALOG);
    int a = env_time_ms(m, ENV_STAGE_ATTACK, CURRENT.v[ATTACK][op]);
    int d = env_time_ms(m, ENV_STAGE_DECAY, CURRENT.v[DECAY][op]);
    int r = env_time_ms(m, ENV_STAGE_RELEASE, CURRENT.v[RELEASE][op]);
    float s = clamp(CURRENT.v[SUSTAIN][op], 0, 100) * .01f;
    float wa = fm_sqrtf((float)a) + 4.f, wd = fm_sqrtf((float)d) + 4.f, wr = fm_sqrtf((float)r) + 4.f;
    float wh = (wa + wd + wr) * .25f + 4.f, total = wa + wd + wr + wh;
    int x0 = 11, x1 = x0 + (int)(wa / total * 218.f + .5f), x2 = x1 + (int)(wd / total * 218.f + .5f);
    int x3 = x2 + (int)(wh / total * 218.f + .5f), x4 = 229;
    if (x1 < x0 + 4) x1 = x0 + 4;
    if (x2 < x1 + 4) x2 = x1 + 4;
    if (x3 < x2 + 4) x3 = x2 + 4;
    if (x3 > x4 - 4) x3 = x4 - 4;
    uint16_t ca = highlight == 0 ? GOLD : TRACE, cd = highlight == 1 ? GOLD : TRACE;
    uint16_t ch = highlight == 2 ? GOLD : TRACE, cr = highlight == 3 ? GOLD : TRACE;
    env_stage_line(x0, x1, m, ENV_STAGE_ATTACK, s, ca, top);
    env_stage_line(x1, x2, m, ENV_STAGE_DECAY, s, cd, top);
    cv_rect(x2, env_plot_y(s, top), x3 - x2 + 1, 1, ch);
    env_stage_line(x3, x4, m, ENV_STAGE_RELEASE, s, cr, top);
    cv_rect(x1 - 1, env_plot_y(1.f, top) - 1, 3, 3, ca);
    cv_rect(x2 - 1, env_plot_y(s, top) - 1, 3, 3, cd);
    cv_rect(x3 - 1, env_plot_y(s, top) - 1, 3, 3, ch);
    if (show_label) {
        const char *mn = m == ENV_SNAPPY ? "SNAPPY" : m == ENV_ANALOG ? "ANALOG" : "NORMAL";
        int mw = text_w(&FONT_XS, mn);
        cv_rect(13, 1, mw + 4, 15, INK);
        cv_text(15, 1, &FONT_XS, mn, MUTE);
    }
}
static void graph_lfo(int i)
{
    graph_grid();
    Patch pv;
    memcpy(&pv, &CURRENT, sizeof pv);
    int old = 0;
    for (int x = 0; x <= 220; x++) {
        float t = x * (2.f / 220.f);
        int y = (int)(32.f - preview(&pv, i, t, 1) * 22.f);
        if (y < 6)
            y = 6;
        else if (y > 58)
            y = 58;
        if (x) {
            cv_line(x + 9, old, x + 10, y, TRACE);
            cv_line(x + 9, old + 1, x + 10, y + 1, TRACE);
        }
        old = y;
    }
}
static float filter_mag(int model, float ratio, int res)
{
    float x = ratio, x2 = x * x;
    float r = clamp(res, 0, 100) * .01f;
    float q = model == FILTER_LADDER ? .707f + 6.f * r * r : .707f + 8.f * r * r;
    float d = (1.f - x2) * (1.f - x2) + (x / q) * (x / q);
    if (d < 1e-8f)
        d = 1e-8f;
    float mag = 1.f / fm_sqrtf(d);
    if (model == FILTER_LADDER)
        mag /= (1.f + x2);
    return mag;
}
static void filter_link_range(int col, float *lo_oct, float *hi_oct, int *valid)
{
    int src = CURRENT.g[CUT1_SRC + (col & 3)], depth = CURRENT.g[CUT1_DEPTH + (col & 3)];
    *lo_oct = *hi_oct = 0.f;
    *valid = 0;
    if (src == NONE || depth == 0)
        return;
    int bipolar = (src >= L1 && src <= L4) || src == KEY;
    float oct = depth * .01f * 4.f;
    if (bipolar) {
        *lo_oct = -fm_fabsf(oct);
        *hi_oct = fm_fabsf(oct);
    } else {
        *lo_oct = oct < 0.f ? oct : 0.f;
        *hi_oct = oct > 0.f ? oct : 0.f;
    }
    *valid = 1;
}
static void graph_filter(int show_link, int show_label)
{
    int on = CURRENT.g[FILTER_ON] != 0, model = CURRENT.g[FILTER_MODEL] == FILTER_LADDER;
    int res = CURRENT.g[RESONANCE];
    float uc = clamp(CURRENT.g[CUTOFF], 0, 100) * .01f;
    int top = show_label ? 15 : 5, bottom = 58;
    float scale = (float)(bottom - top) / 60.f;
    int yzero = top + (int)(18.f * scale + 0.5f);
    for (int x = 10; x <= 230; x += 44)
        cv_rect(x, top, 1, bottom - top, GRID);
    cv_rect(10, yzero, 221, 1, GRID);
    if (on) {
        int old = 0;
        for (int x = 10; x <= 230; x++) {
            float u = (x - 10) / 220.f;
            float ratio = fm_exp2f((u - uc) * UI_FILTER_SPAN);
            float mag = filter_mag(model, ratio, res);
            float db = 6.0206f * fm_log2f(mag > 1e-9f ? mag : 1e-9f);
            int y = top + (int)((18.f - db) * scale + 0.5f);
            if (y < top)
                y = top;
            else if (y > bottom)
                y = bottom;
            if (x > 10) {
                cv_line(x - 1, old, x, y, TRACE);
                cv_line(x - 1, old + 1, x, y + 1, TRACE);
            }
            old = y;
        }
        int xc = 10 + (int)(uc * 220.f + 0.5f);
        for (int y = top; y <= bottom; y += 6)
            cv_rect(xc, y, 1, 3, MUTE);
        if (show_link) {
            float lo, hi;
            int valid;
            filter_link_range(pr_ui.focus, &lo, &hi, &valid);
            if (valid) {
                float ulo = uc + lo / UI_FILTER_SPAN, uhi = uc + hi / UI_FILTER_SPAN;
                if (ulo < 0.f) ulo = 0.f;
                if (uhi > 1.f) uhi = 1.f;
                int xl = 10 + (int)(ulo * 220.f + 0.5f), xh = 10 + (int)(uhi * 220.f + 0.5f);
                for (int y = top; y <= bottom; y += 6) {
                    cv_rect(xl, y, 1, 3, GOLD);
                    cv_rect(xh, y, 1, 3, GOLD);
                }
                cv_rect(xl, top + 2, xh - xl + 1, 1, GOLD);
            }
        }
    } else {
        for (int x = 10; x <= 230; x += 6)
            cv_rect(x, yzero, 3, 1, MUTE);
        if (!show_label) {
            cv_text(14, 2, &FONT_XS, "BYPASS", GOLD);
        }
    }
    if (!show_label)
        return;
    char rest[56], vb[12], ub[12];
    char *q = rest;
    rest[0] = 0;
    if (!on)
        q = txt_cat(q, "BYPASS ");
    q = txt_cat(q, model ? "LADDER" : "K35");
    q = txt_cat(q, " ");
    int hz = cutoff_hz(CURRENT.g[CUTOFF]);
    freq_text(vb, ub, hz);
    q = txt_cat(q, vb);
    txt_cat(q, ub);
    if (on && show_link) {
        int src = CURRENT.g[CUT1_SRC + (pr_ui.focus & 3)], depth = CURRENT.g[CUT1_DEPTH + (pr_ui.focus & 3)];
        if (src != NONE && depth != 0) {
            char n[12];
            number(n, depth, 1, 0);
            q = txt_cat(q, "  M");
            number(q, pr_ui.focus + 1, 0, 0);
            while (*q)
                q++;
            q = txt_cat(q, " ");
            q = txt_cat(q, source_name(src));
            q = txt_cat(q, " ");
            txt_cat(q, n);
            txt_cat(q, "%");
        }
    }
    if (!on) {
        int bw = text_w(&FONT_XS, "BYPASS");
        cv_text(14, 1, &FONT_XS, "BYPASS", GOLD);
        cv_text(14 + bw + 4, 1, &FONT_XS, rest + 7, MUTE);
    } else {
        cv_text(14, 1, &FONT_XS, rest, MUTE);
    }
}
static void graph_perform(void)
{
    int on = CURRENT.g[FILTER_ON] != 0, model = CURRENT.g[FILTER_MODEL] == FILTER_LADDER;
    int res = CURRENT.g[RESONANCE];
    float uc = clamp(CURRENT.g[CUTOFF], 0, 100) * .01f;
    int top = 15, bottom = 58, x0 = 10, x1 = 170;
    float scale = (float)(bottom - top) / 60.f;
    int yzero = top + (int)(18.f * scale + 0.5f);
    for (int x = x0; x <= x1; x += 40)
        cv_rect(x, top, 1, bottom - top, GRID);
    cv_rect(x0, yzero, x1 - x0 + 1, 1, GRID);
    if (on) {
        int old = 0;
        for (int x = x0; x <= x1; x++) {
            float u = (float)(x - x0) / (float)(x1 - x0);
            float ratio = fm_exp2f((u - uc) * UI_FILTER_SPAN);
            float mag = filter_mag(model, ratio, res);
            float db = 6.0206f * fm_log2f(mag > 1e-9f ? mag : 1e-9f);
            int y = top + (int)((18.f - db) * scale + 0.5f);
            if (y < top)
                y = top;
            else if (y > bottom)
                y = bottom;
            if (x > x0) {
                cv_line(x - 1, old, x, y, TRACE);
                cv_line(x - 1, old + 1, x, y + 1, TRACE);
            }
            old = y;
        }
        int xc = x0 + (int)(uc * (x1 - x0) + 0.5f);
        for (int y = top; y <= bottom; y += 6)
            cv_rect(xc, y, 1, 3, MUTE);
    } else {
        for (int x = x0; x <= x1; x += 6)
            cv_rect(x, yzero, 3, 1, MUTE);
    }
    char rest[40], vb[12], ub[12];
    rest[0] = 0;
    txt_cat(rest, model ? "LADDER " : "K35 ");
    freq_text(vb, ub, cutoff_hz(CURRENT.g[CUTOFF]));
    txt_cat(rest, vb);
    txt_cat(rest, ub);
    if (!on) {
        int bw = text_w(&FONT_XS, "BYPASS");
        cv_text(10, 1, &FONT_XS, "BYPASS", GOLD);
        cv_text(10 + bw + 4, 1, &FONT_XS, rest, MUTE);
    } else {
        cv_text(10, 1, &FONT_XS, rest, MUTE);
    }
    /* FX indicators: Chorus and Plate mix LED squares and mix meters. */
    int ch = clamp(CURRENT.fx[FX_CH_MIX], 0, 100), pl = clamp(CURRENT.fx[FX_PL_MIX], 0, 100);
    cv_rect(176, 15, 1, 44, GRID);
    cv_text(182, 16, &FONT_XS, "CH", pr_ui.focus == 2 ? GOLD : MUTE);
    cv_rect(222, 16, 9, 9, ch > 0 ? TRACE : GRID);
    cv_rect(182, 31, 48, 3, GRID);
    if (ch > 0)
        cv_rect(182, 31, 48 * ch / 100, 3, TRACE);
    cv_text(182, 40, &FONT_XS, "PL", pr_ui.focus == 3 ? GOLD : MUTE);
    cv_rect(222, 40, 9, 9, pl > 0 ? TRACE : GRID);
    cv_rect(182, 55, 48, 3, GRID);
    if (pl > 0)
        cv_rect(182, 55, 48 * pl / 100, 3, TRACE);
}

static void graph_fx_bars(int is_chorus)
{
    static const char *const ch_lab[4] = {"RATE", "DEPTH", "WIDTH", "MIX"};
    static const char *const pl_lab[4] = {"SIZE", "DECAY", "TONE", "MIX"};
    int base = is_chorus ? FX_CH_RATE : FX_PL_SIZE;
    for (int k = 0; k < 4; k++) {
        int cx = 38 + k * 54, v = clamp(CURRENT.fx[base + k], 0, 100);
        int bx = cx - 16, h = v * 38 / 100;
        const char *lab = is_chorus ? ch_lab[k] : pl_lab[k];
        cv_text(cx - text_w(&FONT_XS, lab) / 2, 2, &FONT_XS, lab, k == pr_ui.focus ? GOLD : MUTE);
        if (k == pr_ui.focus)
            cv_rect(bx - 1, 17, 34, 2, GOLD);
        cv_rect(bx - 2, 21, 36, 1, GRID);
        cv_rect(bx - 2, 39, 36, 1, GRID);
        cv_rect(bx - 2, 58, 36, 1, GRID);
        if (h > 0)
            cv_rect(bx, 58 - h, 32, h, TRACE);
    }
}

static void graph_glo_play(int col)
{
    int poly = CURRENT.g[PLAY_MODE] == PLAY_POLY;
    char t[24], u[8];
    if (col == 0) {
        int active = poly ? (int)pr_ui.voices : (pr_ui.voices ? 1 : 0);
        if (active > 4)
            active = 4;
        for (int k = 0; k < 4; k++) {
            int x = 36 + k * 46;
            cv_rect(x, 24, 30, 28, k < active ? TRACE : GRID);
            cv_rect(x + 3, 27, 24, 22, k < active ? TRACE : INK);
            if (k < active)
                cv_rect(x + 3, 27, 24, 22, TRACE);
        }
        txt_copy(t, poly ? "POLY 4 VOICES" : "MONO LAST NOTE");
        cv_text(14, 4, &FONT_XS, t, MUTE);
        return;
    }
    if (col == 1) {
        if (!poly) {
            for (int k = 0; k < 4; k++)
                cv_rect(38 + k * 46, 48 - k * 7, 24, 8 + k * 7, DISABLED);
            txt_copy(t, "POLY ONLY");
            cv_text(14, 4, &FONT_XS, t, DISABLED);
            return;
        }
        static const int h[] = {42, 32, 23, 15};
        int quiet = CURRENT.g[STEAL_MODE] == STEAL_QUIETEST, pick = quiet ? 3 : 0;
        for (int k = 0; k < 4; k++) {
            int x = 38 + k * 46;
            cv_rect(x, 56 - h[k], 24, h[k], k == pick ? TRACE : GRID);
        }
        txt_copy(t, quiet ? "QUIETEST" : "OLDEST");
        cv_text(14, 4, &FONT_XS, t, MUTE);
        return;
    }
    if (col == 2) {
        int on = CURRENT.g[LEGATO] != 0, prev = -1;
        for (int x = 20; x <= 215; x++) {
            int y;
            if (x < 40)
                y = 56 - (x - 20) * 2;
            else if (x < 105)
                y = 16;
            else if (on)
                y = x < 190 ? 16 : 16 + (x - 190) * 2;
            else if (x < 125)
                y = 16 + (x - 105) * 2;
            else if (x < 145)
                y = 56 - (x - 125) * 2;
            else
                y = x < 195 ? 16 : 16 + (x - 195) * 2;
            if (y > 58)
                y = 58;
            if (y < 14)
                y = 14;
            if (prev >= 0)
                cv_line(x - 1, prev, x, y, poly ? DISABLED : TRACE);
            prev = y;
        }
        txt_copy(t, poly ? "MONO ONLY" : on ? "LEGATO ON" : "LEGATO OFF");
        cv_text(14, 4, &FONT_XS, t, poly ? DISABLED : MUTE);
        return;
    }
    int g = CURRENT.g[GLIDE];
    int ms = glide_ms(g);
    if (g <= 0) {
        cv_line(30, 54, 110, 54, poly ? DISABLED : TRACE);
        cv_line(110, 54, 110, 14, poly ? DISABLED : TRACE);
        cv_line(110, 14, 220, 14, poly ? DISABLED : TRACE);
        txt_copy(t, poly ? "MONO ONLY" : "GLIDE OFF");
        cv_text(14, 4, &FONT_XS, t, poly ? DISABLED : MUTE);
        return;
    }
    int w = 40 + (int)(fm_sqrtf((float)ms / 2000.f) * 140.f);
    cv_line(40, 54, 40 + w, 14, poly ? DISABLED : TRACE);
    cv_line(40, 55, 40 + w, 15, poly ? DISABLED : TRACE);
    if (poly) {
        txt_copy(t, "MONO ONLY");
    } else {
        txt_copy(t, "GLIDE ");
        duration_text(t + 6, u, ms);
        txt_cat(t, " ");
        txt_cat(t, u);
    }
    cv_text(14, 4, &FONT_XS, t, poly ? DISABLED : MUTE);
}
static void graph_glo_sound(int col)
{
    char t[24];
    if (col == 0) {
        graph_filter(0, 1);
        return;
    }
    if (col == 1) {
        graph_env(CURRENT.g[ENV_MODE], 0, -1, 1);
        return;
    }
    if (col == 2) {
        int poly = CURRENT.g[PLAY_MODE] == PLAY_POLY;
        int sp = clamp(CURRENT.g[SPREAD], 0, 100);
        cv_rect(128, 8, 1, 48, GRID);
        if (!poly) {
            cv_rect(88, 22, 80, 8, DISABLED);
            cv_rect(88, 38, 80, 8, DISABLED);
            txt_copy(t, "MONO CENTRED");
            cv_text(14, 50, &FONT_XS, t, DISABLED);
            return;
        }
        int half = 18 + sp * 76 / 100;
        cv_rect(128 - half, 20, half * 2, 8, TRACE);
        cv_rect(128 - half, 38, half * 2, 8, TRACE);
        cv_text(14, 17, &FONT_XS, "L", MUTE);
        cv_text(14, 35, &FONT_XS, "R", MUTE);
        number(t, sp, 0, 0);
        txt_cat(t, "%");
        cv_text(196, 50, &FONT_XS, t, MUTE);
        return;
    }
    int st = clamp(CURRENT.g[BEND_RANGE], 0, 48);
    int half = st ? 12 + st * 82 / 48 : 0;
    cv_rect(119, 10, 1, 44, GRID);
    if (half) {
        cv_rect(119 - half, 29, half * 2, 6, TRACE);
        cv_line(119 - half, 24, 119 - half, 40, TRACE);
        cv_line(119 + half, 24, 119 + half, 40, TRACE);
    } else {
        cv_rect(115, 30, 9, 4, MUTE);
    }
    txt_copy(t, "BEND +/- ");
    number(t + 9, st, 0, 0);
    txt_cat(t, " ST");
    cv_text(14, 4, &FONT_XS, t, MUTE);
}
static void graph_glo_bend(void)
{
    for (int k = 0; k < 4; k++) {
        int x = 26 + k * 50, on = (CURRENT.g[BEND_TARGETS] >> k) & 1;
        cv_rect(x, 12, 34, 30, on ? TRACE : GRID);
        if (on)
            cv_rect(x + 4, 16, 26, 22, TRACE);
        else
            cv_rect(x + 4, 16, 26, 22, INK);
        centred(x + 17, 45, &FONT_XS, op_labels[k], k == pr_ui.focus ? GOLD : MUTE);
        if (k == pr_ui.focus)
            cv_rect(x, 10, 34, 2, GOLD);
    }
}
static void graph_glo_midi(void)
{
    for (int k = 0; k < 4; k++) {
        int y = 3 + k * 15;
        cv_text(12, y, &FONT_XS, x_labels[k], k == pr_ui.focus ? GOLD : MUTE);
        cv_rect(42, y + 7, 185, 1, GRID);
        int cc = clamp(bank.extcc[k], 0, 119);
        int x = 42 + cc * 185 / 119;
        cv_rect(x, y + 2, 2, 11, k == pr_ui.focus ? GOLD : TRACE);
        for (int j = 0; j <= 119; j += 20) {
            int tx = 42 + j * 185 / 119;
            cv_rect(tx, y + 8, 1, 2, GRID);
        }
    }
}
static void graph_glo_dsp(void)
{
    static const char *const lab[] = {"BLK", "PEAK", "XR", "MST"};
    for (int k = 0; k < 4; k++) {
        int y = 4 + k * 15, v = clamp(diag_value(k), 0, 100);
        cv_text(12, y, &FONT_XS, lab[k], k == pr_ui.focus ? GOLD : MUTE);
        cv_rect(58, y + 7, 168, 1, GRID);
        cv_rect(58, y + 3, 168 * v / 100, 6, k == 2 && v ? GOLD : TRACE);
    }
}
static void response_graph_label(const char *label)
{
    int w = text_w(&FONT_XS, label);
    cv_rect(12, 1, w + 4, 15, INK);
    cv_text(14, 2, &FONT_XS, label, MUTE);
}
static void graph_response(void)
{
    graph_grid();
    int s = pr_ui.screen;
    int key_follow = s == S_ENV && pr_ui.focus == 1;
    int sens = item_raw(selected_item());
    float a = clamp(sens, -100, 100) * .01f;
    if (key_follow) {
        /* Horizontal: C3..C5. Vertical: log2(duration multiplier), +/-2 octaves. */
        cv_rect(120, 10, 1, 49, GRID);
        cv_rect(10, 34, 220, 1, GRID);
        int old = 0;
        for (int x = 0; x <= 220; x++) {
            float note = (x - 110) * (24.f / 110.f);
            float log2_time = clamp(-(note * (1.f / 12.f)) * a, -2.f, 2.f);
            int y = 34 - (int)(log2_time * 12.f + (log2_time >= 0.f ? .5f : -.5f));
            if (x)
                cv_line(x + 9, old, x + 10, y, GOLD);
            old = y;
        }
        cv_rect(118, 32, 5, 5, GOLD);
        response_graph_label("KEY > TIME");
        return;
    }
    if (s == S_G_PLAY)
        a = clamp(sens, 0, 100) * .01f;
    cv_rect(10, 10, 220, 1, GRID);
    cv_rect(10, 58, 220, 1, GRID);
    int old = 0;
    for (int x = 0; x <= 220; x++) {
        float v = x * (1.f / 220.f);
        float gain = a > 0.f ? 1.f + a * (v - 1.f) : a < 0.f ? 1.f + a * v : 1.f;
        int y = 58 - (int)(gain * 48.f + .5f);
        if (x)
            cv_line(x + 9, old, x + 10, y, GOLD);
        old = y;
    }
    cv_rect(228, old - 1, 3, 3, GOLD);
    response_graph_label(s == S_G_PLAY ? "AMP > GAIN" : "VEL > GAIN");
}

static void graph_band(void)
{
    int s = pr_ui.screen, r = pr_ui.row[s], i = pr_ui.focus & 3;
    cv_begin(240, 64, INK);
    if (s == S_HOME && r == 0) {
        graph_perform();
    } else if (s == S_HOME || s == S_EDIT_OSC || s == S_EDIT_PD) {
        Item it = selected_item();
        int rk = row_route_kind(s, r);
        int rp = rk == MSRC_RATIO ? RATIO : rk == MSRC_FINE ? FINE : rk == MSRC_LEVEL ? MIX :
                 (it.kind == IT_V && (it.idx == RATIO || it.idx == FINE || it.idx == MIX) ? it.idx : INDEX);
        graph_preview(rp, i, 0);
        if (s == S_EDIT_PD && pd_shapes_distinct(i)) {
            int mw = text_w(&FONT_XS, "A/B F/2");
            cv_rect(231 - mw - 3, 2, mw + 5, 15, INK);
            cv_text(231 - mw, 2, &FONT_XS, "A/B F/2", MUTE);
        } else if (rk >= 0) {
            char chip[20], nb[10];
            txt_copy(chip, source_name(CURRENT.msrc[rk][i]));
            if (CURRENT.msrc[rk][i] != NONE) {
                txt_cat(chip, " ");
                number(nb, CURRENT.mdepth[rk][i], 1, 0);
                txt_cat(chip, nb);
                txt_cat(chip, rk == MSRC_RATIO ? "ST" : rk == MSRC_FINE ? "ct" : "%");
            }
            int mw = text_w(&FONT_XS, chip);
            cv_rect(231 - mw - 5, 2, mw + 9, 15, INK);
            cv_text(231 - mw - 1, 2, &FONT_XS, chip, CURRENT.msrc[rk][i] != NONE ? TRACE : MUTE);
        }
    } else if (s == S_ENV) {
        if (response_subpage(s))
            graph_response();
        else
            graph_env(CURRENT.g[ENV_MODE], r, i, 1);
    } else if (s == S_LFO) {
        graph_lfo(i);
        if (r == 0 && eff_sel_state() != 0) {
            int src = CURRENT.lfo_rsrc[i], dep = CURRENT.lfo_rdepth[i];
            char chip[24], nb[12];
            txt_copy(chip, source_name(src));
            txt_cat(chip, " ");
            number(nb, dep, 1, 0);
            txt_cat(chip, nb);
            txt_cat(chip, "%");
            int mw = text_w(&FONT_XS, chip);
            cv_rect(231 - mw - 5, 2, mw + 9, 15, INK);
            cv_text(231 - mw - 1, 2, &FONT_XS, chip, src != NONE ? TRACE : MUTE);
        }
    } else if (s == S_FILTER) {
        graph_filter(eff_sel_state() != 0, 1);
    } else if (s == S_FX_CHORUS) {
        graph_fx_bars(1);
    } else if (s == S_FX_PLATE) {
        graph_fx_bars(0);
    } else if (s == S_G_PLAY) {
        if (response_subpage(s))
            graph_response();
        else
            graph_glo_play(i);
    } else if (s == S_G_SOUND) {
        graph_glo_sound(i);
    } else if (s == S_G_BEND) {
        graph_glo_bend();
    } else if (s == S_G_MIDI) {
        graph_glo_midi();
    } else {
        graph_glo_dsp();
    }
    graph_corners();
    cv_blit(0, 80);
}

/* ------------------------------------------------------------- caption --- */
static void route_caption(const char *target, const char *col_label, int src, const char *hint, uint16_t hint_col)
{
    char cc[8];
    int x = cv_text(9, 7, &FONT_B, source_name(src), src != NONE ? TRACE : MUTE);
    if (src >= X1 && src <= X4) {
        cc_text(cc, bank.extcc[src - X1]);
        x = cv_text(x + 3, 11, &FONT_XS, cc, MUTE);
    }
    int x0 = x + 5;
    cv_rect(x0, 15, 16, 1, MUTE);
    cv_line(x0 + 12, 11, x0 + 16, 15, MUTE);
    cv_line(x0 + 12, 19, x0 + 16, 15, MUTE);
    x = cv_text(x0 + 22, 7, &FONT_B, target, MUTE);
    if (col_label && *col_label)
        cv_text(x + 8, 7, &FONT_B, col_label, GOLD);
    hint_right(hint, hint_col);
}
/* Draw source name (+CC for X1..4) at y=2 in FONT_XS; returns end x. */
static int cap_src_text(int y, const char *lead, int src, uint16_t col)
{
    int x = cv_text(10, y, &FONT_XS, lead, MUTE);
    x = cv_text(x, y, &FONT_XS, source_name(src), col);
    if (src >= X1 && src <= X4) {
        char cc[8];
        cc_text(cc, bank.extcc[src - X1]);
        x = cv_text(x + 3, y, &FONT_XS, cc, MUTE);
    }
    return x;
}
static void cap_k_hint(const char *h, int active)
{
    cv_text(231 - text_w(&FONT_XS, h), 2, &FONT_XS, h, active ? GOLD : MUTE);
}
static void cap_exc_part(char *dst, int src, int depth, const char *unit)
{
    /* dst has room (line buffer 64 B): append excursion summary in native integer units. */
    if (src == NONE) {
        txt_cat(dst, "  OFF (kept)");
        return;
    }
    int lo, hi;
    if (src == KEY || (src >= L1 && src <= L4) || (src >= O1 && src <= O4)) {
        int a = depth < 0 ? -depth : depth;
        lo = -a;
        hi = a;
    } else {
        lo = depth < 0 ? depth : 0;
        hi = depth > 0 ? depth : 0;
    }
    char a[12], b[12];
    number(a, lo, 1, 0);
    number(b, hi, 1, 0);
    txt_cat(dst, "  exc ");
    txt_cat(dst, a);
    txt_cat(dst, "..");
    txt_cat(dst, b);
    txt_cat(dst, " ");
    txt_cat(dst, unit);
}

static void caption(void)
{
    int s = pr_ui.screen, r = pr_ui.row[s], i = pr_ui.focus & 3;
    cv_begin(240, 32, INK);
    if (s == S_HOME || s == S_EDIT_OSC || s == S_EDIT_PD || s == S_FILTER) {
        int st = eff_sel_state(), nst = row_sel_states(s, r);
        if ((s == S_HOME && r == 0) || (s == S_FILTER && st == 0)) {
            int on = CURRENT.g[FILTER_ON] != 0;
            int model = CURRENT.g[FILTER_MODEL] == FILTER_LADDER;
            uint16_t mc = on ? TRACE : MUTE;
            int x = cv_text(9, 7, &FONT_B, model ? "LADDER" : "K35", mc);
            x = cv_text(x + 5, 7, &FONT_B, model ? "4-POLE" : "2-POLE", mc);
            cv_text(x + 6, 7, &FONT_B, on ? "ACTIVE" : "BYPASS", on ? TRACE : GOLD);
            if (s == S_FILTER) {
                char fv[12], fu[8];
                freq_text(fv, fu, cutoff_hz(CURRENT.g[CUTOFF]));
                txt_cat(fv, " ");
                txt_cat(fv, fu);
                cv_text(231 - text_w(&FONT_B, fv), 7, &FONT_B, fv, on ? PAPER : MUTE);
            }
        } else if (s == S_EDIT_PD && r > 0) {
            char line[40];
            txt_copy(line, "A:");
            txt_cat(line, bends[clamp(CURRENT.v[WAVE_A][i], 0, 5)]);
            txt_cat(line, "  B:");
            txt_cat(line, bends[clamp(CURRENT.v[WAVE_B][i], 0, 5)]);
            cv_text(10, 7, &FONT_B, line, MUTE);
            if (pd_shapes_distinct(i))
                cv_text(231 - text_w(&FONT_B, "A/B F/2"), 7, &FONT_B, "A/B F/2", TRACE);
            else
                cv_text(231 - text_w(&FONT_B, op_labels[i]), 7, &FONT_B, op_labels[i], MUTE);
        } else if (is_pm_row(s, r)) {
            /* PM 4 states: PM Amount -> PM Source -> Index Control -> Control Depth.
             * Show PM Source and Index Control + Control Depth together on all states. */
            const char *kh = st == 0 ? "K:VALUE" : st == 1 ? "K:PM SRC" : st == 2 ? "K:CONTROL" : "K:DEPTH";
            cap_k_hint(kh, st != 0 || (pr_ui.btn & BIT(B_SEL)));
            cap_src_text(2, "PM ", CURRENT.v[PM_SRC][i], CURRENT.v[PM_SRC][i] != NONE ? TRACE : MUTE);
            char line[64], b[12];
            txt_copy(line, "CTL ");
            txt_cat(line, source_name(CURRENT.v[PM_MOD_SRC][i]));
            txt_cat(line, "  ");
            number(b, CURRENT.v[PM_MOD][i], 1, 0);
            txt_cat(line, b);
            txt_cat(line, " %");
            cv_text(10, 17, &FONT_XS, line, CURRENT.v[PM_MOD_SRC][i] != NONE ? PAPER : MUTE);
        } else if (is_color_row(s, r)) {
            const char *kh = st == 0 ? "K:COLOR" : st == 1 ? "K:PD SRC" : "K:PD AMT";
            cap_k_hint(kh, st != 0 || (pr_ui.btn & BIT(B_SEL)));
            int psrc = CURRENT.v[PD_SRC][i];
            cap_src_text(2, "SRC ", psrc, psrc != NONE ? TRACE : MUTE);
            char line[64], b[12];
            txt_copy(line, "PD Amount ");
            number(b, CURRENT.v[DEPTH][i], 1, 0);
            txt_cat(line, b);
            txt_cat(line, " %");
            if (psrc == NONE)
                txt_cat(line, "  OFF");
            cv_text(10, 17, &FONT_XS, line, psrc != NONE ? PAPER : MUTE);
        } else if (s == S_FILTER) {
            int src = CURRENT.g[CUT1_SRC + i], dep = CURRENT.g[CUT1_DEPTH + i];
            cap_k_hint(st == 1 ? "K:SOURCE" : "K:DEPTH", st != 0);
            char lead[8], bn[4];
            number(bn, i + 1, 0, 0);
            txt_copy(lead, "M");
            txt_cat(lead, bn);
            txt_cat(lead, " ");
            cap_src_text(2, lead, src, src != NONE ? TRACE : MUTE);
            char line[64], b[12];
            txt_copy(line, "Depth ");
            number(b, dep, 1, 0);
            txt_cat(line, b);
            txt_cat(line, " %");
            cap_exc_part(line, src, dep, "%");
            cv_text(10, 17, &FONT_XS, line, MUTE);
        } else if (row_route_kind(s, r) >= 0 || nst) {
            int rk = row_route_kind(s, r);
            if (rk >= 0) {
                const char *kh = st == 0 ? "K:VALUE" : st == 1 ? "K:SOURCE" : "K:DEPTH";
                cap_k_hint(kh, st != 0 || (pr_ui.btn & BIT(B_SEL)));
                int src = CURRENT.msrc[rk][i], dep = CURRENT.mdepth[rk][i];
                cap_src_text(2, "SRC ", src, src != NONE ? TRACE : MUTE);
                const char *unit = rk == MSRC_RATIO ? "ST" : rk == MSRC_FINE ? "ct" : "%";
                char line[64], b[12];
                txt_copy(line, "Depth");
                txt_cat(line, " ");
                number(b, dep, 1, 0);
                txt_cat(line, b);
                txt_cat(line, " ");
                txt_cat(line, unit);
                cap_exc_part(line, src, dep, unit);
                cv_text(10, 17, &FONT_XS, line, st == 2 ? PAPER : MUTE);
            }
        }
    } else if (s == S_FX_CHORUS || s == S_FX_PLATE) {
        Item it = selected_item();
        char v[16], u[12], line[48];
        item_text(it, v, u);
        txt_copy(line, item_label(it));
        txt_cat(line, " ");
        txt_cat(line, v);
        if (u[0]) {
            txt_cat(line, " ");
            txt_cat(line, u);
        }
        cv_text(10, 7, &FONT_B, line, PAPER);
        cv_text(231 - text_w(&FONT_B, "K1-K4"), 7, &FONT_B, "K1-K4", MUTE);
    } else if (s == S_ENV) {
        int x = cv_text(10, 7, &FONT_B, e_labels[r], GOLD);
        if (response_subpage(s)) {
            cv_text(x + 8, 7, &FONT_B, "RESPONSE", PAPER);
            hint_right("K3/K4 OFF", DISABLED);
        } else {
            for (int k = 0; k < 4; k++)
                centred(58 + k * 23, 7, &FONT_B, stage_labels[k], i == k ? GOLD : MUTE);
            const char *mn = CURRENT.g[ENV_MODE] == ENV_SNAPPY ? "SNAPPY"
                             : CURRENT.g[ENV_MODE] == ENV_ANALOG ? "ANALOG" : "NORMAL";
            cv_text(231 - text_w(&FONT_B, mn), 7, &FONT_B, mn, MUTE);
        }
    } else if (s == S_LFO) {
        int st = eff_sel_state();
        if (r == 0 && st != 0) {
            int src = CURRENT.lfo_rsrc[i], dep = CURRENT.lfo_rdepth[i];
            int x = cv_text(10, 1, &FONT_B, l_labels[i], GOLD);
            x = cv_text(x + 8, 1, &FONT_B, source_name(src), src != NONE ? TRACE : MUTE);
            char depth[16];
            number(depth, dep, 1, 0);
            txt_cat(depth, " %");
            cv_text(x + 8, 1, &FONT_B, depth, PAPER);
            const char *hint = st == 1 ? "K:SOURCE" : "K:DEPTH";
            cv_text(231 - text_w(&FONT_XS, hint), 17, &FONT_XS, hint, MUTE);
            if (src == NONE) {
                cv_text(10, 17, &FONT_XS, "OFF (kept)", MUTE);
            } else if (src >= X1 && src <= X4) {
                char cc[8];
                cc_text(cc, bank.extcc[src - X1]);
                cv_text(10, 17, &FONT_XS, cc, TRACE);
            }
        } else {
            char rt[12], ru[8];
            cv_text(10, 7, &FONT_B, l_labels[i], GOLD);
            int x = cv_text(50, 7, &FONT_B, waves[clamp(CURRENT.v[SHAPE][i], 0, 3)], PAPER);
            cv_text(x + 16, 7, &FONT_B, CURRENT.v[RESET][i] ? "NOTE" : "FREE", MUTE);
            number(rt, rate_centi(CURRENT.v[RATE][i]), 0, 2);
            txt_copy(ru, " Hz");
            cv_text(231 - text_w(&FONT_B, rt) - text_w(&FONT_B, ru), 7, &FONT_B, rt, MUTE);
            cv_text(231 - text_w(&FONT_B, ru), 7, &FONT_B, ru, MUTE);
        }
    } else if (s == S_G_PLAY) {
        Item it = selected_item();
        char msg[24];
        if (response_subpage(s)) {
            cv_text(9, 7, &FONT_B, "AMP VELOCITY", PAPER);
            hint_right("K2-K4 OFF", DISABLED);
        } else if (!item_enabled(it)) {
            txt_copy(msg, it.kind == IT_G && it.idx == STEAL_MODE ? "STEAL: POLY ONLY" : "MONO ONLY");
            cv_text(9, 7, &FONT_B, msg, DISABLED);
        } else if (i == 0) {
            txt_copy(msg, CURRENT.g[PLAY_MODE] == PLAY_POLY ? "POLY: 4 VOICES" : "MONO: LAST NOTE");
            cv_text(9, 7, &FONT_B, msg, MUTE);
        } else if (i == 1) {
            txt_copy(msg, "VOICE STEAL");
            cv_text(9, 7, &FONT_B, msg, MUTE);
        } else if (i == 2) {
            txt_copy(msg, CURRENT.g[LEGATO] ? "TIED NOTES" : "RETRIGGER");
            cv_text(9, 7, &FONT_B, msg, MUTE);
        } else {
            txt_copy(msg, CURRENT.g[GLIDE] ? "PITCH GLIDE" : "NO GLIDE");
            cv_text(9, 7, &FONT_B, msg, MUTE);
        }
        if (!response_subpage(s))
            hint_right("TURN=CELL", MUTE);
    } else if (s == S_G_SOUND) {
        Item it = selected_item();
        char msg[24];
        if (!item_enabled(it)) {
            cv_text(9, 7, &FONT_B, "POLY ONLY", DISABLED);
        } else if (i == 0) {
            txt_copy(msg, CURRENT.g[FILTER_MODEL] == FILTER_LADDER ? "4-POLE LOW-PASS" : "2-POLE LOW-PASS");
            cv_text(9, 7, &FONT_B, msg, MUTE);
        } else if (i == 1) {
            txt_copy(msg, "ENVELOPE SHAPE");
            cv_text(9, 7, &FONT_B, msg, MUTE);
        } else if (i == 2) {
            txt_copy(msg, "STEREO WIDTH");
            cv_text(9, 7, &FONT_B, msg, MUTE);
        } else {
            txt_copy(msg, "BEND UP/DOWN");
            cv_text(9, 7, &FONT_B, msg, MUTE);
        }
        hint_right("TURN=CELL", MUTE);
    } else if (s == S_G_BEND) {
        int x = cv_text(10, 7, &FONT_B, op_labels[i], GOLD);
        cv_text(x + 8, 7, &FONT_B, "BEND TARGET", MUTE);
        hint_right("TURN=ON/OFF", MUTE);
    } else if (s == S_G_MIDI) {
        char cc[8];
        cc_text(cc, bank.extcc[i]);
        cv_text(10, 7, &FONT_B, x_labels[i], GOLD);
        cv_text(48, 7, &FONT_B, cc, PAPER);
        hint_right("0..119", MUTE);
    } else {
        cv_text(10, 7, &FONT_B, "READ ONLY", MUTE);
        hint_right("250 ms", MUTE);
    }
    cv_blit(0, 144);
}

/* --------------------------------------------------------------- dials --- */
enum { SEL_ROLE_VALUE = 0, SEL_ROLE_SOURCE, SEL_ROLE_DEPTH };
static int item_sel_role(Item it)
{
    if (it.kind == IT_MSRC || it.kind == IT_LFO_RSRC)
        return SEL_ROLE_SOURCE;
    if (it.kind == IT_MDEPTH || it.kind == IT_LFO_RDEPTH)
        return SEL_ROLE_DEPTH;
    if (it.kind == IT_V) {
        if (it.idx == PM_SRC || it.idx == PD_SRC || it.idx == PM_MOD_SRC)
            return SEL_ROLE_SOURCE;
        if (it.idx == DEPTH || it.idx == PM_MOD)
            return SEL_ROLE_DEPTH;
    } else if (it.kind == IT_G) {
        if (it.idx >= CUT1_SRC && it.idx <= CUT4_SRC)
            return SEL_ROLE_SOURCE;
        if (it.idx >= CUT1_DEPTH && it.idx <= CUT4_DEPTH)
            return SEL_ROLE_DEPTH;
    }
    return SEL_ROLE_VALUE;
}
static uint16_t sel_top_color(int role, int focus)
{
    if (role == SEL_ROLE_SOURCE)
        return focus ? TRACE : SEL_SOURCE_DIM;
    if (role == SEL_ROLE_DEPTH)
        return focus ? SEL_DEPTH : SEL_DEPTH_DIM;
    return focus ? GOLD : GRID;
}
static void dial(int col)
{
    int focus = col == pr_ui.focus;
    Item it = cell_item(col);
    int enabled = item_enabled(it);
    char v[16], u[12], main[24], bottom[12];
    item_text(it, v, u);
    cell_value(it, col, main, bottom);
    cv_begin(60, 64, INK);
    cv_rect(1, 0, 58, 64, focus ? RGB(53, 42, 24) : LAYER);
    cv_rect(1, 0, 58, 2, sel_top_color(item_sel_role(it), focus));
    uint16_t lcol = !enabled ? DISABLED : focus ? GOLD : MUTE;
    if (it.kind == IT_G && it.idx >= CUT1_DEPTH && it.idx <= CUT4_DEPTH) {
        const char *src = source_name(CURRENT.g[CUT1_SRC + col]);
        cv_text(6, 4, &FONT_XS, m_labels[col], focus ? GOLD : MUTE);
        int sw = text_w(&FONT_XS, src);
        cv_text(54 - sw, 4, &FONT_XS, src, CURRENT.g[CUT1_SRC + col] != NONE ? TRACE : DISABLED);
    } else {
        const char *lab = cell_title(it, col);
        const felucca_font_t *lf = &FONT_XS;
        if (text_w(lf, lab) > 52)
            lf = &FONT_T;
        centred(30, lf == &FONT_T ? 5 : 4, lf, lab, lcol);
    }
    int bottom_used = bottom[0] != 0;
    const felucca_font_t *vf = &FONT_M;
    if (text_w(vf, main) > 52)
        vf = &FONT_B;
    if (text_w(vf, main) > 52)
        vf = &FONT_XS;
    if (text_w(vf, main) > 52)
        vf = &FONT_T;
    int vy = vf == &FONT_M ? 20 : vf == &FONT_B ? 24 : vf == &FONT_XS ? 25 : 27;
    uint16_t vcol = !enabled ? DISABLED : focus ? GOLD : PAPER;
    if (it.kind == IT_DIAG && !focus) {
        int dv = item_raw(it);
        vcol = col == 2 && dv ? GOLD : TRACE;
    }
    centred(30, vy, vf, main, vcol);
    if (bottom_used) {
        uint16_t bcol = !enabled ? DISABLED : bottom[0] == 'C' ? TRACE : MUTE;
        centred(30, 46, &FONT_XS, bottom, bcol);
    } else if (item_bar(it, col, bottom_used)) {
        int lo, hi, x = item_raw(it);
        item_range(it, &lo, &hi);
        int range = hi - lo;
        if (range > 0) {
            int zero = 8 - 44 * lo / range, pos = 8 + 44 * (x - lo) / range;
            uint16_t bc = !enabled ? DISABLED : focus ? GOLD : MUTE;
            cv_rect(8, 52, 45, 2, GRID);
            cv_rect(pos < zero ? pos : zero, 52, (pos < zero ? zero - pos : pos - zero) + 1, 2, bc);
            cv_rect(pos - 1, 50, 3, 6, !enabled ? DISABLED : focus ? GOLD : PAPER);
        }
    }
    cv_blit(col * 60, 176);
}

static void wide_dial(int slot, int x, int w, const char *label)
{
    int focus = pr_ui.focus == slot;
    Item it = cell_item(slot);
    char main[24], bottom[12];
    cell_value(it, slot, main, bottom);
    cv_begin(w, 64, INK);
    cv_rect(1, 0, w - 2, 64, focus ? RGB(53, 42, 24) : LAYER);
    cv_rect(1, 0, w - 2, 2, focus ? GOLD : GRID);
    centred(w / 2, 4, &FONT_XS, label, focus ? GOLD : MUTE);
    const felucca_font_t *vf = &FONT_M;
    if (text_w(vf, main) > w - 16)
        vf = &FONT_B;
    if (text_w(vf, main) > w - 16)
        vf = &FONT_XS;
    centred(w / 2, vf == &FONT_M ? 19 : 23, vf, main, focus ? GOLD : PAPER);
    int lo, hi, value = item_raw(it);
    item_range(it, &lo, &hi);
    int left = 12, width = w - 24, range = hi - lo;
    if (range > 0) {
        int zero = left + (0 - lo) * width / range;
        int pos = left + (value - lo) * width / range;
        cv_rect(left, 53, width, 2, GRID);
        cv_rect(pos < zero ? pos : zero, 53, (pos < zero ? zero - pos : pos - zero) + 1, 2,
                focus ? GOLD : MUTE);
        cv_rect(pos - 1, 51, 3, 6, focus ? GOLD : PAPER);
    }
    cv_blit(x, 176);
}
static void response_dials(void)
{
    if (pr_ui.screen == S_ENV) {
        wide_dial(0, 0, 120, "K1 VELOCITY");
        wide_dial(1, 120, 120, "K2 KEY FOLLOW");
    } else {
        wide_dial(0, 0, 240, "K1 AMP VELOCITY");
    }
}

static void announce_screen(char *out, int cap)
{
    char v[16], u[12];
    int n = 0;
    #define ADD(str) do { const char *q_ = (str); while (q_ && *q_ && n + 2 < cap) out[n++] = *q_++; } while (0)
    Item it = selected_item();
    { char lbl[16]; preset_label(lbl); ADD(lbl); }
    ADD(" ");
    ADD(screen_title(pr_ui.screen));
    ADD(" ");
    if (pr_ui.screen == S_ENV && response_subpage(S_ENV))
        ADD("Response ");
    ADD(item_label(it));
    ADD(" ");
    if (it.kind == IT_ENV_VEL || it.kind == IT_ENV_KEY)
        ADD(e_labels[it.col & 3]);
    else if (it.kind == IT_LFO_RSRC || it.kind == IT_LFO_RDEPTH)
        ADD(l_labels[it.col & 3]);
    else if (it.kind == IT_V || it.kind == IT_MSRC || it.kind == IT_MDEPTH) {
        if (it.kind == IT_V && it.idx >= ATTACK && it.idx <= RELEASE)
            ADD(e_labels[it.col & 3]);
        else if (it.kind == IT_V && (it.idx == RATE || it.idx == SHAPE || it.idx == RESET))
            ADD(l_labels[pr_ui.focus & 3]);
        else
            ADD(op_labels[pr_ui.focus & 3]);
    } else if (it.kind == IT_BEND)
        ADD(op_labels[pr_ui.focus & 3]);
    else if (it.kind == IT_EXTCC)
        ADD(x_labels[pr_ui.focus & 3]);
    else if (it.kind == IT_G && it.idx >= CUT1_SRC && it.idx <= CUT4_SRC)
        ADD(m_labels[pr_ui.focus & 3]);
    else if (it.kind == IT_G && it.idx >= CUT1_DEPTH && it.idx <= CUT4_DEPTH)
        ADD(m_labels[pr_ui.focus & 3]);
    if (n && out[n - 1] != ' ')
        ADD(" ");
    item_text(it, v, u);
    ADD(v);
    if (u[0] && it.kind != IT_BEND) {
        int is_src = it.kind == IT_MSRC || it.kind == IT_LFO_RSRC ||
                     (it.kind == IT_V && (it.idx == PM_SRC || it.idx == PD_SRC || it.idx == PM_MOD_SRC));
        if (!is_src || (u[0] == 'C' && u[1] == 'C')) {
            ADD(" ");
            ADD(u);
        }
    }
    if (!item_enabled(it))
        ADD(it.kind == IT_G && (it.idx == STEAL_MODE || it.idx == SPREAD) ? " POLY ONLY" : " MONO ONLY");
    if (it.kind == IT_DIAG)
        ADD(" READ ONLY");
    out[n] = 0;
    #undef ADD
}

static void announce_init_dialog(char *out, int cap)
{
    char cur[16], tgt[16];
    preset_label(cur);
    init_target_label(tgt);
    int n = 0;
    #define ADD(str) do { const char *q_ = (str); while (q_ && *q_ && n + 2 < cap) out[n++] = *q_++; } while (0)
    ADD("INITIALIZE ");
    ADD(cur);
    ADD(" to ");
    ADD(tgt);
    ADD(" Reset current preset? SEL Confirm SAVE Cancel");
    out[n] = 0;
    #undef ADD
}

static void init_dialog_overlay(void)
{
    enum { W = 220, H = 64, X = 10, Y = 88 };
    char cur[16], tgt[16];
    preset_label(cur);
    init_target_label(tgt);
    cv_begin(W, H, INK);
    cv_rect(0, 0, W, H, INK);
    cv_rect(0, 0, W, 1, GOLD);
    cv_rect(0, H - 1, W, 1, GOLD);
    cv_rect(0, 0, 1, H, GOLD);
    cv_rect(W - 1, 0, 1, H, GOLD);
    centred(W / 2, 1, &FONT_B, "INITIALIZE", GOLD);
    cv_rect(8, 17, W - 16, 1, GRID);
    int lw = text_w(&FONT_XS, cur), rw = text_w(&FONT_XS, tgt);
    int gap = 6, arrow = 10;
    int total = lw + gap + arrow + gap + rw;
    int x = (W - total) / 2;
    cv_text(x, 18, &FONT_XS, cur, PAPER);
    int ax = x + lw + gap;
    cv_rect(ax, 25, arrow - 3, 1, GOLD);
    cv_line(ax + arrow - 6, 22, ax + arrow - 3, 25, GOLD);
    cv_line(ax + arrow - 6, 28, ax + arrow - 3, 25, GOLD);
    cv_text(ax + arrow + gap, 18, &FONT_XS, tgt, PAPER);
    centred(W / 2, 33, &FONT_XS, "Reset current preset?", PAPER);
    int aw = text_w(&FONT_XS, "SEL Confirm"), bw = text_w(&FONT_XS, "SAVE Cancel");
    int sep = 14, bx = (W - (aw + sep + bw)) / 2;
    cv_text(bx, 48, &FONT_XS, "SEL Confirm", GOLD);
    cv_text(bx + aw + sep, 48, &FONT_XS, "SAVE Cancel", MUTE);
    cv_blit(X, Y);
}

static void pr_draw(unsigned mask)
{
    if (mask & HEADER)
        top_bar();
    if (mask & TITLE)
        heading();
    if (response_subpage(pr_ui.screen)) {
        if (mask & ((DIAL << 4) - DIAL))
            response_dials();
    } else {
        for (int k = 0; k < 4; k++)
            if (mask & (DIAL << k))
                dial(k);
    }
    if (mask & CAPTION)
        caption();
    if (mask & GRAPH)
        graph_band();
    if (pr_ui.init_dialog)
        init_dialog_overlay();
}
