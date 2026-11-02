// プリセット階層ジェネレータの足し込み（SF2 2.04 §9.4）のホストテスト
//
//   c++ -std=c++17 -O2 -I test/host -I lib/ESP32Soundfont/src -I include \
//     test/test_preset_gens.cpp lib/ESP32Soundfont/src/{Soundfont,Voice,SF2Parser,Reverb,Chorus}.cpp \
//     -o /tmp/t && /tmp/t data/GeneralUser-GS.sf2 > /tmp/zones_cpp.txt
//   python3 test/ref_preset_gens.py data/GeneralUser-GS.sf2 > /tmp/zones_py.txt
//   diff /tmp/zones_cpp.txt /tmp/zones_py.txt
//
// 全プリセット × 鍵盤(0-127, 4おき) × ベロシティ(30,100,127) で集めたゾーンの値を出力する。
#define private public   // collectZones を呼ぶため
#include <Soundfont.h>
#undef private
#include <cstdio>
#include <vector>
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); std::vector<uint8_t> g;
    fseek(f, 0, SEEK_END); g.resize(ftell(f)); fseek(f, 0, SEEK_SET); fread(g.data(), 1, g.size(), f); fclose(f);
    auto* s = new Soundfont; s->begin(48000, 16);
    sf2::SF2Parser p; sf2::SoundFont sf; p.parseFromMemory(g.data(), g.size(), sf); s->loadSF2Parsed(sf);
    sf2::Zone z[64];
    const int vels[] = {30, 100, 127};
    for (auto& pr : s->soundFont_.presets) {
        for (int key = 0; key < 128; key += 4) for (int vel : vels) {
            int n = s->collectZones(pr, key, vel, z, 64);
            for (int i = 0; i < n; i++)
                printf("%d:%d k%d v%d s%d tune%d/%d/%d env%d/%d/%d/%d/%d/%d att%d pan%d rv%d ch%d\n",
                       pr.bank, pr.program, key, vel, z[i].sampleIndex,
                       z[i].coarseTune, z[i].fineTune, z[i].scaleTuning,
                       z[i].volEnvDelay, z[i].volEnvAttack, z[i].volEnvHold, z[i].volEnvDecay,
                       z[i].volEnvSustain, z[i].volEnvRelease,
                       z[i].initialAttenuation, z[i].pan, z[i].reverbSend, z[i].chorusSend);
        }
    }
}
