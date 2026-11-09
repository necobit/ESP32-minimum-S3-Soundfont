// CPU負荷に応じた同時発音数の制限（Soundfont::adaptPolyphony）のホストテスト
//
//   c++ -std=c++17 -O2 -ffast-math -I test/host -I lib/ESP32Soundfont/src -I include \
//     test/test_voice_limit.cpp lib/ESP32Soundfont/src/{Soundfont,Voice,SF2Parser,Reverb,Chorus}.cpp \
//     -o /tmp/t && /tmp/t data/TimGM6mb.sf2
//
// 処理時間はホストでは測れないので、adaptPolyphony に渡す値を作って動きを確かめる。
#define private public   // voices_ を数えるため
#include <Soundfont.h>
#undef private
#include <cmath>
#include <cstdio>
#include <vector>
static std::vector<uint8_t> g;
static int fails = 0;
static void check(bool ok, const char* name, double got, double want) {
  printf("  [%s] %-46s %6.0f (期待 %6.0f)\n", ok ? " OK " : "FAIL", name, got, want); if (!ok) fails++;
}
static const uint32_t BUDGET = 5333;
static int sounding(Soundfont& s) {
  int n = 0;
  for (int i = 0; i < 128; i++) if (s.voices_[i].isActive() && !s.voices_[i].isShedding()) n++;
  return n;
}
static void renderMs(Soundfont& s, int ms) { int16_t b[512]; for (int n = 0; n < 48 * ms; n += 256) s.render(b, 256); }

int main(int, char** argv) {
  FILE* f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); g.resize(ftell(f)); fseek(f, 0, SEEK_SET); fread(g.data(), 1, g.size(), f); fclose(f);
  auto* s = new Soundfont; s->begin(48000, 128);
  sf2::SF2Parser p; sf2::SoundFont sf; p.parseFromMemory(g.data(), g.size(), sf); s->loadSF2Parsed(sf);
  // オルガン（持続音、1ノート1ボイス）で 100 ボイス鳴らす
  for (int ch = 0; ch < 16; ch++) if (ch != 9) s->programChange(ch, 16);
  int on = 0;
  for (int k = 36; on < 100; k++) for (int ch = 0; ch < 16 && on < 100; ch++) if (ch != 9) { s->noteOn(ch, k, 100); on++; }
  renderMs(*s, 50);
  int before = sounding(*s);
  check(before == 100, "100 ボイス発音中", before, 100);

  printf("負荷 120%% → kLoadTarget(%.0f%%) に収まる数まで減らす\n", Soundfont::kLoadTarget * 100);
  s->adaptPolyphony((uint32_t)(BUDGET * 1.2), BUDGET);
  int want = 100 - (int)ceilf((BUDGET * 1.2f - BUDGET * Soundfont::kLoadTarget) / (BUDGET * 1.2f / 100));
  check(s->getVoiceLimit() == want, "上限", s->getVoiceLimit(), want);
  check(sounding(*s) == want, "発音中（フェード中を除く）", sounding(*s), want);
  renderMs(*s, 30);   // フェード(10ms)が終わる
  check(s->getActiveVoiceCount() == want, "30ms 後の発音数", s->getActiveVoiceCount(), want);

  printf("止めた直後の %d ブロックは、高負荷が続いても減らさない（フェード中の負荷で減らしすぎない）\n",
         Soundfont::kShedHoldBlocks);
  for (int i = 0; i < Soundfont::kShedHoldBlocks; i++) s->adaptPolyphony((uint32_t)(BUDGET * 1.2), BUDGET);
  check(s->getVoiceLimit() == want, "待っている間の上限", s->getVoiceLimit(), want);

  printf("上限に達しているときの新しいノートは、空きがあってもほかを奪う\n");
  s->noteOn(0, 100, 100);
  renderMs(*s, 30);
  check(s->getActiveVoiceCount() == want, "ノートを足しても発音数は上限のまま", s->getActiveVoiceCount(), want);

  const int R = Soundfont::kLimitRecoverBlocks;
  printf("負荷が下がったら %d ブロックごとに 1 ずつ戻す\n", R);
  for (int i = 0; i < R * 5; i++) s->adaptPolyphony((uint32_t)(BUDGET * 0.5), BUDGET);
  check(s->getVoiceLimit() == want + 5, "5回分のブロック後の上限", s->getVoiceLimit(), want + 5);
  for (int i = 0; i < R * 200; i++) s->adaptPolyphony((uint32_t)(BUDGET * 0.5), BUDGET);
  check(s->getVoiceLimit() == 128, "最大まで戻る", s->getVoiceLimit(), 128);

  printf("kLoadLow〜kLoadHigh の間では上限は動かない\n");
  s->adaptPolyphony((uint32_t)(BUDGET * 1.2), BUDGET);
  int lim = s->getVoiceLimit();
  float mid = (Soundfont::kLoadLow + Soundfont::kLoadHigh) * 0.5f;
  for (int i = 0; i < 100; i++) s->adaptPolyphony((uint32_t)(BUDGET * mid), BUDGET);
  check(s->getVoiceLimit() == lim, "中間の負荷が続いても上限はそのまま", s->getVoiceLimit(), lim);

  printf("GM System On (resetAll) で上限は元に戻る\n");
  s->resetAll();
  check(s->getVoiceLimit() == 128, "resetAll 後の上限", s->getVoiceLimit(), 128);

  printf(fails ? "\n%d 件 FAIL\n" : "\nすべて OK\n", fails);
  return fails ? 1 : 0;
}
