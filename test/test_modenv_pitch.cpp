// モジュレーションエンベロープ → ピッチ (modEnvToPitch) のホストテスト
//
//   c++ -std=c++17 -O2 -ffast-math -I test/host -I lib/ESP32Soundfont/src -I include \
//     test/test_modenv_pitch.cpp lib/ESP32Soundfont/src/{Soundfont,Voice,SF2Parser,Reverb,Chorus}.cpp \
//     -o /tmp/t && /tmp/t data/GeneralUser-GS.sf2
//
// GeneralUser GS の Ocarina / Bagpipes などは coarseTune で下げたサンプルを
// modEnvToPitch(サステイン=減衰0) で戻して正しい音程にしている。
// 1打鍵ぶん合成して YIN で基本周波数を測り、鍵盤の音程とのずれ(セント)を見る。
#include <Soundfont.h>
#include <cstdio>
#include <cmath>
#include <vector>
static std::vector<uint8_t> g;
static int fails = 0;
static const int SR = 48000;

// YIN (de Cheveigné & Kawahara 2002) の累積平均正規化差分関数で基本周期を求める
static double yinHz(const std::vector<float>& x, int minLag, int maxLag) {
  int W = (int)x.size() - maxLag;
  std::vector<double> d(maxLag + 1, 0.0);
  for (int tau = 1; tau <= maxLag; tau++) {
    double s = 0;
    for (int i = 0; i < W; i++) { double e = x[i] - x[i + tau]; s += e * e; }
    d[tau] = s;
  }
  std::vector<double> cm(maxLag + 1, 1.0); double run = 0;
  for (int tau = 1; tau <= maxLag; tau++) { run += d[tau]; cm[tau] = d[tau] * tau / (run > 0 ? run : 1); }
  int best = -1;
  for (int tau = minLag; tau < maxLag; tau++) {
    if (cm[tau] < 0.15) { while (tau + 1 < maxLag && cm[tau + 1] < cm[tau]) tau++; best = tau; break; }
  }
  if (best < 0) { double m = 1e9; for (int tau = minLag; tau < maxLag; tau++) if (cm[tau] < m) { m = cm[tau]; best = tau; } }
  double a = cm[best - 1], b = cm[best], c = cm[best + 1];
  double den = a - 2 * b + c, off = (den != 0) ? 0.5 * (a - c) / den : 0;
  return SR / (best + off);
}

// bank/program/key を1打鍵して、startSec から 0.25 秒ぶんの基本周波数を返す
static double measure(int bank, int prog, int key, double startSec, bool releaseFirst = false) {
  auto* s = new Soundfont; s->begin(SR, 64);
  sf2::SF2Parser p; sf2::SoundFont sf; p.parseFromMemory(g.data(), g.size(), sf); s->loadSF2Parsed(sf);
  s->setEffectsEnabled(false);
  const int ch = 0;
  s->controlChange(ch, 0, bank); s->programChange(ch, prog);
  s->noteOn(ch, key, 100);
  std::vector<float> mono; int16_t b[512];
  int skip = (int)(startSec * SR), take = SR / 4;
  for (int n = 0; n < skip + take; n += 256) {
    if (releaseFirst && n >= SR / 2 && n < SR / 2 + 256) s->noteOff(ch, key);
    s->render(b, 256);
    if (n >= skip) for (int i = 0; i < 256; i++) mono.push_back((b[2*i] + b[2*i+1]) * 0.5f);
  }
  delete s;
  double f0 = 440.0 * pow(2.0, (key - 69) / 12.0);
  int minLag = (int)(SR / (f0 * 4)), maxLag = (int)(SR / (f0 / 4));
  if (maxLag > (int)mono.size() / 2) maxLag = (int)mono.size() / 2;
  return yinHz(mono, minLag, maxLag);
}

static void expectKey(const char* name, int bank, int prog, int key, double tolCents = 20) {
  double hz = measure(bank, prog, key, 0.3);
  double want = 440.0 * pow(2.0, (key - 69) / 12.0);
  double cents = 1200 * log2(hz / want);
  bool ok = fabs(cents) <= tolCents;
  printf("  [%s] %-22s key%3d  %8.2f Hz (鍵盤 %8.2f Hz)  %+7.1f セント\n", ok ? " OK " : "FAIL", name, key, hz, want, cents);
  if (!ok) fails++;
}

int main(int, char** argv) {
  FILE* f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); g.resize(ftell(f)); fseek(f, 0, SEEK_SET); fread(g.data(), 1, g.size(), f); fclose(f);
  printf("modEnvToPitch で音程を合わせている音色\n");
  expectKey("Ocarina (0:79)", 0, 79, 60);   // coarse -7 / modEnv +700
  expectKey("Ocarina (0:79)", 0, 79, 69);
  expectKey("Ocarina (0:79)", 0, 79, 76);   // coarse -4 / modEnv +400
  expectKey("Ocarina (0:79)", 0, 79, 84);   // coarse -2 / modEnv +200
  expectKey("Ocarina (0:79)", 0, 79, 93);   // coarse -1 / modEnv +100
  // Bagpipes (0:109, coarse -2 / modEnv +264) もこの方式だが、ドローン入りの和音なので YIN では測れない
  printf("modEnvToPitch を使わない音色（変わらないこと）\n");
  expectKey("Piano (0:0)", 0, 0, 69);
  expectKey("Square Lead (0:80)", 0, 80, 69);
  expectKey("Flute (0:73)", 0, 73, 72);
  printf("Ocarina の離鍵後: modEnv のリリースでピッチが下がる\n");
  {
    double hold = measure(0, 79, 69, 0.3);
    double rel  = measure(0, 79, 69, 0.52, true);   // 0.5秒で離鍵、0.52秒から測る
    double c = 1200 * log2(rel / hold);
    bool ok = c < -50;
    printf("  [%s] 離鍵後のピッチ変化 %+.1f セント（下がっていれば OK）\n", ok ? " OK " : "FAIL", c);
    if (!ok) fails++;
  }
  printf(fails ? "\n%d 件 FAIL\n" : "\nすべて OK\n", fails);
  return fails ? 1 : 0;
}
