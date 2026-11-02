// ドラム個別設定 (GS NRPN 1Ah/1Ch/1Dh/1Eh) のホストテスト
//
//   c++ -std=c++17 -O2 -ffast-math -I test/host -I lib/ESP32Soundfont/src -I include \
//     test/test_drum_nrpn.cpp lib/ESP32Soundfont/src/{Soundfont,Voice,SF2Parser,Reverb,Chorus}.cpp \
//     -o /tmp/t && /tmp/t data/TimGM6mb.sf2
//
// test/host/FS.h は Arduino の <FS.h> のスタブ（SF2はメモリから読むので中身は不要）。
#include <Soundfont.h>
#include "config.h"
#include <cstdio>
#include <cmath>
#include <vector>
static std::vector<uint8_t> g;
static int fails = 0;
static void check(bool ok, const char* name, double a, double b) { printf("  [%s] %s (%.3f / %.3f)\n", ok ? " OK " : "FAIL", name, a, b); if (!ok) fails++; }
struct Out { double l, r; };
// 1打鍵して、dry / wet(エフェクトのみ) のエネルギーを測る
static Soundfont* mk(float dry) {
  auto* s = new Soundfont; s->begin(48000, 64);
  sf2::SF2Parser p; sf2::SoundFont sf; p.parseFromMemory(g.data(), g.size(), sf); s->loadSF2Parsed(sf);
  s->setEffectsEnabled(true); s->getReverb().setWidth(0.8f); s->setDryLevel(dry);
  return s;
}
static void nrpn(Soundfont& s, int ch, int msb, int lsb, int val) {
  s.controlChange(ch, 99, msb); s.controlChange(ch, 98, lsb); s.controlChange(ch, 6, val);
}
static Out hit(Soundfont& s, int ch, int key, int frames = 48000) {
  s.noteOn(ch, key, 100); int16_t b[512]; double l = 0, r = 0;
  for (int n = 0; n < frames; n += 256) { s.render(b, 256); for (int i = 0; i < 256; i++) { l += (double)b[2*i]*b[2*i]; r += (double)b[2*i+1]*b[2*i+1]; } }
  s.noteOff(ch, key);
  for (int n = 0; n < 48000 * 6; n += 256) s.render(b, 256);   // テールを抜く
  return {l, r};
}
static double db(double a, double b) { return 10 * log10(a / b); }
int main(int, char** argv) {
  FILE* f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); g.resize(ftell(f)); fseek(f, 0, SEEK_SET); fread(g.data(), 1, g.size(), f); fclose(f);
  const int D = 9, K = 38;  // ch10 スネア
  // --- 音量 (リバーブ/コーラス0で dry のみ比較)
  { auto* s = mk(1.0f); s->controlChange(D, 91, 0);
    Out a = hit(*s, D, K); nrpn(*s, D, 0x1A, K, 64); Out b = hit(*s, D, K);
    double d = db(b.l + b.r, a.l + a.r); check(fabs(d - 20*log10(64/127.0)) < 0.1, "Level 64 -> 約 -5.95dB", d, 20*log10(64/127.0));
    Out c = hit(*s, D, 40); Out c0; { auto* t = mk(1.0f); t->controlChange(D, 91, 0); c0 = hit(*t, D, 40); delete t; }
    check(fabs(db(c.l + c.r, c0.l + c0.r)) < 0.01, "他のノート(40)は変わらない", db(c.l+c.r, c0.l+c0.r), 0);
    s->controlChange(D, 121, 0); s->controlChange(D, 91, 0); Out e = hit(*s, D, K);
    check(fabs(db(e.l + e.r, b.l + b.r)) < 0.01, "CC121 では消えない", db(e.l+e.r, b.l+b.r), 0);
    s->resetAll(); s->setDryLevel(1.0f); s->controlChange(D, 91, 0); Out h = hit(*s, D, K);   // resetAll はドライも既定(0.535)へ戻すので mk() と同じ 1.0 にそろえる
    check(fabs(db(h.l + h.r, a.l + a.r)) < 0.01, "resetAll で元に戻る", db(h.l+h.r, a.l+a.r), 0);
    nrpn(*s, 0, 0x1A, 60, 10); s->controlChange(0, 91, 0); s->programChange(0, 0); Out m0 = hit(*s, 0, 60);
    auto* t = mk(1.0f); t->controlChange(0, 91, 0); t->programChange(0, 0); Out m1 = hit(*t, 0, 60); delete t;
    check(fabs(db(m0.l + m0.r, m1.l + m1.r)) < 0.01, "ドラム以外のチャンネルには効かない", db(m0.l+m0.r, m1.l+m1.r), 0);
    delete s; }
  // --- パン
  { auto* s = mk(1.0f); s->controlChange(D, 91, 0);
    nrpn(*s, D, 0x1C, K, 1);   Out L = hit(*s, D, K);
    nrpn(*s, D, 0x1C, K, 127); Out R = hit(*s, D, K);
    nrpn(*s, D, 0x1C, K, 64);  Out C = hit(*s, D, K);
    check(db(L.l, L.r) > 40, "Pan 1 -> 左", db(L.l, L.r), 40);
    check(db(R.r, R.l) > 40, "Pan 127 -> 右", db(R.r, R.l), 40);
    check(fabs(db(C.l, C.r)) < 0.1, "Pan 64 -> 中央", db(C.l, C.r), 0);
    nrpn(*s, D, 0x1C, K, 0); double mn = 1e9, mx = -1e9;
    for (int i = 0; i < 8; i++) { Out x = hit(*s, D, K, 4800); double v = db(x.l, x.r); mn = fmin(mn, v); mx = fmax(mx, v); }
    check(mx - mn > 6, "Pan 0 -> ランダム(8打鍵で左右差がばらつく)", mn, mx);
    delete s; }
  // --- リバーブ/コーラス送り (dry=0 でエフェクト出力だけ測る)
  { auto* s = mk(0.0f); s->controlChange(D, 91, 100); s->controlChange(D, 93, 0);
    Out a = hit(*s, D, K); nrpn(*s, D, 0x1D, K, 0); Out b = hit(*s, D, K);
    check(a.l > 0 && b.l == 0, "Reverb 0 -> リバーブ無し", a.l, b.l);
    nrpn(*s, D, 0x1D, K, 64); Out c = hit(*s, D, K);
    double d = db(c.l + c.r, a.l + a.r); check(fabs(d - 20*log10(64/127.0)) < 0.3, "Reverb 64 -> 約 -6dB", d, 20*log10(64/127.0));
    delete s; }
  { auto* s = mk(0.0f); s->controlChange(D, 91, 0); s->controlChange(D, 93, 100);
    Out a = hit(*s, D, K); nrpn(*s, D, 0x1E, K, 0); Out b = hit(*s, D, K);
    check(a.l > 0 && b.l == 0, "Chorus 0 -> コーラス無し", a.l, b.l);
    delete s; }
  // --- RPN との切り替え: NRPN を選んだ後に RPN0 を選び直すとピッチベンドレンジに戻る
  { auto* s = mk(1.0f); nrpn(*s, 0, 0x1A, 60, 50);
    s->controlChange(0, 101, 0); s->controlChange(0, 100, 0); s->controlChange(0, 6, 12);
    check(s->getChannelState(0).pitchBendRange == 12, "RPN0 を選び直すとベンドレンジに入る", s->getChannelState(0).pitchBendRange, 12);
    check(s->getDrumParams(0, 60).level == 50, "NRPN の値は残る", s->getDrumParams(0, 60).level, 50);
    delete s; }
  printf(fails ? "=== FAILED %d ===\n" : "=== ALL PASSED ===\n", fails);
  return fails;
}
