# -*- coding: utf-8 -*-
"""README用のGM音源マップを、実際に載っているSF2の内容から生成する

    python3 tools/gen_gm_map.py /tmp/gm_map.md

出力をREADME.mdの「## 付録: GM音源マップ」以降と差し替える。
SF2を別のものに差し替えたら再生成すること。
"""
import sys
sys.path.insert(0, "tools")
import sf2_envelope as E

GM = """Acoustic Grand Piano|Bright Acoustic Piano|Electric Grand Piano|Honky-tonk Piano|
Electric Piano 1|Electric Piano 2|Harpsichord|Clavi|Celesta|Glockenspiel|Music Box|Vibraphone|
Marimba|Xylophone|Tubular Bells|Dulcimer|Drawbar Organ|Percussive Organ|Rock Organ|Church Organ|
Reed Organ|Accordion|Harmonica|Tango Accordion|Acoustic Guitar (nylon)|Acoustic Guitar (steel)|
Electric Guitar (jazz)|Electric Guitar (clean)|Electric Guitar (muted)|Overdriven Guitar|
Distortion Guitar|Guitar Harmonics|Acoustic Bass|Electric Bass (finger)|Electric Bass (pick)|
Fretless Bass|Slap Bass 1|Slap Bass 2|Synth Bass 1|Synth Bass 2|Violin|Viola|Cello|Contrabass|
Tremolo Strings|Pizzicato Strings|Orchestral Harp|Timpani|String Ensemble 1|String Ensemble 2|
SynthStrings 1|SynthStrings 2|Choir Aahs|Voice Oohs|Synth Voice|Orchestra Hit|Trumpet|Trombone|
Tuba|Muted Trumpet|French Horn|Brass Section|SynthBrass 1|SynthBrass 2|Soprano Sax|Alto Sax|
Tenor Sax|Baritone Sax|Oboe|English Horn|Bassoon|Clarinet|Piccolo|Flute|Recorder|Pan Flute|
Blown Bottle|Shakuhachi|Whistle|Ocarina|Lead 1 (square)|Lead 2 (sawtooth)|Lead 3 (calliope)|
Lead 4 (chiff)|Lead 5 (charang)|Lead 6 (voice)|Lead 7 (fifths)|Lead 8 (bass + lead)|
Pad 1 (new age)|Pad 2 (warm)|Pad 3 (polysynth)|Pad 4 (choir)|Pad 5 (bowed)|Pad 6 (metallic)|
Pad 7 (halo)|Pad 8 (sweep)|FX 1 (rain)|FX 2 (soundtrack)|FX 3 (crystal)|FX 4 (atmosphere)|
FX 5 (brightness)|FX 6 (goblins)|FX 7 (echoes)|FX 8 (sci-fi)|Sitar|Banjo|Shamisen|Koto|Kalimba|
Bag pipe|Fiddle|Shanai|Tinkle Bell|Agogo|Steel Drums|Woodblock|Taiko Drum|Melodic Tom|Synth Drum|
Reverse Cymbal|Guitar Fret Noise|Breath Noise|Seashore|Bird Tweet|Telephone Ring|Helicopter|
Applause|Gunshot""".replace("\n", "").split("|")
assert len(GM) == 128, len(GM)

FAMILIES = [
    "ピアノ", "クロマチック・パーカッション", "オルガン", "ギター",
    "ベース", "ストリングス", "アンサンブル", "ブラス",
    "リード（木管）", "パイプ", "シンセ・リード", "シンセ・パッド",
    "シンセ・エフェクト", "エスニック", "パーカッシブ", "効果音",
]

NOTE = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
def note_name(k):           # C4 = 60
    return f"{NOTE[k % 12]}{k // 12 - 1}"

sf = E.Sf2File(open("data/TimGM6mb.sf2", "rb").read())
sf2names = {(b, p): n for b, p, n, *_ in E.preset_list(sf)}

out = []
w = out.append
w("## 付録: GM音源マップ")
w("")
w("搭載SoundFont **TimGM6mb.sf2** に実際に入っている音色の一覧。")
w("GM Level 1 の128音色とドラムキット8種をすべて備えている。")
w("")
w("この節は `tools/gen_gm_map.py` がSF2を解析して生成している。")
w("SF2を差し替えたら再生成すること。")
w("")
w("プログラム番号は **MIDIで送る値（0〜127）** で表記している。")
w("機材によっては 1〜128 で表示されるので、その場合は表の値に +1 する。")
w("")
w("```")
w("プログラムチェンジ:  0xC0 | ch,  program       (例: ch1をPiano 1 -> C0 00)")
w("ドラムは ch10 (0-origin で ch=9) が起動時からバンク128 (Soundfont.cpp:44)")
w("他chをドラムにする:  CC#0 = 1  (bank = MSB<<7 なので 1 -> 128 になる)")
w("ドラムchをメロディに:  CC#0 = 0")
w("```")
w("")
w("プログラムチェンジではコントローラはリセットされない（GM準拠）。")
w("A/D/Rオフセット(CC#72/73/75)を戻すには CC#121 (Reset All Controllers) を送る。")
w("")
w("### メロディ音色（bank 0）")
w("")

for fi in range(16):
    w(f"#### {fi * 8}-{fi * 8 + 7} {FAMILIES[fi]}")
    w("")
    w("| prog | GM音色名 | TimGM6mb のプリセット名 |")
    w("|-----:|----------|------------------------|")
    for p in range(fi * 8, fi * 8 + 8):
        sfn = sf2names.get((0, p), "-")
        same = "〃" if sfn.lower().replace(" ", "") == GM[p].lower().replace(" ", "") else sfn
        w(f"| {p} | {GM[p]} | {same} |")
    w("")

# --- ドラムキット ---
kits = sorted([(p, n) for (b, p), n in sf2names.items() if b == 128])
w("### ドラムキット（bank 128）")
w("")
w("ch10 でプログラムチェンジを送るとキットが切り替わる。")
w("")
w("| prog | キット名 | 備考 |")
w("|-----:|----------|------|")
NOTES_KIT = {
    0: "GM標準キット", 8: "ルーム（残響多め）", 16: "パワー（ゲートリバーブ系）",
    24: "エレクトロニック", 25: "TR-808", 32: "ジャズ", 40: "ブラシ",
    48: "オーケストラ（ティンパニ等）",
}
for p, n in kits:
    w(f"| {p} | {n} | {NOTES_KIT.get(p, '')} |")
w("")
w("全キットとも **キー27〜87** をカバーしている（Orchestra のみ 27〜88）。")
w("")
w("> **注意: 機材の表示は +1 されていることが多い**")
w("> 例えば Orchestra はワイヤ値 48 なので、1〜128表記の機材では **49** を選ぶ。")
w("> 48を選ぶとワイヤ値47が送られ、該当キットが無いため Standard に落ちる。")
w("")
w("上表にない番号を選んだ場合は Standard キット(128:0)にフォールバックする。")
w("実際にどのプリセットに解決されたかは、プログラムチェンジ時のシリアルログで確認できる。")
w("")
w("```")
w("[prog] ch10 bank=128 program=47 -> Standard     <- 該当キットが無いのでStandard")
w("[prog] ch10 bank=128 program=48 -> Orchestra")
w("```")
w("")

# --- ドラムのキー割り当て ---
pi = E.find_preset(sf, 128, 0)
zones = {}
for klo, khi, iname, a, d, r in E.zone_details(sf, pi):
    for k in range(klo, khi + 1):
        zones.setdefault(k, r)

w("### ドラムのキー割り当て（GMパーカッション）")
w("")
w("リリース値は Standard キットの実測（`tools/sf2_envelope.py --drums 128:0` で確認できる）。")
w("")
w("| key | 音名 | 打楽器名 | リリース |")
w("|----:|------|----------|---------:|")
for k in range(27, 88):
    nm = E.GM_DRUM_NAMES.get(k, "")
    if not nm:
        continue
    rel = zones.get(k)
    rels = f"{rel:.2f}s" if rel is not None else "-"
    w(f"| {k} | {note_name(k)} | {nm} | {rels} |")
w("")
w("キー35〜81 が GM Level 1 の標準範囲で、27〜34 と 82〜87 は GS/XG 拡張ぶん。")

open(sys.argv[1], "w", encoding="utf-8").write("\n".join(out) + "\n")
print(f"生成: {len(out)} 行")
