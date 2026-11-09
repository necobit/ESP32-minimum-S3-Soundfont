// ボイスのローパスフィルタ（initialFilterFc / initialFilterQ / CC#74 / CC#71 / modEnv→カットオフ）のホストテスト
//
//   c++ -std=c++17 -O2 -ffast-math -I test/host -I lib/ESP32Soundfont/src -I include \
//     test/test_filter.cpp lib/ESP32Soundfont/src/{Soundfont,Voice,SF2Parser,Reverb,Chorus}.cpp \
//     -o /tmp/t && /tmp/t
//
// 正弦波1周期ぶんをループするサンプルを Voice に直接渡し、出力振幅の比（フィルタあり/なし）から
// その周波数での応答を測る。RBJ ローパスの理論値と比べる。
#include <Soundfont.h>
#include <cstdio>
#include <cmath>
#include <vector>
static int fails = 0;
static const float SR = 48000.0f;
static void check(bool ok, const char* name, double got, double want) {
  printf("  [%s] %-44s %8.2f (期待 %8.2f)\n", ok ? " OK " : "FAIL", name, got, want); if (!ok) fails++;
}

// period サンプル周期の正弦波（ループ）を1つだけ持つ SoundFont
struct SineFont {
  std::vector<int16_t> data;
  sf2::SoundFont sf;
  explicit SineFont(int period) {
    int cycles = 100, len = period * cycles;
    data.resize(len + 8);
    for (int i = 0; i < len + 8; i++) data[i] = (int16_t)(16000 * sin(2 * M_PI * i / period));
    sf.sampleData = data.data(); sf.sampleDataSize = (uint32_t)data.size();
    sf2::sfSample h = {};
    h.start = 0; h.end = len; h.startloop = 0; h.endloop = len;
    h.sampleRate = (uint32_t)SR; h.originalPitch = 60; h.pitchCorrection = 0;
    sf.sampleHeaders.push_back(h);
  }
};

static sf2::Zone baseZone() {
  sf2::Zone z; z.sampleIndex = 0; z.sampleModes = sf2::LOOP_CONTINUOUS;
  z.volEnvAttack = -12000; z.volEnvSustain = 0; z.volEnvRelease = -12000;
  return z;
}

// 0.5秒鳴らし、後半 0.25 秒の RMS を返す
static double rms(SineFont& f, const sf2::Zone& z, float cutoffOfs = 0, float qOfs = 0,
                  double from = 0.25, double to = 0.5) {
  Voice v; v.init(SR); v.activate(f.sf, z, 60, 127, SR);
  std::vector<float> L(256), R(256); double e = 0; long n = 0;
  for (int pos = 0; pos < (int)(SR * to); pos += 256) {
    std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
    v.render(L.data(), R.data(), 256, 1.0f, 1.0f, 1.0f, 1.0f,
             nullptr, nullptr, 0, nullptr, nullptr, 0, cutoffOfs, qOfs);
    if (pos >= SR * from) for (int k = 0; k < 256; k++) { e += (double)L[k] * L[k]; n++; }
  }
  return sqrt(e / n);
}

static double centsOf(double hz) { return 1200 * log2(hz / 8.176); }
// RBJ ローパスの |H(f)|（dB）。qGain は Q>1 のときの 1/√Q 補正
static double rbjDb(double fc, double qCb, double f) {
  double qLin = pow(10, (qCb / 10 - 3.01) / 20);
  double w0 = 2 * M_PI * fc / SR, cw = cos(w0), alpha = sin(w0) / (2 * qLin);
  double b0 = (1 - cw) / 2, b1 = 1 - cw, b2 = b0, a0 = 1 + alpha, a1 = -2 * cw, a2 = 1 - alpha;
  double w = 2 * M_PI * f / SR;
  double nr = b0 + b1 * cos(w) + b2 * cos(2 * w), ni = -(b1 * sin(w) + b2 * sin(2 * w));
  double dr = a0 + a1 * cos(w) + a2 * cos(2 * w), di = -(a1 * sin(w) + a2 * sin(2 * w));
  double g = sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
  if (qLin > 1) g /= sqrt(qLin);
  return 20 * log10(g);
}

int main() {
  SineFont f(48);   // 1000 Hz
  const double F = 1000.0;
  sf2::Zone open = baseZone();
  double ref = rms(f, open);

  printf("素通し\n");
  {
    // カットオフ上限・レゾナンス0 はフィルタを通さない（従来と同じ出力）
    check(fabs(20 * log10(rms(f, open) / ref)) < 1e-6, "13500セント / Q0 は素通し(dB)", 20 * log10(rms(f, open) / ref), 0);
  }
  printf("カットオフとレゾナンス（1kHz での応答、dB）\n");
  struct { double fcHz, qCb; const char* name; } cases[] = {
    {1000, 0, "fc=1kHz Q=0 (-3dB 点)"},
    {250, 0, "fc=250Hz Q=0 (2オクターブ上, 約-24dB)"},
    {4000, 0, "fc=4kHz Q=0 (通過域)"},
    {1000, 120, "fc=1kHz Q=12dB (山, 1/√Q 補正後)"},
    {1000, 240, "fc=1kHz Q=24dB"},
  };
  for (auto& c : cases) {
    sf2::Zone z = baseZone(); z.initialFilterFc = (int16_t)lround(centsOf(c.fcHz)); z.initialFilterQ = (int16_t)c.qCb;
    double got = 20 * log10(rms(f, z) / ref);
    double want = rbjDb(8.176 * pow(2, z.initialFilterFc / 1200.0), c.qCb, F);
    check(fabs(got - want) < 0.3, c.name, got, want);
  }
  printf("CC#74 / CC#71（SF2 の値への相対量）\n");
  {
    // 素通しのゾーンに CC#74 で -2 オクターブ相当 → fc = 13500-2400 セント
    double got = 20 * log10(rms(f, open, -2400 * 2, 0) / ref);   // -4800 セント
    double want = rbjDb(8.176 * pow(2, (13500 - 4800) / 1200.0), 0, F);
    check(fabs(got - want) < 0.3, "素通しのゾーンに cutoff -4800 セント", got, want);
    sf2::Zone z = baseZone(); z.initialFilterFc = (int16_t)lround(centsOf(1000));
    got = 20 * log10(rms(f, z, 0, 120) / ref);
    want = rbjDb(8.176 * pow(2, z.initialFilterFc / 1200.0), 120, F);
    check(fabs(got - want) < 0.3, "fc=1kHz に resonance +120cB", got, want);
  }
  printf("modEnv → カットオフ\n");
  {
    // サステイン減衰0（値1.0のまま）で +2400 セント: 実効 fc は 250Hz*4 = 1kHz
    sf2::Zone z = baseZone(); z.initialFilterFc = (int16_t)lround(centsOf(250));
    z.modEnvToFilterFcVal = 2400; z.modEnvAttack = -12000; z.modEnvSustain = 0;
    double got = 20 * log10(rms(f, z) / ref);
    double want = rbjDb(8.176 * pow(2, (z.initialFilterFc + 2400) / 1200.0), 0, F);
    check(fabs(got - want) < 0.3, "fc=250Hz + modEnv +2400 (サステイン)", got, want);
    // サステイン100%減衰・ディケイ約0.1秒: 後半は fc=250Hz に戻る
    z.modEnvSustain = 1000; z.modEnvDecay = -3986;   // 2^(-3986/1200) ≈ 0.1 秒
    got = 20 * log10(rms(f, z) / ref);
    want = rbjDb(8.176 * pow(2, z.initialFilterFc / 1200.0), 0, F);
    check(fabs(got - want) < 0.5, "  ディケイ後は fc=250Hz", got, want);
  }
  printf(fails ? "\n%d 件 FAIL\n" : "\nすべて OK\n", fails);
  return fails ? 1 : 0;
}
