// ステレオリバーブのホストテスト（x86/ARM、SIMDなしのCフォールバック経路）
//
//   c++ -std=c++17 -O2 -I lib/ESP32Soundfont/src test/test_reverb_stereo.cpp -o /tmp/t && /tmp/t
//
// Reverb.cpp を直接includeして static なフィルター関数にも触れる。

#include "Reverb.cpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <vector>

static int g_fail = 0;

static void check(bool ok, const char* name, const char* detail = "") {
    printf("  [%s] %s%s%s\n", ok ? " OK " : "FAIL", name,
           detail[0] ? " : " : "", detail);
    if (!ok) g_fail++;
}

static bool finite_all(const float* p, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!std::isfinite(p[i])) return false;
    return true;
}

static double energy(const float* p, size_t n) {
    double e = 0.0;
    for (size_t i = 0; i < n; i++) e += (double)p[i] * p[i];
    return e;
}

static double peak(const float* p, size_t n) {
    double m = 0.0;
    for (size_t i = 0; i < n; i++) m = std::max(m, (double)std::fabs(p[i]));
    return m;
}

// LとRの相関係数（1.0=完全に同じ、0.0=無相関）
static double correlation(const float* a, const float* b, size_t n) {
    double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
    for (size_t i = 0; i < n; i++) {
        sa += a[i]; sb += b[i];
        saa += (double)a[i] * a[i];
        sbb += (double)b[i] * b[i];
        sab += (double)a[i] * b[i];
    }
    double ca = saa - sa * sa / n, cb = sbb - sb * sb / n;
    double cab = sab - sa * sb / n;
    if (ca <= 0 || cb <= 0) return 0.0;
    return cab / std::sqrt(ca * cb);
}

// インパルスを入れて numFrames 分のレスポンスを取る
struct Response {
    std::vector<float> l, r;
};

static Response impulse_response(float width, size_t total,
                                 float roomSize = 1.5f, float damping = 0.8f,
                                 float wet = 1.5f, uint32_t block = 256) {
    Reverb rv;
    rv.init(48000.0f);
    rv.setRoomSize(roomSize);
    rv.setDamping(damping);
    rv.setWet(wet);
    rv.setWidth(width);

    Response out;
    out.l.resize(total, 0.0f);
    out.r.resize(total, 0.0f);

    std::vector<float> bl(block), br(block);
    bool first = true;
    for (size_t off = 0; off < total; off += block) {
        std::fill(bl.begin(), bl.end(), 0.0f);
        std::fill(br.begin(), br.end(), 0.0f);
        if (first) { bl[0] = 1.0f; br[0] = 1.0f; first = false; }
        rv.process(bl.data(), br.data(), block);
        size_t n = std::min((size_t)block, total - off);
        memcpy(&out.l[off], bl.data(), n * sizeof(float));
        memcpy(&out.r[off], br.data(), n * sizeof(float));
    }
    return out;
}

// ---------------------------------------------------------------
int main() {
    const size_t N = 48000 * 3;  // 3秒

    // ===========================================================
    printf("\n1) バンドパスとオールパスの可換性（LTIなので順序を入れ替えても同じはず）\n");
    // ステレオ化で「コム→バンドパス→オールパス」に並べ替えた根拠の検証
    {
        const size_t n = 4096;
        std::vector<float> x(n, 0.0f);
        for (size_t i = 0; i < n; i++)
            x[i] = std::sin(i * 0.05f) * std::exp(-(float)i / 500.0f);

        std::vector<float> bufA(n), bufB(n);
        std::vector<float> mem1(4096, 0.0f), mem2(4096, 0.0f);

        // A: allpass -> bandpass
        ReverbFeedbackFilter ap{mem1.data(), mem1.data(), ALLPASS_G, mem1.data() + 480};
        ReverbBiquadFilter bp = setupBandpass(48000.0f, 2500.0f, 1.0f);
        reverb_allpass_process(x.data(), bufA.data(), &ap, n);
        reverb_bandpass_process(bufA.data(), bufA.data(), &bp, n);

        // B: bandpass -> allpass
        ReverbFeedbackFilter ap2{mem2.data(), mem2.data(), ALLPASS_G, mem2.data() + 480};
        ReverbBiquadFilter bp2 = setupBandpass(48000.0f, 2500.0f, 1.0f);
        reverb_bandpass_process(x.data(), bufB.data(), &bp2, n);
        reverb_allpass_process(bufB.data(), bufB.data(), &ap2, n);

        double maxdiff = 0.0, ref = peak(bufA.data(), n);
        for (size_t i = 0; i < n; i++)
            maxdiff = std::max(maxdiff, (double)std::fabs(bufA[i] - bufB[i]));
        char d[128];
        snprintf(d, sizeof d, "最大誤差 %.3e (信号ピーク %.3f, 相対 %.2e)",
                 maxdiff, ref, maxdiff / ref);
        check(maxdiff / ref < 1e-5, "順序入れ替えで結果が一致", d);
    }

    // ===========================================================
    printf("\n2) width=0 は完全モノラル（ステレオ化前と同じ挙動）\n");
    {
        Response m = impulse_response(0.0f, N);
        bool identical = (memcmp(m.l.data(), m.r.data(), N * sizeof(float)) == 0);
        check(identical, "L と R がビット単位で一致");
        check(finite_all(m.l.data(), N), "NaN/Inf なし");
        char d[128];
        snprintf(d, sizeof d, "エネルギー %.4f, ピーク %.4f",
                 energy(m.l.data(), N), peak(m.l.data(), N));
        check(energy(m.l.data(), N) > 0.0, "残響が出ている", d);
    }

    // ===========================================================
    printf("\n3) width=1 でステレオに分離する\n");
    Response s = impulse_response(1.0f, N);
    {
        check(finite_all(s.l.data(), N) && finite_all(s.r.data(), N),
              "NaN/Inf なし");
        bool differ = (memcmp(s.l.data(), s.r.data(), N * sizeof(float)) != 0);
        check(differ, "L と R が異なる");

        // テール部分（初期反射を除く）の相関を見る
        size_t off = 4800;  // 0.1秒以降
        double c = correlation(&s.l[off], &s.r[off], N - off);
        char d[128];
        snprintf(d, sizeof d, "相関係数 %.4f", c);
        check(c < 0.9, "L/R が十分に非相関（相関 < 0.9）", d);
        check(c > 0.0, "コム共有ぶんの相関は残る（> 0.0、破綻していない）", d);

        double el = energy(s.l.data(), N), er = energy(s.r.data(), N);
        snprintf(d, sizeof d, "L=%.4f R=%.4f 比 %.3f", el, er, er / el);
        check(er / el > 0.6 && er / el < 1.7, "左右のエネルギーが同程度", d);
    }

    // ===========================================================
    printf("\n4) モノラル互換性（Cardputer ADV は L+R をダウンミックスする）\n");
    {
        Response m = impulse_response(0.0f, N);
        std::vector<float> mid(N);
        for (size_t i = 0; i < N; i++) mid[i] = (s.l[i] + s.r[i]) * 0.5f;

        double emid = energy(mid.data(), N);
        double emono = energy(m.l.data(), N);
        char d[160];
        snprintf(d, sizeof d, "ステレオをmonoに畳んだエネルギー %.4f / 本来のmono %.4f = %.3f",
                 emid, emono, emid / emono);
        // 位相打ち消しで痩せていないか（0.5倍を下回るなら要注意）
        check(emid / emono > 0.5, "ダウンミックスで残響が痩せない", d);
        check(peak(mid.data(), N) > 0.0 && finite_all(mid.data(), N),
              "ダウンミックス結果が健全");
    }

    // ===========================================================
    printf("\n5) パラメータ全域での安定性\n");
    {
        const float rooms[] = {0.0f, 0.5f, 1.0f, 2.0f, 3.0f};
        const float damps[] = {0.0f, 0.5f, 1.0f};
        const float widths[] = {0.0f, 0.5f, 1.0f};
        bool allok = true;
        double worstPeak = 0.0;
        char worst[128] = "";
        for (float room : rooms)
            for (float damp : damps)
                for (float w : widths) {
                    Response r = impulse_response(w, 48000, room, damp, 4.0f);
                    bool ok = finite_all(r.l.data(), r.l.size()) &&
                              finite_all(r.r.data(), r.r.size());
                    double pk = std::max(peak(r.l.data(), r.l.size()),
                                         peak(r.r.data(), r.r.size()));
                    if (pk > worstPeak) {
                        worstPeak = pk;
                        snprintf(worst, sizeof worst,
                                 "room=%.1f damp=%.1f width=%.1f peak=%.3f",
                                 room, damp, w, pk);
                    }
                    if (!ok || pk > 100.0) {
                        printf("    NG: room=%.1f damp=%.1f width=%.1f finite=%d peak=%.3f\n",
                               room, damp, w, (int)ok, pk);
                        allok = false;
                    }
                }
        check(allok, "45通り(room5×damp3×width3)すべて有限かつ発散なし", worst);
    }

    // ===========================================================
    printf("\n6) 残響が減衰して終わる（発振していない）\n");
    {
        double head = energy(&s.l[0], 24000);              // 0.0-0.5秒
        double tail = energy(&s.l[N - 24000], 24000);      // 2.5-3.0秒
        char d[128];
        snprintf(d, sizeof d, "前半0.5秒 %.5f -> 後半0.5秒 %.5f", head, tail);
        check(tail < head, "後半のほうがエネルギーが小さい", d);
        check(tail > 0.0, "テールが残っている（途中で切れていない）", d);
    }

    // ===========================================================
    printf("\n7) メモリ使用量\n");
    {
        size_t combFloats = 0, apL = 0, apR = 0;
        for (int i = 0; i < 4; i++) combFloats += filterStride(COMB_BASIS[i]);
        for (int i = 0; i < 3; i++) apL += filterStride(ALLPASS_BASIS[i]);
        for (int i = 0; i < 3; i++) apR += filterStride(ALLPASS_BASIS_R[i]);
        size_t total = reverbTotalFloats();
        printf("    コム(共有)     : %6zu float = %6.1f KB\n", combFloats, combFloats * 4 / 1024.0);
        printf("    オールパス L   : %6zu float = %6.1f KB\n", apL, apL * 4 / 1024.0);
        printf("    オールパス R   : %6zu float = %6.1f KB  <- ステレオ化の増分\n",
               apR, apR * 4 / 1024.0);
        printf("    合計           : %6zu float = %6.1f KB\n", total, total * 4 / 1024.0);
        printf("    (完全複製なら %6.1f KB だったので %.1f KB 節約)\n",
               (combFloats + apL) * 2 * 4 / 1024.0,
               ((combFloats + apL) * 2 - total) * 4 / 1024.0);
        check(total == combFloats + apL + apR, "確保量の内訳が一致");
        char d[128];
        snprintf(d, sizeof d, "増分 %.1f KB", apR * 4 / 1024.0);
        check(apR * 4 < 8 * 1024, "ステレオ化の増分が 8KB 未満", d);
    }

    // ===========================================================
    // 注意: ホストはスカラー実行なので比率は実機と一致しない。
    // 実機(ESP32-S3/SIMD)の実測は モノラル71.5us -> ステレオ105.5us (+34us, 1.48倍)。
    // ここは「桁が変わるような退行がないか」を見るための緩い上限チェック。
    printf("\n8) CPUコスト（ホストのスカラー実行での相対比較・実機とは比率が異なる）\n");
    {
        const uint32_t block = 256;
        const int iters = 4000;
        auto bench = [&](float width) {
            Reverb rv;
            rv.init(48000.0f);
            rv.setRoomSize(1.5f); rv.setDamping(0.8f);
            rv.setWet(1.5f); rv.setWidth(width);
            std::vector<float> l(block, 0.0f), r(block, 0.0f);
            l[0] = r[0] = 1.0f;
            auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < iters; i++) rv.process(l.data(), r.data(), block);
            auto t1 = std::chrono::steady_clock::now();
            return std::chrono::duration<double, std::micro>(t1 - t0).count() / iters;
        };
        double mono = bench(0.0f);
        double stereo = bench(1.0f);
        printf("    width=0 (モノラル): %7.2f us/block\n", mono);
        printf("    width=1 (ステレオ): %7.2f us/block  -> %.2f 倍\n", stereo, stereo / mono);
        char d[128];
        snprintf(d, sizeof d, "%.2f 倍", stereo / mono);
        check(stereo / mono < 1.8, "ステレオ化のコスト増が 1.8倍未満", d);
    }

    printf("\n%s (失敗 %d 件)\n", g_fail ? "=== FAILED ===" : "=== ALL PASSED ===", g_fail);
    return g_fail ? 1 : 0;
}
