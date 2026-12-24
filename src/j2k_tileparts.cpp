#include "i18n.h"
#include "j2k_tileparts.h"

#include <algorithm>
#include <cstring>

namespace {

int CeilDiv(int64_t a, int64_t b) { return (int)((a + b - 1) / b); }

// Bit reader of JPEG 2000 packet headers: after an 0xFF byte only 7 bits of the next byte carry data.
struct BitReader {
    const uint8_t* p;
    const uint8_t* end;
    uint32_t buf = 0;
    int ct = 0;
    bool err = false;
    std::vector<uint8_t>* log = nullptr;   // when set, every header bit read is kept (to write the header again)
    void ByteIn() {
        buf = (buf << 8) & 0xFFFF;
        ct = buf == 0xFF00 ? 7 : 8;
        if (p >= end) { err = true; return; }
        buf |= *p++;
    }
    int Bit() {
        if (ct == 0) ByteIn();
        --ct;
        if (log) log->push_back((uint8_t)((buf >> ct) & 1));
        return (int)((buf >> ct) & 1);
    }
    uint32_t Bits(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) v = (v << 1) | (uint32_t)Bit();
        return v;
    }
    void Align() {
        if ((buf & 0xFF) == 0xFF) ByteIn();
        ct = 0;
    }
};

struct TagTree {
    struct Node { int parent = -1; int value = 999; int low = 0; };
    std::vector<Node> nodes;
    int w0 = 0;
    TagTree(int w, int h) {
        w0 = w;
        std::vector<int> nw, nh, off;
        int cw = w, ch = h, total = 0;
        for (;;) {
            nw.push_back(cw);
            nh.push_back(ch);
            off.push_back(total);
            total += cw * ch;
            if (cw == 1 && ch == 1) break;
            cw = (cw + 1) / 2;
            ch = (ch + 1) / 2;
        }
        nodes.resize((size_t)total);
        for (size_t l = 0; l + 1 < nw.size(); ++l)
            for (int y = 0; y < nh[l]; ++y)
                for (int x = 0; x < nw[l]; ++x)
                    nodes[(size_t)(off[l] + y * nw[l] + x)].parent = off[l + 1] + (y / 2) * nw[l + 1] + (x / 2);
    }
    // True when the value of `leaf` is below `threshold`.
    bool Decode(BitReader& b, int leaf, int threshold) {
        int stk[40], n = 0;
        for (int nd = leaf; nd >= 0 && n < 40; nd = nodes[(size_t)nd].parent) stk[n++] = nd;
        int low = 0;
        for (int i = n - 1; i >= 0; --i) {
            Node& nd = nodes[(size_t)stk[i]];
            if (low > nd.low) nd.low = low; else low = nd.low;
            while (low < threshold && low < nd.value) {
                if (b.Bit()) nd.value = low; else ++low;
                if (b.err) return false;
            }
            nd.low = low;
        }
        return nodes[(size_t)leaf].value < threshold;
    }
};

int NumPasses(BitReader& b) {
    if (!b.Bit()) return 1;
    if (!b.Bit()) return 2;
    uint32_t n = b.Bits(2);
    if (n != 3) return (int)(3 + n);
    n = b.Bits(5);
    if (n != 31) return (int)(6 + n);
    return (int)(37 + b.Bits(7));
}

// Writes packet header bits back with the bit stuffing of JPEG 2000 (only 7 bits in the byte after an 0xFF).
void WriteHeader(const std::vector<uint8_t>& bits, const std::vector<size_t>& drop, std::vector<uint8_t>& out) {
    int byte = 0, used = 0, room = 8;
    size_t d = 0;
    for (size_t i = 0; i < bits.size(); ++i) {
        if (d < drop.size() && drop[d] == i) { ++d; continue; }
        byte = (byte << 1) | bits[i];
        if (++used == room) {
            out.push_back((uint8_t)byte);
            room = byte == 0xFF ? 7 : 8;
            byte = used = 0;
        }
    }
    if (used) {
        byte <<= room - used;
        out.push_back((uint8_t)byte);
        if (byte == 0xFF) out.push_back(0);
    } else if (room == 7) out.push_back(0);   // the header ended on an 0xFF byte
}

int FloorLog2(int v) {
    int l = 0;
    while (v > 1) { v >>= 1; ++l; }
    return l;
}

} // namespace

bool SplitComponentTileParts(const std::vector<uint8_t>& in, std::vector<uint8_t>& out, size_t compBytes[3], std::string& why, int guardBits, bool* guardsKept, bool cinema4k) {
    const uint8_t* s = in.data();
    const size_t n = in.size();
    auto be16 = [&](size_t i) { return ((int)s[i] << 8) | s[i + 1]; };
    auto be32 = [&](size_t i) { return ((uint32_t)s[i] << 24) | ((uint32_t)s[i + 1] << 16) | ((uint32_t)s[i + 2] << 8) | s[i + 3]; };
    if (n < 40 || s[0] != 0xFF || s[1] != 0x4F) { why = tr("no es un codestream", "not a codestream"); return false; }

    // ---- main header ----
    int W = 0, H = 0, comps = 0, levels = 0, xcb = 0, ycb = 0, prog = 0, layers = 0;
    uint8_t scod = 0;
    std::vector<uint8_t> prec;
    size_t pos = 2, sot = 0;
    bool haveSiz = false, haveCod = false, hasTlm = false;
    size_t sqcd = 0;   // position of the guard bits in QCD
    while (pos + 4 <= n) {
        if (s[pos] != 0xFF) { why = tr("marcador defectuoso", "bad marker"); return false; }
        const uint8_t m = s[pos + 1];
        if (m == 0x90) { sot = pos; break; }
        const size_t len = (size_t)be16(pos + 2);
        const uint8_t* b = s + pos + 4;
        if (m == 0x51) {   // SIZ: Lsiz, Rsiz, Xsiz, Ysiz, XOsiz, YOsiz, XTsiz, YTsiz, XTOsiz, YTOsiz, Csiz, then 3 bytes per component
            W = (int)be32(pos + 6);
            H = (int)be32(pos + 10);
            const uint32_t xo = be32(pos + 14), yo = be32(pos + 18), xt = be32(pos + 22), yt = be32(pos + 26);
            const uint32_t xto = be32(pos + 30), yto = be32(pos + 34);
            comps = be16(pos + 38);
            if (xo || yo || xto || yto || (int)xt < W || (int)yt < H || comps != 3) { why = tr("SIZ no admitido (tiles, desplazamientos o componentes)", "unsupported SIZ (tiles, offsets or components)"); return false; }
            for (int c = 0; c < comps; ++c)
                if (s[pos + 41 + (size_t)c * 3] != 1 || s[pos + 42 + (size_t)c * 3] != 1) { why = tr("componentes submuestreados", "subsampled components"); return false; }
            haveSiz = true;
        } else if (m == 0x52) {   // COD
            scod = b[0];
            prog = b[1];
            layers = (b[2] << 8) | b[3];
            levels = b[5];
            xcb = (b[6] & 0xF) + 2;
            ycb = (b[7] & 0xF) + 2;
            if (b[8] != 0) { why = tr("estilo de code-block no simple", "code-block style not plain"); return false; }
            if (scod & 1) prec.assign(b + 10, b + 10 + levels + 1);
            haveCod = true;
        } else if (m == 0x5C) {   // QCD
            sqcd = pos + 4;
        } else if (m == 0x55) {
            hasTlm = true;
        } else if (m == 0x53 || m == 0x5D || m == 0x5F || m == 0x58 || m == 0x57) {   // COC, QCC, POC, PPM, PLM
            why = tr("no se admiten cabeceras por componente ni empaquetadas", "per-component or packed headers are not supported");
            return false;
        }
        pos += 2 + len;
    }
    if (!haveSiz || !haveCod || sot == 0) { why = tr("falta SIZ/COD/SOT", "missing SIZ/COD/SOT"); return false; }
    if (prog != 4) { why = tr("la progresión no es CPRL", "progression is not CPRL"); return false; }
    if (layers != 1) { why = tr("más de una capa", "more than one layer"); return false; }
    if (scod & 6) { why = tr("marcadores SOP/EPH", "SOP/EPH markers"); return false; }
    if (!(scod & 1)) { why = tr("precintos por defecto", "default precincts"); return false; }
    if (levels < 1 || levels > 10) { why = tr("niveles de descomposición no admitidos", "unsupported decomposition levels"); return false; }
    if (hasTlm) { why = tr("ya tiene un marcador TLM", "already has a TLM marker"); return false; }

    // ---- tile-part ----
    if (sot + 14 > n || be16(sot + 4) != 0 || be16(sot + 2) != 10) { why = tr("SOT defectuoso", "bad SOT"); return false; }
    const uint32_t psot = be32(sot + 6);
    const uint8_t tileIndexHi = s[sot + 4], tileIndexLo = s[sot + 5];
    (void)tileIndexHi; (void)tileIndexLo;
    if (s[sot + 10] != 0) { why = tr("el primer tile-part no es la parte 0", "first tile-part is not part 0"); return false; }
    size_t tpEnd = psot == 0 ? n - 2 : sot + psot;
    if (tpEnd + 2 != n || s[n - 2] != 0xFF || s[n - 1] != 0xD9) { why = tr("más de un tile-part", "more than one tile-part"); return false; }
    if (s[sot + 12] != 0xFF || s[sot + 13] != 0x93) { why = tr("la cabecera del tile-part tiene marcadores de más", "tile-part header has extra markers"); return false; }
    const size_t dataStart = sot + 14;

    // ---- walk the packets (CPRL: component, position, resolution) ----
    const int NL = levels;
    std::vector<int> ppx(NL + 1), ppy(NL + 1);
    for (int r = 0; r <= NL; ++r) { ppx[(size_t)r] = prec[(size_t)r] & 0xF; ppy[(size_t)r] = prec[(size_t)r] >> 4; }
    int xstep = 1 << 30, ystep = 1 << 30;
    for (int r = 0; r <= NL; ++r) {
        xstep = std::min(xstep, 1 << (ppx[(size_t)r] + NL - r));
        ystep = std::min(ystep, 1 << (ppy[(size_t)r] + NL - r));
    }
    size_t cur = dataStart;
    size_t compEnd[3] = {0, 0, 0};
    // Fewer guard bits without touching the wavelet data: Mb drops by one for every band, so every code-block must say it has
    // one zero bit-plane less. In the tag tree that is one '0' removed from the root of each precinct band.
    bool lower = guardBits > 0 && sqcd && (s[sqcd] >> 5) == guardBits + 1;
    std::vector<uint8_t> packed;   // the packets again, headers rewritten
    size_t outEnd[3] = {0, 0, 0};
    std::vector<std::pair<size_t, size_t>> top[3], low[3];   // 4K: packets (offset, length) in `s` of the 2K and 4K portions
    for (int c = 0; c < 3; ++c) {
        for (int y = 0; y < H; y += ystep) {
            for (int x = 0; x < W; x += xstep) {
                for (int r = 0; r <= NL; ++r) {
                    const int shift = NL - r;
                    if ((x & ((1 << (ppx[(size_t)r] + shift)) - 1)) || (y & ((1 << (ppy[(size_t)r] + shift)) - 1))) continue;
                    const int trx1 = CeilDiv(W, (int64_t)1 << shift), try1 = CeilDiv(H, (int64_t)1 << shift);
                    const int pw = CeilDiv(trx1, (int64_t)1 << ppx[(size_t)r]);
                    const int ph = CeilDiv(try1, (int64_t)1 << ppy[(size_t)r]);
                    const int px = CeilDiv(x, (int64_t)1 << shift) >> ppx[(size_t)r];
                    const int py = CeilDiv(y, (int64_t)1 << shift) >> ppy[(size_t)r];
                    if (px >= pw || py >= ph) continue;

                    // bands of this resolution
                    struct Band { int xob, yob; };
                    const Band bands[3] = {r == 0 ? Band{0, 0} : Band{1, 0}, Band{0, 1}, Band{1, 1}};
                    const int nBands = r == 0 ? 1 : 3;
                    const int nb = r == 0 ? NL : NL - r + 1;
                    const int psh = r > 0 ? 1 : 0;
                    const int64_t Pw = (int64_t)1 << (ppx[(size_t)r] - psh), Ph = (int64_t)1 << (ppy[(size_t)r] - psh);

                    const size_t packetStart = cur;
                    BitReader br{s + cur, s + tpEnd};
                    std::vector<uint8_t> bits;
                    std::vector<size_t> drop;
                    br.log = &bits;
                    struct Cb { int included = 0; };
                    const int present = br.Bit();
                    size_t body = 0;
                    if (present) {
                        for (int bi = 0; bi < nBands; ++bi) {
                            const int64_t half = nb >= 1 ? ((int64_t)1 << (nb - 1)) : 0;
                            const int tbx1 = (int)std::max<int64_t>(0, CeilDiv(W - (bands[bi].xob ? half : 0), (int64_t)1 << nb));
                            const int tby1 = (int)std::max<int64_t>(0, CeilDiv(H - (bands[bi].yob ? half : 0), (int64_t)1 << nb));
                            const int64_t x0 = std::max<int64_t>(0, px * Pw), x1 = std::min<int64_t>(tbx1, (px + 1) * Pw);
                            const int64_t y0 = std::max<int64_t>(0, py * Ph), y1 = std::min<int64_t>(tby1, (py + 1) * Ph);
                            if (x1 <= x0 || y1 <= y0) continue;
                            const int cbw = 1 << std::min(xcb, ppx[(size_t)r] - psh), cbh = 1 << std::min(ycb, ppy[(size_t)r] - psh);
                            const int ncbx = (int)(CeilDiv(x1, cbw) - x0 / cbw), ncby = (int)(CeilDiv(y1, cbh) - y0 / cbh);
                            TagTree incl(ncbx, ncby), zbp(ncbx, ncby);
                            bool rootSeen = false;
                            for (int cy = 0; cy < ncby; ++cy) {
                                for (int cx = 0; cx < ncbx; ++cx) {
                                    const int leaf = cy * ncbx + cx;
                                    if (!incl.Decode(br, leaf, 1)) continue;           // not included in the (only) layer
                                    const size_t firstZbp = bits.size();
                                    for (int i = 1; !zbp.Decode(br, leaf, i); ++i) if (br.err || i > 64) { why = tr("código de planos de bits a cero defectuoso", "bad zero-bit-plane code"); return false; }
                                    if (!rootSeen) {   // the first bit ever read of this tree belongs to its root
                                        rootSeen = true;
                                        if (lower && firstZbp < bits.size() && bits[firstZbp] == 0) drop.push_back(firstZbp);
                                        else lower = false;   // a block uses the guard bit: this frame keeps its two
                                    }
                                    int lblock = 3;   // per code-block
                                    const int passes = NumPasses(br);
                                    while (br.Bit()) { ++lblock; if (br.err || lblock > 32) { why = tr("Lblock defectuoso", "bad Lblock"); return false; } }
                                    body += br.Bits(lblock + FloorLog2(passes));
                                    if (br.err) { why = tr("la cabecera de paquete desborda los datos", "packet header overruns the data"); return false; }
                                }
                            }
                        }
                    }
                    br.Align();
                    if (br.err) { why = tr("la cabecera de paquete desborda los datos", "packet header overruns the data"); return false; }
                    const size_t bodyStart = (size_t)(br.p - s);
                    cur = bodyStart + body;
                    if (cur > tpEnd) { why = tr("el cuerpo del paquete desborda los datos", "packet body overruns the data"); return false; }
                    if (cinema4k) (r < NL ? low[c] : top[c]).push_back({packetStart, cur - packetStart});
                    if (guardBits > 0) {
                        WriteHeader(bits, drop, packed);
                        packed.insert(packed.end(), s + bodyStart, s + cur);
                    }
                }
            }
        }
        compEnd[c] = cur;
        outEnd[c] = packed.size();
    }
    if (cur != tpEnd) { why = tr("los paquetes no terminan al final del tile-part (quedan", "packets do not end at the tile-part end (") + std::to_string((long long)tpEnd - (long long)cur) + tr(" bytes)", " bytes left)"); return false; }

    // ---- rebuild: main header + TLM + 3 tile-parts + EOC ----
    const size_t cStart[3] = {dataStart, compEnd[0], compEnd[1]};
    out.clear();
    out.reserve(n + 64);
    out.insert(out.end(), s, s + sot);
    if (lower) out[sqcd] = (uint8_t)((out[sqcd] & 0x1F) | (guardBits << 5));
    if (guardsKept) *guardsKept = guardBits > 0 && !lower && sqcd && (s[sqcd] >> 5) > guardBits;
    if (cinema4k) {
        // POC: resolutions 0..NL-1 of all components, then resolution NL (RDD 52 10.2.1)
        const uint8_t poc[18] = {0xFF, 0x5F, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, (uint8_t)NL, 0x03, 0x04,
                                 (uint8_t)NL, 0x00, 0x00, 0x01, (uint8_t)(NL + 1), 0x03, 0x04};
        out.insert(out.end(), poc, poc + 18);
        uint32_t len6[6];
        for (int i = 0; i < 6; ++i) {
            size_t sum = 14;
            for (const auto& pk : (i < 3 ? low[i] : top[i - 3])) sum += pk.second;
            len6[i] = (uint32_t)sum;
        }
        auto put32 = [&](uint32_t v) { for (int k = 24; k >= 0; k -= 8) out.push_back((uint8_t)(v >> k)); };
        const uint8_t tlm6[6] = {0xFF, 0x55, 0x00, 0x1C, 0x00, 0x40};
        out.insert(out.end(), tlm6, tlm6 + 6);
        for (int i = 0; i < 6; ++i) put32(len6[i]);
        for (int i = 0; i < 6; ++i) {
            const uint8_t h[6] = {0xFF, 0x90, 0x00, 0x0A, 0x00, 0x00};
            out.insert(out.end(), h, h + 6);
            put32(len6[i]);
            out.push_back((uint8_t)i);
            out.push_back(6);
            out.push_back(0xFF);
            out.push_back(0x93);
            for (const auto& pk : (i < 3 ? low[i] : top[i - 3])) out.insert(out.end(), s + pk.first, s + pk.first + pk.second);
        }
        for (int c = 0; c < 3; ++c) compBytes[c] = (size_t)len6[c] + len6[c + 3];
        out.push_back(0xFF);
        out.push_back(0xD9);
        return true;
    }
    // packets of each component: the original ones, or the rewritten ones
    const uint8_t* data[3];
    size_t len[3];
    for (int c = 0; c < 3; ++c) {
        data[c] = lower ? packed.data() + (c ? outEnd[c - 1] : 0) : s + cStart[c];
        len[c] = lower ? outEnd[c] - (c ? outEnd[c - 1] : 0) : compEnd[c] - cStart[c];
    }
    uint32_t partLen[3];
    for (int c = 0; c < 3; ++c) partLen[c] = (uint32_t)(14 + len[c]);
    const uint8_t tlmHead[6] = {0xFF, 0x55, 0x00, 0x10, 0x00, 0x40};   // Ltlm = 16: Ztlm 0, Stlm 0x40 (no tile index, 32-bit lengths)
    out.insert(out.end(), tlmHead, tlmHead + 6);
    for (int c = 0; c < 3; ++c) {
        const uint8_t v[4] = {(uint8_t)(partLen[c] >> 24), (uint8_t)(partLen[c] >> 16), (uint8_t)(partLen[c] >> 8), (uint8_t)partLen[c]};
        out.insert(out.end(), v, v + 4);
    }
    for (int c = 0; c < 3; ++c) {
        const uint8_t sotHdr[14] = {0xFF, 0x90, 0x00, 0x0A, 0x00, 0x00, (uint8_t)(partLen[c] >> 24), (uint8_t)(partLen[c] >> 16),
                                    (uint8_t)(partLen[c] >> 8), (uint8_t)partLen[c], (uint8_t)c, 3, 0xFF, 0x93};
        out.insert(out.end(), sotHdr, sotHdr + 14);
        out.insert(out.end(), data[c], data[c] + len[c]);
        compBytes[c] = partLen[c];
    }
    out.push_back(0xFF);
    out.push_back(0xD9);
    return true;
}
