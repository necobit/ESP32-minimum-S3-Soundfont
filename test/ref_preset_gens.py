# test_preset_gens.cpp と同じ形式で、SF2 2.04 の規則どおりに計算したゾーン値を出力する（参照実装）
#  - 楽器: グローバルゾーンを個別ゾーンが上書き（絶対値）
#  - プリセット: グローバルゾーンを個別ゾーンが上書きし、その値を楽器の値に足す（相対値）
import struct, sys
d = open(sys.argv[1], 'rb').read(); pos = 12; ch = {}
while pos < len(d):
    cid = d[pos:pos+4]; sz = struct.unpack('<I', d[pos+4:pos+8])[0]
    if cid == b'LIST':
        q = pos+12; end = pos+8+sz
        while q < end:
            c = d[q:q+4]; s = struct.unpack('<I', d[q+4:q+8])[0]; ch[c] = (q+8, s); q += 8+s+(s&1)
    pos += 8+sz+(sz&1)
def recs(c, fmt):
    n = struct.calcsize(fmt); o, s = ch[c]
    return [struct.unpack(fmt, d[o+i*n:o+(i+1)*n]) for i in range(s//n)]
phdr = recs(b'phdr', '<20sHHHIII'); pbag = recs(b'pbag', '<HH'); pgen = recs(b'pgen', '<HH')
inst = recs(b'inst', '<20sH'); ibag = recs(b'ibag', '<HH'); igen = recs(b'igen', '<HH')
def sh(v): return v - 65536 if v >= 32768 else v
DEF = {51:0, 52:0, 56:100, 33:-12000, 34:-12000, 35:-12000, 36:-12000, 37:0, 38:-12000, 48:0, 17:0, 16:0, 15:0}
ORDER = [51, 52, 56, 33, 34, 35, 36, 37, 38, 48, 17, 16, 15]
ADD = set(ORDER)
def clamp(v): return max(-32768, min(32767, v))
def bag_gens(bags, gens, b):
    return [(gens[g][0], gens[g][1]) for g in range(bags[b][0], bags[b+1][0])]
for p in range(len(phdr)-1):
    bank, prog = phdr[p][2], phdr[p][1]
    pb = list(range(phdr[p][3], phdr[p+1][3]))
    pglob = {}
    if pb and not any(o == 41 for o, a in bag_gens(pbag, pgen, pb[0])):
        pglob = {o: a for o, a in bag_gens(pbag, pgen, pb[0])}; pb = pb[1:]
    for key in range(0, 128, 4):
        for vel in (30, 100, 127):
            for b in pb:
                g = bag_gens(pbag, pgen, b)
                pz = dict(pglob); pz.pop(43, None); pz.pop(44, None)
                pz.update({o: a for o, a in g})
                kr = dict(g).get(43, 0x7F00); vr = dict(g).get(44, 0x7F00)
                if 41 not in dict(g): continue
                if not (kr & 0xFF) <= key <= (kr >> 8) or not (vr & 0xFF) <= vel <= (vr >> 8): continue
                i = dict(g)[41]
                ib = list(range(inst[i][1], inst[i+1][1])); iglob = {}
                if ib and not any(o == 53 for o, a in bag_gens(ibag, igen, ib[0])):
                    iglob = {o: a for o, a in bag_gens(ibag, igen, ib[0])}; ib = ib[1:]
                for j in ib:
                    gi = bag_gens(ibag, igen, j)
                    iz = dict(iglob); iz.pop(43, None); iz.pop(44, None); iz.update({o: a for o, a in gi})
                    if 53 not in iz: continue
                    k2 = dict(gi).get(43, 0x7F00); v2 = dict(gi).get(44, 0x7F00)
                    if not (k2 & 0xFF) <= key <= (k2 >> 8) or not (v2 & 0xFF) <= vel <= (v2 >> 8): continue
                    val = {o: sh(iz[o]) if o in iz else DEF[o] for o in ORDER}
                    for o in ORDER:
                        if o in pz: val[o] = clamp(val[o] + sh(pz[o]))
                    v = [val[o] for o in ORDER]
                    print(f"{bank}:{prog} k{key} v{vel} s{iz[53]} tune{v[0]}/{v[1]}/{v[2]} env{v[3]}/{v[4]}/{v[5]}/{v[6]}/{v[7]}/{v[8]} att{v[9]} pan{v[10]} rv{v[11]} ch{v[12]}")
