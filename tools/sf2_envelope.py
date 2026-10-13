#!/usr/bin/env python3
"""
SF2 ボリュームエンベロープ書き換えツール

SoundFont(.sf2) のインストゥルメントゾーン内 volume envelope ジェネレータ
(attack/decay/release) を直接書き換えて、音色ごとのデフォルト挙動を変更する。

なぜ instrument レベルなのか:
  SF2仕様ではプリセットレベルのジェネレータは instrument 値への「加算オフセット」
  だが、本プロジェクトのファーム(Soundfont.cpp の collectZonesLazy)は
  instrument ゾーンの値のみを使い、プリセット側の値を無視する。
  よって実機に効かせるには igen(instrument generator)を直接書き換える必要がある。

使い方:
  # 1) 現状確認: リリースが長い順に音色一覧を出す
  python3 tools/sf2_envelope.py data/TimGM6mb.sf2 --list --sort release

  # 1b) ドラムキットの打楽器1つずつのエンベロープを見る
  python3 tools/sf2_envelope.py data/TimGM6mb.sf2 --drums 128:0

  # 2) 下の RULES を編集してから書き出し
  python3 tools/sf2_envelope.py data/TimGM6mb.sf2 -o data/TimGM6mb_edited.sf2

  # 3) 差分だけ確認(書き出さない)
  python3 tools/sf2_envelope.py data/TimGM6mb.sf2 --dry-run
"""

import argparse
import math
import re
import struct
import sys
from collections import defaultdict

# ============================================================
# 調整ルール表 (ここを直接編集する)
# ============================================================
#
# マッチ条件 (いずれか / 複数指定はAND):
#   "preset": (bank, program)  または [(bank, program), ...]
#   "bank":   int
#   "program": int または range(...) または [int, ...]
#   "name":   プリセット名に対する正規表現 (大文字小文字無視)
#   "key":    MIDIノート番号 int / range(...) / [int, ...] / "C1" 等の音名
#             ドラムキット(bank128)で打楽器1つずつを狙うときに使う。
#             ゾーンのkeyRangeがこの範囲と重なるものだけを対象にする。
#
# 操作 (時間は「秒」で指定。複数指定可、max→scale→sec の順に評価):
#   "release_max": 0.4    リリースが0.4秒を超える音色だけ0.4秒に切り詰める
#   "decay_max":   2.0    同上(ディケイ)
#   "attack_max":  0.05
#   "release_scale": 0.5  リリース時間を半分にする
#   "decay_scale":   0.8
#   "attack_scale":  1.0
#   "release_sec": 0.3    リリースを問答無用で0.3秒にする
#   "decay_sec":   1.5
#   "attack_sec":  0.01
#
# 注意: ファーム側(Voice.cpp)でリリースは3秒上限のクランプが既にかかっている。
#       3秒より長い値を設定しても実機では3秒で頭打ちになる。
#
RULES = [
    # --- 例: 全体的にリリースを1.0秒で頭打ちにする ---
    # {"bank": 0, "release_max": 1.0},

    # --- 例: ストリングス系のリリースを短く ---
    # {"program": range(40, 52), "release_max": 0.4},

    # --- 例: 特定音色をピンポイントで ---
    # {"preset": (0, 48), "release_max": 0.3, "decay_scale": 0.7},
    # {"name": r"Pad|Halo|Sweep", "release_max": 0.8},
]

# ============================================================
# SF2 ジェネレータ定義
# ============================================================
GEN_ATTACK_VOL  = 34
GEN_DECAY_VOL   = 36
GEN_RELEASE_VOL = 38
GEN_INSTRUMENT  = 41
GEN_KEY_RANGE   = 43
GEN_VEL_RANGE   = 44
GEN_SAMPLE_ID   = 53

# SF2既定値(timecents)。-12000tc = 1ms ≒ 実質ゼロ
TC_DEFAULT = -12000
TC_MIN, TC_MAX = -12000, 8000

ENV_GENS = {
    "attack":  GEN_ATTACK_VOL,
    "decay":   GEN_DECAY_VOL,
    "release": GEN_RELEASE_VOL,
}

# GM パーカッションキー名 (bank 128)
GM_DRUM_NAMES = {
    27: "High Q", 28: "Slap", 29: "Scratch Push", 30: "Scratch Pull",
    31: "Sticks", 32: "Square Click", 33: "Metronome Click", 34: "Metronome Bell",
    35: "Acoustic Bass Drum", 36: "Bass Drum 1", 37: "Side Stick", 38: "Acoustic Snare",
    39: "Hand Clap", 40: "Electric Snare", 41: "Low Floor Tom", 42: "Closed Hi-Hat",
    43: "High Floor Tom", 44: "Pedal Hi-Hat", 45: "Low Tom", 46: "Open Hi-Hat",
    47: "Low-Mid Tom", 48: "Hi-Mid Tom", 49: "Crash Cymbal 1", 50: "High Tom",
    51: "Ride Cymbal 1", 52: "Chinese Cymbal", 53: "Ride Bell", 54: "Tambourine",
    55: "Splash Cymbal", 56: "Cowbell", 57: "Crash Cymbal 2", 58: "Vibraslap",
    59: "Ride Cymbal 2", 60: "Hi Bongo", 61: "Low Bongo", 62: "Mute Hi Conga",
    63: "Open Hi Conga", 64: "Low Conga", 65: "High Timbale", 66: "Low Timbale",
    67: "High Agogo", 68: "Low Agogo", 69: "Cabasa", 70: "Maracas",
    71: "Short Whistle", 72: "Long Whistle", 73: "Short Guiro", 74: "Long Guiro",
    75: "Claves", 76: "Hi Wood Block", 77: "Low Wood Block", 78: "Mute Cuica",
    79: "Open Cuica", 80: "Mute Triangle", 81: "Open Triangle", 82: "Shaker",
    83: "Jingle Bell", 84: "Bell Tree", 85: "Castanets", 86: "Mute Surdo",
    87: "Open Surdo",
}

_NOTE_RE = re.compile(r"^([A-Ga-g])([#b]?)(-?\d+)$")
_NOTE_BASE = {"c": 0, "d": 2, "e": 4, "f": 5, "g": 7, "a": 9, "b": 11}


def parse_key(k):
    """MIDIノート番号 int / "C1" 等の音名 を int に変換する (C4=60表記)"""
    if isinstance(k, int):
        return k
    m = _NOTE_RE.match(str(k).strip())
    if not m:
        raise ValueError(f"キー指定を解釈できない: {k!r}")
    base = _NOTE_BASE[m.group(1).lower()]
    base += {"": 0, "#": 1, "b": -1}[m.group(2)]
    return base + (int(m.group(3)) + 1) * 12


def key_set(spec):
    """ルールの "key" 指定を set(int) に展開する"""
    if isinstance(spec, (int, str)):
        return {parse_key(spec)}
    return {parse_key(k) for k in spec}


def zone_key_range(genlist, global_genlist):
    for g, v in genlist:
        if g == GEN_KEY_RANGE:
            return v & 0xFF, (v >> 8) & 0xFF
    if global_genlist is not None:
        for g, v in global_genlist:
            if g == GEN_KEY_RANGE:
                return v & 0xFF, (v >> 8) & 0xFF
    return 0, 127


def tc_to_sec(tc):
    if tc <= TC_DEFAULT:
        return 0.0
    return 2.0 ** (tc / 1200.0)


def sec_to_tc(sec):
    if sec <= 0.0:
        return TC_DEFAULT
    tc = int(round(1200.0 * math.log2(sec)))
    return max(TC_MIN, min(TC_MAX, tc))


# ============================================================
# RIFF パーサ
# ============================================================
class Sf2File:
    def __init__(self, data):
        self.data = bytearray(data)
        if data[0:4] != b"RIFF" or data[8:12] != b"sfbk":
            raise ValueError("RIFF/sfbk ヘッダが見つからない")
        self.chunks = {}      # 名前 -> (offset, size)  (pdta配下のみ)
        self.pdta_range = None
        self._cache = {}      # 解析結果のメモ化(GUIから何度も参照するため)
        self._scan()

    def _scan(self):
        d = self.data
        pos, end = 12, 8 + struct.unpack_from("<I", d, 4)[0]
        while pos + 8 <= end:
            cid = bytes(d[pos:pos + 4])
            size = struct.unpack_from("<I", d, pos + 4)[0]
            body = pos + 8
            if cid == b"LIST":
                ltype = bytes(d[body:body + 4])
                if ltype == b"pdta":
                    self.pdta_range = (pos, size)
                    p, pend = body + 4, body + size
                    while p + 8 <= pend:
                        sid = bytes(d[p:p + 4]).decode("ascii", "replace")
                        ssize = struct.unpack_from("<I", d, p + 4)[0]
                        self.chunks[sid] = (p + 8, ssize)
                        p += 8 + ssize + (ssize & 1)
            pos += 8 + size + (size & 1)
        for need in ("phdr", "pbag", "pgen", "inst", "ibag", "igen", "shdr"):
            if need not in self.chunks:
                raise ValueError(f"pdtaに {need} チャンクがない")

    def _records(self, name, rec_size):
        key = ("rec", name)
        if key in self._cache:
            return self._cache[key]
        off, size = self.chunks[name]
        n = size // rec_size
        out = [bytes(self.data[off + i * rec_size: off + (i + 1) * rec_size])
               for i in range(n)]
        self._cache[key] = out
        return out

    # --- 構造体アクセサ ---
    def presets(self):
        if "presets" in self._cache:
            return self._cache["presets"]
        """[(name, bank, program, bag_start, bag_end)] 末尾EOPは除く"""
        recs = self._records("phdr", 38)
        out = []
        for i in range(len(recs) - 1):
            name = recs[i][0:20].split(b"\0")[0].decode("ascii", "replace")
            prog, bank, bagndx = struct.unpack_from("<HHH", recs[i], 20)
            nxt = struct.unpack_from("<H", recs[i + 1], 24)[0]
            out.append((name, bank, prog, bagndx, nxt))
        self._cache["presets"] = out
        return out

    def instruments(self):
        if "instruments" in self._cache:
            return self._cache["instruments"]
        """[(name, bag_start, bag_end)] 末尾EOIは除く"""
        recs = self._records("inst", 22)
        out = []
        for i in range(len(recs) - 1):
            name = recs[i][0:20].split(b"\0")[0].decode("ascii", "replace")
            bagndx = struct.unpack_from("<H", recs[i], 20)[0]
            nxt = struct.unpack_from("<H", recs[i + 1], 20)[0]
            out.append((name, bagndx, nxt))
        self._cache["instruments"] = out
        return out

    def bags(self, name):
        key = ("bags", name)
        if key not in self._cache:
            self._cache[key] = [struct.unpack("<HH", r)[0]
                                for r in self._records(name, 4)]
        return self._cache[key]

    def gens(self, name):
        """[(genOper, raw_u16)]"""
        key = ("gens", name)
        if key not in self._cache:
            self._cache[key] = [struct.unpack("<HH", r)
                                for r in self._records(name, 4)]
        return self._cache[key]


def s16(u):
    return u - 0x10000 if u >= 0x8000 else u


def u16(s):
    return s & 0xFFFF


# ============================================================
# ゾーン展開
# ============================================================
def instrument_zones(sf, ibag, igen, bag_start, bag_end):
    """インストゥルメントのゾーンを [(bag_index, [(gen,raw)...])] で返す"""
    zones = []
    for b in range(bag_start, bag_end):
        gs = ibag[b]
        ge = ibag[b + 1] if b + 1 < len(ibag) else len(igen)
        zones.append((b, igen[gs:ge]))
    return zones


def zone_has_sample(genlist):
    return any(g == GEN_SAMPLE_ID for g, _ in genlist)


def effective_tc(genlist, global_genlist, gen_id):
    for g, v in genlist:
        if g == gen_id:
            return s16(v)
    if global_genlist is not None:
        for g, v in global_genlist:
            if g == gen_id:
                return s16(v)
    return TC_DEFAULT


# ============================================================
# ルールマッチ
# ============================================================
def rule_matches(rule, name, bank, program):
    if "preset" in rule:
        tgt = rule["preset"]
        if isinstance(tgt, tuple):
            tgt = [tgt]
        if (bank, program) not in tgt:
            return False
    if "bank" in rule and bank != rule["bank"]:
        return False
    if "program" in rule:
        p = rule["program"]
        if isinstance(p, int):
            if program != p:
                return False
        elif program not in p:
            return False
    if "name" in rule and not re.search(rule["name"], name, re.IGNORECASE):
        return False
    return True


def apply_rule_to_tc(rule, kind, tc):
    """ルールを1つのtimecents値に適用して新しい値を返す"""
    sec = tc_to_sec(tc)
    new = sec
    if f"{kind}_max" in rule:
        new = min(new, rule[f"{kind}_max"])
    if f"{kind}_scale" in rule:
        new = new * rule[f"{kind}_scale"]
    if f"{kind}_sec" in rule:
        new = rule[f"{kind}_sec"]
    if abs(new - sec) < 1e-9:
        return tc
    return sec_to_tc(new)


# ============================================================
# メイン処理
# ============================================================
def build_preset_instrument_map(sf):
    """preset index -> set(instrument index), instrument index -> set(preset index)"""
    if sf._cache.get("pmap") is not None:
        return sf._cache["pmap"]
    pbag = sf.bags("pbag")
    pgen = sf.gens("pgen")
    p2i = defaultdict(set)
    i2p = defaultdict(set)
    for pi, (name, bank, prog, bs, be) in enumerate(sf.presets()):
        for b in range(bs, be):
            gs = pbag[b]
            ge = pbag[b + 1] if b + 1 < len(pbag) else len(pgen)
            for g, v in pgen[gs:ge]:
                if g == GEN_INSTRUMENT:
                    p2i[pi].add(v)
                    i2p[v].add(pi)
    sf._cache["pmap"] = (p2i, i2p)
    return p2i, i2p


# ============================================================
# 公開API (CLI / GUI 双方から使う)
# ============================================================
def find_preset(sf, bank, program):
    """(bank, program) に一致するプリセットindexを返す。無ければNone"""
    for pi, (name, b, prog, bs, be) in enumerate(sf.presets()):
        if b == bank and prog == program:
            return pi
    return None


def zone_details(sf, pi):
    """プリセットpiの発音ゾーンを [(keyLo, keyHi, instrument名, atk秒, dec秒, rel秒)] で返す"""
    p2i, _ = build_preset_instrument_map(sf)
    ibag = sf.bags("ibag")
    igen = sf.gens("igen")
    insts = sf.instruments()

    rows = []
    for ii in sorted(p2i[pi]):
        if ii >= len(insts):
            continue
        iname, ibs, ibe = insts[ii]
        zones = instrument_zones(sf, ibag, igen, ibs, ibe)
        gz = None
        if zones and not zone_has_sample(zones[0][1]):
            gz = zones[0][1]
            zones = zones[1:]
        for _, gl in zones:
            if not zone_has_sample(gl):
                continue
            klo, khi = zone_key_range(gl, gz)
            rows.append((klo, khi, iname,
                         tc_to_sec(effective_tc(gl, gz, GEN_ATTACK_VOL)),
                         tc_to_sec(effective_tc(gl, gz, GEN_DECAY_VOL)),
                         tc_to_sec(effective_tc(gl, gz, GEN_RELEASE_VOL))))
    return rows


def preset_list(sf):
    """[(bank, program, name, atk最大, dec最大, rel最大, instrument数)] を返す"""
    p2i, _ = build_preset_instrument_map(sf)
    out = []
    for pi, (name, bank, prog, bs, be) in enumerate(sf.presets()):
        rows = zone_details(sf, pi)
        if not rows:
            continue
        out.append((bank, prog, name,
                    max(r[3] for r in rows), max(r[4] for r in rows),
                    max(r[5] for r in rows), len(p2i[pi])))
    return out


def plan_edits(sf, rules, warn=None):
    """rules を適用した結果を計算する。ファイルへは書き込まない。

    returns (changes, zone_gens)
      changes   : [(instrument名, keyLo, keyHi, kind, 旧秒, 新秒)]
      zone_gens : 変更後の igen ゾーン配列。build_sf2() に渡す
    """
    if warn is None:
        def warn(_msg):
            pass

    presets = sf.presets()
    insts = sf.instruments()
    p2i, i2p = build_preset_instrument_map(sf)

    inst_rules = defaultdict(list)
    matched_presets = set()
    for pi, (name, bank, prog, bs, be) in enumerate(presets):
        for rule in rules:
            if rule_matches(rule, name, bank, prog):
                matched_presets.add(pi)
                for ii in p2i[pi]:
                    inst_rules[ii].append(rule)

    # 複数プリセットから共有されている instrument の警告
    for ii, rs in sorted(inst_rules.items()):
        others = i2p[ii] - matched_presets
        if others:
            onames = ", ".join(f"{presets[p][1]}:{presets[p][2]} {presets[p][0]}"
                               for p in sorted(others)[:4])
            more = "..." if len(others) > 4 else ""
            warn(f"instrument '{insts[ii][0]}' は対象外プリセットからも参照されています "
                 f"-> {onames}{more}  (そちらの音色も変化します)")

    ibag = sf.bags("ibag")
    igen = sf.gens("igen")
    zone_gens = []
    for b in range(len(ibag)):
        gs = ibag[b]
        ge = ibag[b + 1] if b + 1 < len(ibag) else len(igen)
        zone_gens.append(list(igen[gs:ge]))

    changes = []
    for ii, rs in sorted(inst_rules.items()):
        if ii >= len(insts):
            continue
        iname, ibs, ibe = insts[ii]
        gz = None
        zbags = list(range(ibs, ibe))
        if zbags and not zone_has_sample(zone_gens[zbags[0]]):
            gz = zone_gens[zbags[0]]
            zbags = zbags[1:]
        for b in zbags:
            gl = zone_gens[b]
            if not zone_has_sample(gl):
                continue
            klo, khi = zone_key_range(gl, gz)

            # keyフィルタを通過したルールだけを集める
            zone_rules = []
            for rule in rs:
                if "key" not in rule:
                    zone_rules.append(rule)
                    continue
                ks = key_set(rule["key"])
                hit = ks & set(range(klo, khi + 1))
                if not hit:
                    continue
                if len(hit) < (khi - klo + 1):
                    warn(f"instrument '{iname}' のゾーン key {klo}-{khi} は "
                         f"指定キー {sorted(hit)} 以外も含みます。ゾーン全体が変化します。")
                zone_rules.append(rule)
            if not zone_rules:
                continue

            for kind, gid in ENV_GENS.items():
                cur = effective_tc(gl, gz, gid)
                new = cur
                for rule in zone_rules:
                    new = apply_rule_to_tc(rule, kind, new)
                if new == cur:
                    continue
                # 自ゾーンに書き込む(既存があれば上書き、なければ sampleID の直前に挿入)
                for k, (g, v) in enumerate(gl):
                    if g == gid:
                        gl[k] = (gid, u16(new))
                        break
                else:
                    pos = next(k for k, (g, _) in enumerate(gl) if g == GEN_SAMPLE_ID)
                    gl.insert(pos, (gid, u16(new)))
                changes.append((iname, klo, khi, kind, tc_to_sec(cur), tc_to_sec(new)))

    return changes, zone_gens


def build_sf2(sf, zone_gens):
    """plan_edits() の zone_gens から新しいSF2バイト列を組み立てて返す"""
    ibag = sf.bags("ibag")
    new_igen = []
    new_ibag_ndx = []
    for b in range(len(ibag)):
        new_ibag_ndx.append(len(new_igen))
        new_igen.extend(zone_gens[b])
    if len(new_igen) > 0xFFFF:
        raise ValueError("igen が65535件を超えたため u16 インデックスに収まりません")

    igen_bytes = b"".join(struct.pack("<HH", g, v) for g, v in new_igen)
    ibag_old = sf._records("ibag", 4)
    ibag_bytes = b"".join(
        struct.pack("<HH", new_ibag_ndx[i], struct.unpack("<HH", ibag_old[i])[1])
        for i in range(len(ibag_old)))
    return _rewrite(sf, {"igen": igen_bytes, "ibag": ibag_bytes})


def summarize_changes(changes):
    """変更内容を人間が読める行のリストにまとめる"""
    shown = defaultdict(list)
    for iname, klo, khi, kind, old, new in changes:
        shown[(iname, kind, round(old, 3), round(new, 3))].append((klo, khi))
    lines = []
    for (iname, kind, old, new), keys in sorted(shown.items()):
        lo = min(k[0] for k in keys)
        hi = max(k[1] for k in keys)
        if len(keys) == 1 and lo == hi:
            kd = f"key {lo}"
            if lo in GM_DRUM_NAMES:
                kd += f" ({GM_DRUM_NAMES[lo]})"
        else:
            kd = f"key {lo}-{hi}, {len(keys)} zones"
        lines.append(f"  {iname:<22} {kind:<8} {old:6.3f}s -> {new:6.3f}s  [{kd}]")
    return lines


# ============================================================
# CLI コマンド
# ============================================================
def cmd_list(sf, sort_key):
    rows = preset_list(sf)
    if sort_key in ENV_GENS:
        idx = {"attack": 3, "decay": 4, "release": 5}[sort_key]
        rows.sort(key=lambda r: -r[idx])
    else:
        rows.sort(key=lambda r: (r[0], r[1]))

    print("値は音色内の全ゾーンの最大値(秒)。inst=参照インストゥルメント数")
    print(f"{'bank':>4} {'prog':>4}  {'preset name':<22} "
          f"{'atk(s)':>8} {'dec(s)':>8} {'rel(s)':>8}  inst")
    print("-" * 72)
    for bank, prog, name, a, d, r, ni in rows:
        print(f"{bank:>4} {prog:>4}  {name:<22} {a:>8.3f} {d:>8.3f} {r:>8.3f}  {ni}")
    print(f"\n{len(rows)} presets")


def cmd_drums(sf, bank, program, sort_key):
    """ドラムキット(や任意のプリセット)をキー1つずつ展開して表示する"""
    pi = find_preset(sf, bank, program)
    if pi is None:
        print(f"bank {bank} program {program} のプリセットが見つかりません。", file=sys.stderr)
        return 1
    pname = sf.presets()[pi][0]
    rows = zone_details(sf, pi)

    if sort_key in ENV_GENS:
        idx = {"attack": 3, "decay": 4, "release": 5}[sort_key]
        rows.sort(key=lambda r: -r[idx])
    else:
        rows.sort()

    print(f"{bank}:{program} {pname}  ({len(rows)} zones)")
    print(f"{'key':>7}  {'drum name':<20} {'atk(s)':>8} {'dec(s)':>8} {'rel(s)':>8}  instrument")
    print("-" * 78)
    for klo, khi, iname, a, d, r in rows:
        k = f"{klo}" if klo == khi else f"{klo}-{khi}"
        nm = GM_DRUM_NAMES.get(klo, "") if bank == 128 and klo == khi else ""
        print(f"{k:>7}  {nm:<20} {a:>8.3f} {d:>8.3f} {r:>8.3f}  {iname}")
    return 0


def cmd_edit(sf, dry_run, out_path):
    if not RULES:
        print("RULES が空です。tools/sf2_envelope.py 冒頭の RULES を編集してください。",
              file=sys.stderr)
        return 1

    changes, zone_gens = plan_edits(sf, RULES,
                                    warn=lambda m: print(f"[警告] {m}"))
    if not changes:
        print("変更対象の値はありませんでした(ルールにマッチしないか、既に条件を満たしています)。")
        return 0

    print(f"\n{len(changes)} 箇所を変更:")
    for line in summarize_changes(changes):
        print(line)

    if dry_run:
        print("\n--dry-run のため書き出しません。")
        return 0

    try:
        out = build_sf2(sf, zone_gens)
    except ValueError as e:
        print(f"エラー: {e}", file=sys.stderr)
        return 1
    with open(out_path, "wb") as f:
        f.write(out)
    print(f"\n書き出し: {out_path}  ({len(out):,} bytes, "
          f"元ファイル比 {len(out) - len(sf.data):+,})")
    return 0


def _rewrite(sf, replacements):
    """pdta内の指定チャンクを差し替えてRIFF全体を再構築する"""
    d = sf.data
    out = bytearray()
    riff_end = 8 + struct.unpack_from("<I", d, 4)[0]
    out += d[0:12]
    pos = 12
    while pos + 8 <= riff_end:
        cid = bytes(d[pos:pos + 4])
        size = struct.unpack_from("<I", d, pos + 4)[0]
        body = pos + 8
        if cid == b"LIST" and bytes(d[body:body + 4]) == b"pdta":
            inner = bytearray(b"pdta")
            p, pend = body + 4, body + size
            while p + 8 <= pend:
                sid = bytes(d[p:p + 4])
                ssize = struct.unpack_from("<I", d, p + 4)[0]
                key = sid.decode("ascii", "replace")
                payload = replacements.get(key, bytes(d[p + 8:p + 8 + ssize]))
                inner += sid + struct.pack("<I", len(payload)) + payload
                if len(payload) & 1:
                    inner += b"\0"
                p += 8 + ssize + (ssize & 1)
            out += b"LIST" + struct.pack("<I", len(inner)) + inner
            if len(inner) & 1:
                out += b"\0"
        else:
            total = 8 + size + (size & 1)
            out += d[pos:pos + total]
        pos += 8 + size + (size & 1)
    struct.pack_into("<I", out, 4, len(out) - 8)
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description="SF2 volume envelope editor")
    ap.add_argument("sf2", help="入力SF2ファイル")
    ap.add_argument("-o", "--out", help="出力SF2ファイル")
    ap.add_argument("--list", action="store_true", help="音色一覧とエンベロープ値を表示")
    ap.add_argument("--drums", metavar="BANK:PROG",
                    help="指定プリセットをキー単位で展開表示 (例: --drums 128:0)")
    ap.add_argument("--sort", default="bank",
                    choices=["bank", "attack", "decay", "release"],
                    help="--list の並び順")
    ap.add_argument("--dry-run", action="store_true", help="変更内容だけ表示")
    args = ap.parse_args()

    with open(args.sf2, "rb") as f:
        sf = Sf2File(f.read())

    if args.list:
        cmd_list(sf, args.sort)
        return 0

    if args.drums:
        try:
            bank, prog = (int(x) for x in args.drums.split(":"))
        except ValueError:
            ap.error("--drums は BANK:PROG 形式で指定してください (例: 128:0)")
        return cmd_drums(sf, bank, prog, args.sort)

    if not args.out and not args.dry_run:
        ap.error("-o/--out か --dry-run のどちらかが必要です")
    return cmd_edit(sf, args.dry_run, args.out)


if __name__ == "__main__":
    sys.exit(main())
