// The USB serial console (115200, any terminal): a report when a terminal connects, one status line a second, and
// developer keys (press h for the list). Owners never need it; it's for bench work and repairs.
#include "app.h"

void out(const char* fmt, ...) {
  if (!tud_cdc_connected()) return;
  char b[512]; va_list a; va_start(a, fmt); int n = vsnprintf(b, sizeof b, fmt, a); va_end(a);
  if (n < 0) return;
  if (n > (int)sizeof b - 1) n = sizeof b - 1;
  for (int i = 0; i < n; ) { uint32_t w = tud_cdc_write(b + i, n - i); i += w; tud_cdc_write_flush(); if (i < n) tud_task(); }
}

const char* note_name(float hz, char* buf) {
  static const char* n[12] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
  if (hz < 20.f) { strcpy(buf, "--"); return buf; }
  int m = (int)lroundf(69.f + 12.f * log2f(hz / 440.f));
  sprintf(buf, "%s%d", n[((m % 12) + 12) % 12], m / 12 - 1);
  return buf;
}

static int park_step = -1; static uint32_t park_t = 0;
static void help(void) {
  out("\r\nkeys: h help | n next beat now (CHAT) | a articulation on/off | m voice blend on/off | p CPU park test | g audio glitch on/off | k fake jolt (startle) | y skip the inactivity clock ahead 5 min | f face video on/off | z LCD SPI 50 / 25 / 12.5 MHz | b reboot into DFU | r reset | l re-init LCD | v next screen mode (saved) | d debug page on/off | c subtitle count | i band bus + packs | u USB drive mode on/off | U check YUNA.UPD (no install) | t PERF clock sync on/off | j PERF gate accent on/off\r\n");
}
static void banner(void) {
  const uint32_t* uid = (const uint32_t*)UID_BASE;
  out("\r\n%s v%s (%s %s)  rev 4.x  UID %08lX%08lX%08lX\r\n", YUNA_FW_NAME, g_ver, __DATE__, __TIME__,
      uid[2], uid[1], uid[0]);
  out("flash: running bank %d%s; update key %08lX%s\r\n", update_swap_state() ? 2 : 1, update_on_trial() ? " (ON TRIAL: confirms after 20 s)" : "",
      (unsigned long)YUNA_KEY_ID, YUNA_PUBKEY_IS_DEV ? " = DEVELOPMENT KEY (replace before shipping)" : "");
  if (update_message()[0]) out("update: %s\r\n", update_message());
  out("band bus: %s; packs: %d (%d lines, %d playing now)\r\n", bus_get() ? "up" : "FDCAN did not start", n_packs_ok, n_pk_lines, pack_active_count());
  for (int c = CLIP_PACK0; c < CLIP_PACK0 + face.n_packs; c++) if (!face.clip[c].ok) out("pack %s: %s\r\n", face.clip[c].name ? face.clip[c].name : "?", face.clip[c].fail ? face.clip[c].fail : "?");
  if (!face.ok) out("card: %s\r\n", face.fail ? face.fail : "?");
  for (int k = 0; k < 3; k++) if (lines_bad & (1u << k)) out("!! LINE%d.BIN is on the card but unusable (%s): its lines are skipped, the other lines and subtitles keep their numbers. Re-copy it.\r\n", k + 1, face.clip[CLIP_LINE1 + k].fail ? face.clip[CLIP_LINE1 + k].fail : "?");
  for (int c = 0; c < CLIP_G0 + face.n_groove; c++) {   // (packs are listed above)
    const clip_t* cp = &face.clip[c];
    if (cp->ok) out("clip %-8s %5lu frames @ %lu fps%s, %lu extent(s)\r\n", cp->name, cp->frames, cp->fps, cp->has_audio ? " + sound" : "", cp->extents);
    else out("clip %s: %s\r\n", cp->name ? cp->name : "?", cp->fail ? cp->fail : "?");
  }
  out("root:"); for (int i = 0; i < face.n_names; i++) out(" %s", face.names[i]); out("\r\n");
  out("screen mode %d: %s (hold SHH at power-on to change)  subtitles: %d lines in LINES.TXT  card detect PD3=%d\r\n", scr_mode + 1, kScrName[scr_mode], n_subs, st.sd_cd);
  out("spoken lines: %d of %d numbered (LINE1-3.BIN)  accelerometer: %s (WHO_AM_I 0x%02X), startle at %d mg\r\n", n_lines, n_slots,
      st.acc == T_OK ? "ok" : "not found", st.acc_who, STARTLE_MG);
  out("CHAT = idle + a line or a look every 31-60 s; PERF = she sings, random G*.BIN dance segments nonstop; SHH = quiet, idle only. Yawn 30 min, drowsy 35, asleep 40 without a touch.\r\n");
  help();
}

static void bus_report(void) {                 // serial 'i'
  ybus_t* b = bus_get();
  if (!b) { out("band bus: FDCAN did not start\r\n"); return; }
  const bus_stats_t* bs = bus_stats();
  static const char* const kErr[8] = {"none", "stuff", "form", "no ack (alone?)", "bit1", "bit0", "crc", "-"};
  out("band bus: me = YUNA %04X, %d band mate(s); tx %lu rx %lu aborted %lu dropped %lu bus-off %lu, errors tx %u rx %u%s\r\n",
      b->sid, ybus_peer_count(b), bs->tx, bs->rx, bs->tx_aborted, bs->tx_dropped, bs->busoff, bs->tec, bs->rec, bs->error_passive ? " (error passive: alone?)" : "");
  out("band bus: last error %s, data phase %s\r\n", kErr[bs->lec & 7u], kErr[bs->dlec & 7u]);
  for (int i = 0; i < ybus_peer_count(b); i++) {
    const ybus_peer_t* p = ybus_peer_at(b, i);
    char v[16]; yupd_ver_str(p->fw, v);
    out("  %-8s %04X  fw %s  %s%s%s%s packs %u (%s)  free %lu MB\r\n", p->model, p->sid, v,
        p->flags & YBF_SPEAKING ? "speaking " : "", p->flags & YBF_PERF ? "PERF " : "", p->flags & YBF_ASLEEP ? "asleep " : "",
        p->flags & YBF_SHH ? "SHH " : "", p->n_packs, p->inv_have_hash == p->inv_hash ? "inventory complete" : "inventory pending", p->free_mb);
  }
  out("floor: %s  waits %lu skips %lu lost %lu\r\n", b->fl == YFL_MINE ? "mine" : b->fl == YFL_CLAIMING ? "claiming" : b->fl == YFL_WAITING ? "someone else" : "free",
      n_floor_waits, n_floor_skips, n_floor_lost);
  for (int p = 0; p < n_packs_ok; p++) {
    const ypack_manifest_t* m = &packs[p].m;
    out("pack %-12s v%lu \"%s\" %u lines, %s", m->id, m->version, m->title, packs[p].n, m->cond == YPK_ALWAYS ? "always" : m->cond == YPK_ANY ? "with any of" : "with all of");
    for (int k = 0; k < m->n_models; k++) out(" %s", m->models[k]);
    out(", %u%% of beats%s\r\n", m->weight, ypack_active(m, model_on_bus, b) ? " [playing]" : "");
  }
  ybus_pack_t miss[8]; const int nm = ybus_missing(b, miss, 8);
  for (int i = 0; i < nm; i++) out("a band mate has pack %s v%lu (%lu MB) that this card lacks\r\n", miss[i].id, miss[i].version, miss[i].size_mb);
}

static uint32_t bus_status_t = 0;
void bus_status(uint32_t now) {        // HELLO flags, once a second
  ybus_t* b = bus_get();
  if (!b || now - bus_status_t < 250) return;
  bus_status_t = now;
  uint8_t f = 0;
  if (state == S_BEAT && cur_line >= 0) f |= YBF_SPEAKING;
  if (st.chatperf) f |= YBF_PERF;
  if (state == S_DROWSY || state == S_SLEEP) f |= YBF_ASLEEP;
  if (shushed) f |= YBF_SHH;
  ybus_set_status(b, f, face.ok ? face.free_mb : 0);
}

static void status_line(void) {
  voice_status_t v; voice_get_status(&v);
  const uint16_t pk = a_peak; (void)pk;
  char nb[8]; char jk[9];
  uint16_t vr_raw = 0, vr_cal = 0; const uint32_t vref = adc_vref_mv(&vr_raw, &vr_cal);
  for (int i = 0; i < 8; i++) jk[i] = (st.jacks >> i) & 1 ? '1' + i : '.';
  jk[8] = 0;
  out("t=%lus scr=%s %s%s state=%s%s line=%d idle=%lum next_beat=%lds acc=%s%u voice=%s chord=%s vowel=%s pitch=%.1fHz(%s) lvl=%.3f gate=%s clk=%s(%lu) jacks=%s "
      "adc=%u %u %u %u voct=%u vref=%lumV(int %u cal %u) cpu=%.0f%% face=%s fps=%lu frame=%lu/%lu rderr=%lu drops=%lu aud_under=%lu catchup=%lu gl=%.2f glide=%.0fms vib=%.0fc%s%s bus=%d%s usb=%s%s\r\n",
      HAL_GetTick() / 1000, kScrKey[scr_mode], st.chatperf ? "PERF" : "CHAT", shushed ? "+SHH" : "", kState[state], singing ? "(singing)" : "", cur_line >= 0 ? cur_line + 1 : 0,
      idle_ms() / 60000, (state == S_IDLE && !st.chatperf && !shushed) ? (long)((int32_t)(beat_at - HAL_GetTick()) / 1000) : -1L,
      st.acc == T_OK ? "" : "off:", a_peak, v.voice_name, v.chord_name,
      v.vowel_name, v.pitch_hz, note_name(v.pitch_hz, nb), v.level, v.gate_live ? "live" : "drone",
      v.clk_present ? "on" : "off", v.clk_pulses, jk, st.adc[0], st.adc[1], st.adc[2], st.adc[3], st.adc[4], vref, vr_raw, vr_cal, v.cpu_pct,
      (face.ok && cur_clip >= 0) ? (video_on ? face.clip[cur_clip].name : "paused") : (face.fail ? face.fail : "-"), v_fps, cur_clip >= 0 ? (uint32_t)phys(v_read) : 0, cur_clip >= 0 ? face.clip[cur_clip].frames : 0, face.read_errors, v_drops, reel_underruns(), v_catchup, gl_amt, voice_get_glide(), voice_get_vibrato(), glide_mode ? "(EDIT)" : "", pitch_hold ? "(pitch held)" : "",
      bus_get() ? ybus_peer_count(bus_get()) : -1, beat_pending ? "(waiting for the floor)" : floor_mine ? "(floor)" : "",
      msc_owner() == MSC_HOST ? "drive" : msc_owner() == MSC_WANTED ? "wanted" : "yuna", msc_enabled() ? "" : "(drive off)");
  if (st.chatperf)   // PERF sync: tempo, beat grid, dance speed, cuts on the beat, gates seen
    out("  perf: sync=%s bpm=%.1f ppb=%lu bar=%lu %s speed=%.3f target=%.3f cuts=%lu steer(bar/beat)=%lu/%lu gates=%lu accent=%s\r\n",
        ps_on ? (ps.locked ? "locked" : "waiting") : "off", ps_bpm(&ps), (unsigned long)ps.ppb, (unsigned long)ps.ppbar,
        ps.ppq24 ? "24ppqn" : "", v_speed, ps.target, (unsigned long)ps_n_cut, (unsigned long)ps.n_steer_db, (unsigned long)ps.n_steer_beat,
        (unsigned long)v.gate_rises, accent_on ? "on" : "off");
  if (rack_power_missing()) out("  rack power: none (USB only): knobs, CV and OUT are off\r\n");
  a_peak = 0;                             // acc= is the biggest jolt (mg) in the last second
}


// Called every pass of the main loop: the start-up report when a terminal connects, developer keys, the status line.
void console_poll(uint32_t now) {
  static bool was_connected = false;
  static uint32_t t_line = 0;
  if (park_step >= 0) {                          // CPU park test (key p): every voice and blend, CPU load of each
    if (park_step < 31) {
      float pos = park_step < 16 ? park_step + 0.5f : (park_step - 16) + 1.0f;   // slot centre, then the boundary = 50 % blend
      uint32_t el = now - park_t;
      if (el < 10) voice_force_voice(pos);
      else if (el > 500 && el < 520) (void)voice_cpu_peak(true);
      else if (el >= 2000) {
        voice_status_t vs; voice_get_status(&vs);
        out("park %s %2d  pos %5.2f  cpu now %4.1f%%  peak %4.1f%%\r\n", park_step < 16 ? "voice" : "blend", park_step < 16 ? park_step + 1 : park_step - 15, pos, vs.cpu_pct, voice_cpu_peak(false));
        park_step++; park_t = now; }
    } else { voice_force_voice(-1.f); out("park test done, knob restored\r\n"); park_step = -1; }
  }
  bool conn = tud_cdc_connected();
  if (conn && !was_connected) { HAL_Delay(50); banner(); }
  was_connected = conn;
  while (tud_cdc_available()) {
    char c = (char)tud_cdc_read_char();
    switch (c) {
      case 'h': case '?': help(); break;
      case 'b': out("rebooting into DFU\r\n"); HAL_Delay(100); reboot_to_dfu(); break;
      case 'r': out("reset\r\n"); HAL_Delay(100); NVIC_SystemReset(); break;
      case 'l': out("re-initialising LCD\r\n"); video_stop(); lcd_init(); screen_apply(); break;
      case 'f': face_off_dbg = !face_off_dbg; screen_apply(); out("face %s\r\n", video_on ? "on" : "off"); break;
      case 'v': scr_mode = (uint8_t)((scr_mode + 1) % SCR_N); settings_save_screen(scr_mode); screen_apply();
                out("screen mode %d: %s (saved)\r\n", scr_mode + 1, kScrName[scr_mode]); break;
      case 'd': dbg_page = !dbg_page; lcd_dirty_mode = disp_dirty = true; out("debug page %s\r\n", dbg_page ? "on" : "off"); break;
      case 'c': out("subtitles: %d lines in LINES.TXT%s\r\n", n_subs, face.txt_first ? "" : " (no LINES.TXT on the card)"); break;
      case 'z': { static int sp = 0; sp = (sp + 1) % 3; video_stop(); lcd_set_speed(sp); lcd_init();
                  out("LCD SPI %s MHz\r\n", sp == 0 ? "50" : sp == 1 ? "25" : "12.5"); video_start(); break; }
      case 'a': out("articulation (low-pass gate) %s\r\n", voice_toggle_lpg() ? "on" : "off"); break;
      case 'm': out("voice blend %s\r\n", voice_toggle_blend() ? "on" : "off"); break;
      case 'p': park_step = 0; park_t = HAL_GetTick(); out("CPU park test: 16 voices then 15 mid-blends, ~2 s each (knob ignored)\r\n"); break;
      case 'g': glitch_on = !glitch_on; out("audio glitch %s\r\n", glitch_on ? "on" : "off"); break;
      case 't': ps_on = !ps_on; out("PERF clock sync %s\r\n", ps_on ? "on" : "off"); break;
      case 'j': accent_on = !accent_on; accent_live = false; out("PERF gate accent %s\r\n", accent_on ? "on" : "off"); break;
      case 'k': jolt_pending = true; jolt_t = HAL_GetTick(); touch_t = jolt_t - 10000; out("fake jolt\r\n"); break;
      case 'n': beat_now = true; out("beat requested (plays when idle in CHAT)\r\n"); break;
      case 'y': ladder_skew += 5u * 60000u; out("inactivity clock +5 min -> %lu min\r\n", idle_ms() / 60000); break;
      case 'u': msc_set_enabled(!msc_enabled()); settings_save_drive_off(!msc_enabled());
                out("USB drive mode %s (saved)\r\n", msc_enabled() ? "on" : "off: the card stays with Yuna while USB is plugged in"); break;
      case 'U': if (msc_owner() != MSC_YUNA || !face.ok) { out("no card to check\r\n"); break; }
                if (!face.upd_first) { out("no YUNA.UPD on the card\r\n"); break; }
                update_check(true); screen_apply(); break;
      case 'i': bus_report(); break;
      default: break;
    }
  }
  if (now - t_line >= 1000) { t_line = now; status_line(); }
}
