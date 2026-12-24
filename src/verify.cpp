#include "i18n.h"
#include "verify.h"
#include "j2k_compat.h"

#include "crypto_dcp.h"
#include "dcp_tools.h"
#include "util.h"
#include "xml_tree.h"

#include "AS_DCP.h"
#include "Metadata.h"
#include "expat.h"

#include <atomic>
#include <cstdlib>
#include <cwctype>
#include <thread>
#include <chrono>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

namespace {

bool ReadFileText(const std::wstring& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::string Lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

bool FileExists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

uint64_t FileSize(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

bool ParseRate(const std::string& s, int& num, int& den) {
    num = den = 0;
    return std::sscanf(s.c_str(), "%d %d", &num, &den) == 2 && num > 0 && den > 0;
}

// "HH:MM:SS:FF" -> frames at `rate`.
bool ParseTimecode(const std::string& s, int rate, int64_t& frames) {
    int h, m, sec, f;
    if (std::sscanf(s.c_str(), "%d:%d:%d:%d", &h, &m, &sec, &f) != 4) return false;
    frames = ((int64_t)h * 3600 + m * 60 + sec) * rate + f;
    return true;
}

struct Ctx {
    VerifyResult res;
    VerifyLog log;
    VerifyControl* control = nullptr;
    int shown = 0;
    bool Stop() const {   // asked in every loop, so this is also where a pause waits
        if (control && control->pause && !control->cancel) {
            control->pauseFromMs = VerifyControl::NowMs();
            while (control->pause && !control->cancel) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            control->pausedMs += VerifyControl::NowMs() - control->pauseFromMs;
            control->pauseFromMs = 0;
        }
        return control && control->cancel;
    }
    void Done(uint64_t bytes) { if (control) { control->done += bytes; control->essenceDone += bytes; } }   // the essence reader
    std::map<std::string, Bytes> keys;   // key id (hex) -> content key, from the DCP's key sidecar when present
    std::string expectKeyId;             // KeyId the CPL gives for the asset being checked (empty = none)
    void Pass() { ++res.checks; }
    void Error(const std::string& m) { ++res.checks; ++res.errors; log("ERROR: " + m); }
    void Warn(const std::string& m) { ++res.warnings; log(tr("aviso: ", "warning: ") + m); }
    void Info(const std::string& m) { log(m); }
    bool Check(bool ok, const std::string& failMsg) {
        if (ok) Pass(); else Error(failMsg);
        return ok;
    }
};

struct PklAsset { std::string id, hash, type; uint64_t size = 0; };

// The SHA-1 of every file, worked out on a thread of its own while the essence is being checked. The files are taken in
// the order the compositions play them, so both mostly read the same data at the same time and the disk reads it once.
struct Hasher {
    struct Item { std::wstring file; std::string hash; uint64_t size = 0, wanted = 0; std::string expected; bool done = false; };
    std::vector<Item> items;
    VerifyControl* control = nullptr;
    std::atomic<bool> drop{false}, finished{false};
    std::thread thread;
    void Start() {
        thread = std::thread([this] {
            for (Item& it : items) {
                auto go = [this] {
                    while (control && control->pause && !control->cancel && !drop) std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    return !drop && !(control && control->cancel);
                };
                if (!go()) break;
                it.hash = Sha1Base64File(it.file, it.size, [this, &go](uint64_t n) { if (control) { control->done += n; control->hashDone += n; } return go(); });
                it.done = go();
            }
            finished = true;
        });
    }
    ~Hasher() { drop = true; if (thread.joinable()) thread.join(); }
};

const char* kKinds[] = {"feature", "short", "trailer", "test", "transitional", "rating", "teaser", "policy", "psa", "advertisement",
                        "clip", "promo", "stereocard", "episode", "highlights", "event"};

std::string Utf8Path(const std::wstring& w) { return WideToUtf8(w); }

// Decryption of one MXF asset, when it is encrypted and the key is known.
struct Crypt {
    std::unique_ptr<ASDCP::AESDecContext> dec;
    std::unique_ptr<ASDCP::HMACContext> mac;
    bool encrypted = false;
    bool usable = true;      // false: encrypted and no key, so the essence cannot be read
};

Crypt PrepareCrypt(Ctx& c, const ASDCP::WriterInfo& wi, const std::string& name) {
    Crypt k;
    const std::string keyUrn = UuidUrn(wi.CryptographicKeyID);
    if (!wi.EncryptedEssence) {
        c.Check(c.expectKeyId.empty(), name + tr(": la CPL da un KeyId pero el MXF no está cifrado", ": the CPL gives a KeyId but the MXF is not encrypted"));
        return k;
    }
    k.encrypted = true;
    c.Check(!c.expectKeyId.empty() && c.expectKeyId == keyUrn, name + tr(": el id de clave del MXF difiere del KeyId de la CPL", ": the MXF key id differs from the KeyId in the CPL"));
    uint8_t raw[16];
    std::memcpy(raw, wi.CryptographicKeyID, 16);
    auto it = c.keys.find(HexString(Bytes(raw, raw + 16)));
    if (it == c.keys.end()) {
        k.usable = false;
        c.Warn(name + tr(": cifrado (clave ", ": encrypted (key ") + keyUrn + tr("); falta su clave: NO se ha revisado lo que hay dentro (imagen, sonido o subtítulos), solo que el archivo está entero (tamaño y hash)", "); its key is missing: what is inside (picture, sound or subtitles) was NOT checked, only that the file is intact (size and hash)"));
        return k;
    }
    k.dec.reset(new ASDCP::AESDecContext);
    k.mac.reset(new ASDCP::HMACContext);
    if (ASDCP_FAILURE(k.dec->InitKey(it->second.data())) || (wi.UsesHMAC && ASDCP_FAILURE(k.mac->InitKey(it->second.data(), wi.LabelSetType)))) {
        c.Error(name + tr(": no se puede inicializar el descifrado", ": cannot initialise the decryption"));
        k.usable = false;
        return k;
    }
    if (!wi.UsesHMAC) k.mac.reset();
    return k;
}

// Bytes of each tile-part of a codestream, in order (empty when the structure cannot be walked).
std::vector<uint32_t> TilePartSizes(const uint8_t* d, size_t n) {
    std::vector<uint32_t> out;
    size_t p = 2;
    while (p + 4 <= n && d[p] == 0xFF && d[p + 1] != 0x90) p += 2 + (((size_t)d[p + 2] << 8) | d[p + 3]);
    while (p + 12 <= n && d[p] == 0xFF && d[p + 1] == 0x90) {
        const uint32_t len = ((uint32_t)d[p + 6] << 24) | ((uint32_t)d[p + 7] << 16) | ((uint32_t)d[p + 8] << 8) | d[p + 9];
        if (len < 12 || p + len > n) return {};
        out.push_back(len);
        p += len;
    }
    return out;
}

// Code points of `used` that a TrueType / OpenType font has no glyph for (cmap formats 4 and 12).
std::vector<uint32_t> MissingGlyphs(const uint8_t* f, size_t n, const std::set<uint32_t>& used) {
    auto u16 = [&](size_t p) -> uint32_t { return p + 2 <= n ? ((uint32_t)f[p] << 8) | f[p + 1] : 0; };
    auto u32 = [&](size_t p) -> uint32_t { return (u16(p) << 16) | u16(p + 2); };
    size_t cmap = 0;
    for (uint32_t i = 0; i < u16(4); ++i)
        if (12 + i * 16 + 16 <= n && std::memcmp(f + 12 + i * 16, "cmap", 4) == 0) cmap = u32(12 + i * 16 + 8);
    if (!cmap) return {};
    size_t t4 = 0, t12 = 0;
    for (uint32_t i = 0; i < u16(cmap + 2); ++i) {
        const uint32_t platform = u16(cmap + 4 + i * 8);
        const size_t sub = cmap + u32(cmap + 4 + i * 8 + 4);
        if (platform != 0 && platform != 3) continue;
        if (u16(sub) == 4) t4 = sub;
        if (u16(sub) == 12) t12 = sub;
    }
    if (!t4 && !t12) return {};
    auto has = [&](uint32_t c) {
        if (t12) {
            for (uint32_t i = 0, g = u32(t12 + 12); i < g && t12 + 16 + (size_t)i * 12 + 12 <= n; ++i) {
                const size_t p = t12 + 16 + (size_t)i * 12;
                if (c >= u32(p) && c <= u32(p + 4)) return true;
            }
            return false;
        }
        if (c > 0xFFFF) return false;
        const uint32_t segs = u16(t4 + 6) / 2;
        const size_t ends = t4 + 14, starts = ends + segs * 2 + 2, deltas = starts + segs * 2, ranges = deltas + segs * 2;
        for (uint32_t i = 0; i < segs; ++i) {
            if (c > u16(ends + i * 2)) continue;
            const uint32_t start = u16(starts + i * 2), range = u16(ranges + i * 2);
            if (c < start) return false;
            if (!range) return ((c + u16(deltas + i * 2)) & 0xFFFF) != 0;
            return u16(ranges + i * 2 + range + (c - start) * 2) != 0;
        }
        return false;
    };
    std::vector<uint32_t> miss;
    for (uint32_t c : used)
        if (!has(c)) miss.push_back(c);
    return miss;
}

// The characters of a text element and of the elements inside it (Font, Ruby...).
void CollectChars(const XNode& x, std::set<uint32_t>& out) {
    const std::string& s = x.text;
    for (size_t i = 0; i < s.size();) {
        const unsigned char ch = (unsigned char)s[i];
        const int len = ch < 0x80 ? 1 : ch < 0xE0 ? 2 : ch < 0xF0 ? 3 : 4;
        uint32_t c = len == 1 ? ch : ch & (0x7F >> len);
        for (int k = 1; k < len && i + k < s.size(); ++k) c = (c << 6) | (s[i + k] & 0x3F);
        if (c > 0x20) out.insert(c);
        i += len;
    }
    for (const XNode& k : x.kids) CollectChars(k, out);
}

// Subtitle elements in document order.
void CollectSubtitles(const XNode& x, std::vector<const XNode*>& out) {
    if (x.name == "Subtitle") out.push_back(&x);
    for (const XNode& k : x.kids) CollectSubtitles(k, out);
}

// JPEG 2000 picture MXF: descriptor against the Cinema profile, then every codestream.
void CheckPicture(Ctx& c, const std::wstring& path, const std::string& name, int rateNum, int64_t duration, bool stereo = false) {
    ASDCP::JP2K::MXFReader rd;
    ASDCP::JP2K::MXFSReader srd;
    ASDCP::JP2K::PictureDescriptor pd;
    ASDCP::WriterInfo wi;
    ASDCP::EssenceType_t et = ASDCP::ESS_UNKNOWN;
    if (!stereo && ASDCP_SUCCESS(ASDCP::EssenceType(Utf8Path(path), et)) && et == ASDCP::ESS_MPEG2_VES) {   // the old Interop picture
        ASDCP::MPEG2::MXFReader mr;
        ASDCP::MPEG2::VideoDescriptor vd{};
        if (!c.Check(!ASDCP_FAILURE(mr.OpenRead(Utf8Path(path))) && !ASDCP_FAILURE(mr.FillVideoDescriptor(vd)), name + tr(": no se puede abrir el MXF de imagen", ": cannot open picture MXF"))) return;
        c.Check((int)vd.EditRate.Numerator == rateNum && vd.EditRate.Denominator == 1, name + tr(": la cadencia de edición del MXF difiere de la CPL", ": MXF edit rate differs from the CPL"));
        c.Check((int64_t)vd.ContainerDuration >= duration, name + tr(": el MXF contiene menos fotogramas que la duración en la CPL", ": MXF holds fewer frames than the CPL duration"));
        c.Check(vd.StoredWidth == 1920 || vd.StoredWidth == 1280, name + tr(": MPEG-2 Interop debe ser 1920x1080 o 1280x720", ": Interop MPEG-2 must be 1920x1080 or 1280x720"));
        c.Warn(name + tr(": imagen MPEG-2 (anterior a DCI): muchas salas solo admiten JPEG 2000", ": MPEG-2 picture (pre-DCI): many cinemas only take JPEG 2000"));
        return;
    }
    if (stereo) {
        if (!c.Check(!ASDCP_FAILURE(srd.OpenRead(Utf8Path(path))), name + tr(": no se puede abrir el MXF de imagen estereoscópica", ": cannot open stereoscopic picture MXF"))) return;
        if (!c.Check(!ASDCP_FAILURE(srd.FillPictureDescriptor(pd)), name + tr(": no se puede leer el descriptor de imagen", ": cannot read picture descriptor"))) return;
        srd.FillWriterInfo(wi);
    } else {
        if (!c.Check(!ASDCP_FAILURE(rd.OpenRead(Utf8Path(path))), name + tr(": no se puede abrir el MXF de imagen", ": cannot open picture MXF"))) return;
        if (!c.Check(!ASDCP_FAILURE(rd.FillPictureDescriptor(pd)), name + tr(": no se puede leer el descriptor de imagen", ": cannot read picture descriptor"))) return;
        rd.FillWriterInfo(wi);
    }
    Crypt crypt = PrepareCrypt(c, wi, name);
    c.Check((int)pd.EditRate.Numerator == rateNum && pd.EditRate.Denominator == 1,
            name + tr(": la cadencia de edición del MXF difiere de la CPL", ": MXF edit rate differs from the CPL"));
    c.Check((int64_t)pd.ContainerDuration >= duration, name + tr(": el MXF contiene menos fotogramas que la duración en la CPL", ": MXF holds fewer frames than the CPL duration"));
    const bool is4k = pd.StoredWidth > 2048;
    c.Check(pd.StoredWidth <= 4096 && pd.StoredHeight <= 2160, name + tr(": imagen mayor que 4096x2160", ": picture larger than 4096x2160"));
    c.Check(pd.Rsize == (is4k ? 4 : 3), name + tr(": el codestream no es del perfil ", ": codestream is not the ") + std::string(is4k ? "4K" : "2K") +
                                            tr(" Cinema (Rsiz ", " Cinema profile (Rsiz ") + std::to_string(pd.Rsize) + ")");
    c.Check(pd.Csize == 3, name + tr(": el codestream no tiene 3 componentes", ": codestream does not have 3 components"));
    for (int i = 0; i < 3 && i < (int)pd.Csize; ++i)
        c.Check((pd.ImageComponents[i].Ssize & 0x7F) + 1 == 12 && pd.ImageComponents[i].XRsize == 1 && pd.ImageComponents[i].YRsize == 1,
                name + tr(": componente ", ": component ") + std::to_string(i) + tr(" no es de 12 bits sin submuestreo", " is not 12-bit without subsampling"));
    c.Check(pd.Xsize == pd.StoredWidth && pd.Ysize == pd.StoredHeight && pd.XOsize == 0 && pd.YOsize == 0,
            name + tr(": el tamaño de imagen del codestream difiere del almacenado", ": image size in the codestream differs from the stored size"));
    c.Check(pd.XTsize >= pd.Xsize && pd.YTsize >= pd.Ysize, name + tr(": más de un tile", ": more than one tile"));
    const int prog = pd.CodingStyleDefault.SGcod.ProgressionOrder;   // 2 = RPCL, 4 = CPRL
    if (prog != 4 && prog != 2) c.Warn(name + tr(": el orden de progresión no es CPRL ni RPCL", ": progression order is neither CPRL nor RPCL"));
    else c.Pass();
    c.Check(pd.CodingStyleDefault.SPcod.DecompositionLevels <= (is4k ? 6 : 5),
            name + tr(": demasiados niveles de descomposición para ", ": too many decomposition levels for ") + std::string(is4k ? "4K" : "2K"));
    const int layers = (pd.CodingStyleDefault.SGcod.NumberOfLayers[0] << 8) | pd.CodingStyleDefault.SGcod.NumberOfLayers[1];
    c.Check(layers == 1, name + tr(": más de una capa de calidad", ": more than one quality layer"));

    if (!crypt.usable) return;
    const uint32_t maxBytes = (uint32_t)(250000000.0 / 8.0 / (double)rateNum / (stereo ? 2 : 1));   // 250 Mbit/s for both eyes
    int shape = 0;
    const char* shapeWhy = nullptr;
    ASDCP::JP2K::FrameBuffer fb0(4u << 20);
    ASDCP::JP2K::SFrameBuffer sfb(4u << 20);
    int bad = 0, legacy = 0, heavy = 0;
    const uint32_t maxComponent = (uint32_t)(200000000.0 / 8.0 / (double)rateNum / (stereo ? 2 : 1));   // DCI: per colour component (2K part)
    uint64_t totalBytes = 0;
    uint32_t maxSeen = 0;
    for (int64_t i = 0; i < duration * (stereo ? 2 : 1); ++i) {
        // stereoscopic: frame i/2, eye i%2 (left first)
        ASDCP::Result_t r = ASDCP::RESULT_OK;
        ASDCP::JP2K::FrameBuffer* pfb = &fb0;
        if (stereo) {
            if ((i & 1) == 0) r = srd.ReadFrame((uint32_t)(i / 2), sfb, crypt.dec.get(), crypt.mac.get());
            pfb = (i & 1) ? &sfb.Right : &sfb.Left;
        } else {
            r = rd.ReadFrame((uint32_t)i, fb0, crypt.dec.get(), crypt.mac.get());
        }
        ASDCP::JP2K::FrameBuffer& fb = *pfb;
        if (c.Stop()) return;
        c.Done(fb.Size());
        if (c.control && (!stereo || (i & 1))) ++c.control->frames;
        if (ASDCP_FAILURE(r)) { if (bad++ < 3) c.Error(name + tr(": no se puede leer el fotograma ", ": cannot read frame ") + std::to_string(i)); continue; }
        const uint8_t* d = fb.RoData();
        const uint32_t n = fb.Size();
        totalBytes += n;
        maxSeen = std::max(maxSeen, n);
        if (n < 4 || d[0] != 0xFF || d[1] != 0x4F || d[n - 2] != 0xFF || d[n - 1] != 0xD9) {
            if (bad++ < 3) c.Error(name + tr(": fotograma ", ": frame ") + std::to_string(i) + tr(" no es un codestream JPEG 2000 (SOC/EOC)", " is not a JPEG 2000 codestream (SOC/EOC)"));
            continue;
        }
        if (n > maxBytes) { if (bad++ < 3) c.Error(name + tr(": fotograma ", ": frame ") + std::to_string(i) + tr(" supera el límite de 250 Mbit/s (", " exceeds the 250 Mbit/s limit (") + std::to_string(n) + " bytes)"); continue; }
        if (HitsLegacyFFFF(d, n)) ++legacy;
        {
            const std::vector<uint32_t> parts = TilePartSizes(d, n);   // CPRL: the first three are X, Y and Z
            if (parts.size() == (is4k ? 6u : 3u) && std::max({parts[0], parts[1], parts[2]}) > maxComponent) ++heavy;
        }
        if (const char* why = CinemaShapeProblem(d, n, is4k, (size_t)(maxBytes * 0.8))) { ++shape; shapeWhy = why; }
        ASDCP::JP2K::PictureDescriptor fd{};
        if (ASDCP_FAILURE(ASDCP::JP2K::ParseMetadataIntoDesc(fb, fd)) || fd.Rsize != pd.Rsize || fd.Xsize != pd.Xsize || fd.Ysize != pd.Ysize) {
            if (bad++ < 3) c.Error(name + tr(": fotograma ", ": frame ") + std::to_string(i) + tr(" tiene parámetros distintos del descriptor MXF", " has different parameters than the MXF descriptor"));
        }
    }
    if (bad == 0) c.Pass();
    if (shape > 0) c.Warn(name + ": " + std::to_string(shape) + tr(" fotograma(s) no tienen la estructura de codestream D-Cinema (SMPTE RDD 52): ", " frame(s) do not have the D-Cinema codestream layout (SMPTE RDD 52): ") + shapeWhy);
    else c.Pass();
    if (heavy > 0) c.Warn(name + ": " + std::to_string(heavy) + tr(" fotograma(s) tienen un componente de color por encima de 200 Mbit/s (DCI)", " frame(s) have a colour component above 200 Mbit/s (DCI)"));
    else c.Pass();
    if (legacy > 0) c.Warn(name + ": " + std::to_string(legacy) + tr(" fotograma(s) tienen FF FF, donde bloques multimedia antiguos pueden fallar (ISDCF Note 1)", " frame(s) have FF FF where older media blocks may fail (ISDCF Note 1)"));
    else c.Pass();
    if (duration > 0) {
        char b[160];
        snprintf(b, sizeof(b), tr("%s: %lld fotogramas, media %.1f Mbit/s, pico %.1f Mbit/s", "%s: %lld frames, mean %.1f Mbit/s, peak %.1f Mbit/s"), name.c_str(), (long long)duration,
                      (double)totalBytes * 8.0 / (double)duration * rateNum / 1e6, (double)maxSeen * 8.0 * rateNum / 1e6);
        c.Info(b);
    }
}

void CheckSound(Ctx& c, const std::wstring& path, const std::string& name, int rateNum, int64_t duration) {
    ASDCP::PCM::MXFReader rd;
    if (!c.Check(!ASDCP_FAILURE(rd.OpenRead(Utf8Path(path))), name + tr(": no se puede abrir el MXF de sonido", ": cannot open sound MXF"))) return;
    ASDCP::PCM::AudioDescriptor ad;
    {
        static const ASDCP::Dictionary* dict = &ASDCP::DefaultSMPTEDict();
        ASDCP::WriterInfo info;
        ASDCP::MXF::WaveAudioDescriptor* wave = nullptr;
        if (!ASDCP_FAILURE(rd.FillWriterInfo(info)) && info.LabelSetType == ASDCP::LS_MXF_SMPTE &&
            !ASDCP_FAILURE(rd.OP1aHeader().GetMDObjectByType(dict->ul(ASDCP::MDD_WaveAudioDescriptor), reinterpret_cast<ASDCP::MXF::InterchangeObject**>(&wave))) &&
            wave && !(wave->ChannelAssignment.const_get() == ASDCP::UL(dict->ul(ASDCP::MDD_DCAudioChannelCfg_4_WTF))))
            c.Warn(name + tr(": la asignación de canales no es Channel Configuration 4 (SMPTE RDD 52)", ": the channel assignment is not Channel Configuration 4 (SMPTE RDD 52)"));
    }
    if (!c.Check(!ASDCP_FAILURE(rd.FillAudioDescriptor(ad)), name + tr(": no se puede leer el descriptor de sonido", ": cannot read sound descriptor"))) return;
    ASDCP::WriterInfo wi;
    rd.FillWriterInfo(wi);
    Crypt crypt = PrepareCrypt(c, wi, name);
    c.Check(ad.AudioSamplingRate.Numerator == 48000 || ad.AudioSamplingRate.Numerator == 96000, name + tr(": la frecuencia de muestreo no es 48 ni 96 kHz", ": sample rate is not 48 or 96 kHz"));
    c.Check(ad.QuantizationBits == 24, name + tr(": el sonido no es de 24 bits", ": sound is not 24-bit"));
    c.Check(ad.ChannelCount >= 1 && ad.ChannelCount <= 16, name + tr(": número de canales no admitido", ": unsupported channel count"));
    if (ad.ChannelCount != 6 && ad.ChannelCount != 8 && ad.ChannelCount != 16) c.Warn(name + tr(": el número de canales no es 6, 8 ni 16", ": channel count is not 6, 8 or 16"));
    c.Check((int)ad.EditRate.Numerator == rateNum, name + tr(": la cadencia de edición del MXF difiere de la CPL", ": MXF edit rate differs from the CPL"));
    c.Check((int64_t)ad.ContainerDuration >= duration, name + tr(": el sonido es más corto que la duración en la CPL", ": sound is shorter than the CPL duration"));
    if (!crypt.usable) return;
    ASDCP::PCM::FrameBuffer fb(ASDCP::PCM::CalcFrameBufferSize(ad));
    int bad = 0;
    int32_t peak = 0;
    for (int64_t i = 0; i < duration && !c.Stop(); ++i) {
        c.Done(fb.Size());
        if (ASDCP_FAILURE(rd.ReadFrame((uint32_t)i, fb, crypt.dec.get(), crypt.mac.get()))) { if (bad++ < 3) c.Error(name + tr(": no se puede leer el fotograma de sonido ", ": cannot read sound frame ") + std::to_string(i)); continue; }
        const uint8_t* d = fb.RoData();
        if (ad.QuantizationBits == 24)
            for (uint32_t k = 0; k + 3 <= fb.Size(); k += 3)
                if (ad.ChannelCount < 15 || (k / 3) % ad.ChannelCount != 14)   // channel 15 carries the sign language video, not sound (ISDCF Doc 13)
                    peak = std::max(peak, std::abs((int32_t)((uint32_t)(d[k] | (d[k + 1] << 8) | (d[k + 2] << 16)) << 8) >> 8));
    }
    if (c.Stop()) return;   // cancelled part way: what was not read says nothing about the sound
    if (bad == 0) c.Pass();
    // a valid package that would play mute or distorted
    if (bad == 0 && duration > 0 && ad.QuantizationBits == 24) {
        if (peak < 84) c.Warn(name + tr(": todo el sonido está en silencio (menos de -100 dBFS)", ": the whole sound track is silent (under -100 dBFS)"));
        else if (peak >= 8388600) c.Warn(name + tr(": el sonido llega a 0 dBFS; probablemente recortado", ": the sound reaches 0 dBFS; probably clipped"));
    }
}

void CheckSmpteSubtitles(Ctx& c, const std::wstring& path, const std::string& name, const std::string& assetId, int rate, int64_t duration,
                         bool captions, bool firstReel) {
    ASDCP::TimedText::MXFReader rd;
    if (!c.Check(!ASDCP_FAILURE(rd.OpenRead(Utf8Path(path))), name + tr(": no se puede abrir el MXF de subtítulos", ": cannot open subtitle MXF"))) return;
    ASDCP::TimedText::TimedTextDescriptor td;
    rd.FillTimedTextDescriptor(td);
    ASDCP::WriterInfo wi;
    rd.FillWriterInfo(wi);
    Crypt crypt = PrepareCrypt(c, wi, name);
    if (!crypt.usable) return;
    std::string xml, err;
    if (!c.Check(!ASDCP_FAILURE(rd.ReadTimedTextResource(xml, crypt.dec.get(), crypt.mac.get())), name + tr(": no se puede leer el recurso de subtítulos", ": cannot read the subtitle resource"))) return;
    XNode root;
    if (!c.Check(ParseXml(xml, root, err), name + tr(": el XML de subtítulos no está bien formado: ", ": subtitle XML is not well-formed: ") + err)) return;
    // ST 428-7 has had three namespaces (2007, 2010, 2014); DCP-o-matic writes the last one
    bool st428 = false;
    for (const char* year : {"2007", "2010", "2014"}) st428 |= root.ns == std::string("http://www.smpte-ra.org/schemas/428-7/") + year + "/DCST";
    c.Check(root.name == "SubtitleReel" && st428,
            name + tr(": el elemento raíz no es un SubtitleReel SMPTE 428-7", ": root element is not an SMPTE 428-7 SubtitleReel"));
    c.Check(Lower(root.Text("Id")) == Lower(UuidUrn(td.AssetID)), name + tr(": el Id de SubtitleReel difiere del id de recurso del MXF", ": the SubtitleReel Id differs from the resource id in the MXF"));
    c.Check(Lower(root.Text("Id")) != assetId, name + tr(": el Id de SubtitleReel es igual al id del asset MXF", ": the SubtitleReel Id equals the MXF asset id"));
    int n = 0, d = 0;
    c.Check(ParseRate(root.Text("EditRate"), n, d) && n == rate, name + tr(": el EditRate de los subtítulos difiere de la CPL", ": subtitle EditRate differs from the CPL"));
    const XNode* load = root.Find("LoadFont");
    if (!load) c.Warn(name + tr(": no hay fuente incrustada; los reproductores usarán la suya", ": no font is embedded; players will substitute their own"));
    else {
        bool found = false;
        const std::string want = Lower(load->text);
        for (const auto& r : td.ResourceList) if (UuidUrn(r.ResourceID) == want) found = true;
        c.Check(found, name + tr(": LoadFont apunta a una fuente que no está en el MXF", ": LoadFont refers to a font that is not in the MXF"));
    }
    {
        std::vector<const XNode*> subs;
        CollectSubtitles(root, subs);
        std::set<uint32_t> used;
        int unordered = 0, spots = 0;
        int64_t last = -1;
        long lastSpot = 0;
        for (const XNode* s : subs) {
            int64_t a = 0;
            auto tin = s->attrs.find("TimeIn");
            if (tin != s->attrs.end() && ParseTimecode(tin->second, rate, a)) { if (a < last) ++unordered; last = a; }
            auto sn = s->attrs.find("SpotNumber");
            if (sn != s->attrs.end()) {
                const long v = std::strtol(sn->second.c_str(), nullptr, 10);
                if (v <= lastSpot) ++spots;
                lastSpot = v;
            }
            for (const XNode& t : s->kids)
                if (t.name == "Text") CollectChars(t, used);
        }
        if (unordered) c.Warn(name + ": " + std::to_string(unordered) + tr(" subtítulo(s) no están en orden de entrada", " subtitle(s) are not in the order of their time in"));
        if (spots) c.Warn(name + ": " + std::to_string(spots) + tr(" número(s) de spot repetidos o desordenados", " repeated or out-of-order spot number(s)"));
        for (const auto& r : td.ResourceList) {
            if (r.Type != ASDCP::TimedText::MT_OPENTYPE || used.empty()) continue;
            ASDCP::TimedText::FrameBuffer font(32u << 20);
            if (ASDCP_FAILURE(rd.ReadAncillaryResource(r.ResourceID, font, crypt.dec.get(), crypt.mac.get()))) continue;
            const std::vector<uint32_t> miss = MissingGlyphs(font.RoData(), font.Size(), used);
            if (miss.empty()) continue;
            std::string list;
            for (size_t i = 0; i < miss.size() && i < 8; ++i) {
                char b[16];
                snprintf(b, sizeof(b), " U+%04X", miss[i]);
                list += b;
            }
            c.Warn(name + tr(": la fuente incrustada no tiene ", ": the embedded font lacks ") + std::to_string(miss.size()) + tr(" carácter(es) del texto:", " character(s) of the text:") + list);
        }
    }
    if (captions && xml.size() > 256 * 1024) c.Warn(name + tr(": XML de texto temporizado de más de 256 kB; algunos sistemas de captions no pueden leerlo (ISDCF Doc 9)", ": timed text XML over 256 kB; some caption systems cannot read it (ISDCF Doc 9)"));
    int cues = 0, bad = 0, underFrames = 0, tooShort = 0, longLines = 0, manyLines = 0, outside = 0;
    int64_t earliest = -1;
    std::vector<std::pair<int64_t, int64_t>> times;
    int wide = 0, tall = 0;
    if (!root.Find("Language")) c.Warn(name + tr(": falta el elemento <Language> (SMPTE RDD 52)", ": no <Language> element (SMPTE RDD 52)"));
    if (!root.Find("StartTime")) c.Warn(name + tr(": falta el elemento <StartTime> (SMPTE RDD 52)", ": no <StartTime> element (SMPTE RDD 52)"));
    std::vector<const XNode*> todo{&root};
    while (!todo.empty()) {
        const XNode* x = todo.back();
        todo.pop_back();
        if (x->name == "Subtitle") {
            ++cues;
            int64_t a = 0, b = 0;
            auto tin = x->attrs.find("TimeIn"), tout = x->attrs.find("TimeOut");
            if (tin == x->attrs.end() || tout == x->attrs.end() || !ParseTimecode(tin->second, rate, a) ||
                !ParseTimecode(tout->second, rate, b) || b <= a || b > duration) {
                if (bad++ < 3) c.Error(name + tr(": subtítulo ", ": subtitle ") + std::to_string(cues) + tr(" tiene tiempos no válidos o fuera de rango", " has invalid or out-of-range times"));
            } else {
                if (earliest < 0 || a < earliest) earliest = a;
                if (b - a < 15) ++underFrames;
                times.push_back({a, b});
                if (captions && (b - a) * 2 < rate) ++tooShort;
            }
            if (!captions) {
                int lines = 0;
                for (const XNode& t : x->kids) {
                    if (t.name != "Text") continue;
                    ++lines;
                    int chars = 0;
                    for (char ch : t.text) if (((unsigned char)ch & 0xC0) != 0x80) ++chars;
                    if (chars > 79) ++wide;
                }
                if (lines > 3) ++tall;
            }
            if (captions) {
                int lines = 0;
                for (const XNode& t : x->kids) {
                    if (t.name != "Text") continue;
                    ++lines;
                    int chars = 0;
                    bool beyond = false;
                    for (size_t i = 0; i < t.text.size(); ++i) {
                        const unsigned char ch = (unsigned char)t.text[i];
                        if ((ch & 0xC0) != 0x80) ++chars;
                        // UTF-8 lead byte of a code point above U+00FF; the music note (U+266A) is allowed
                        if (ch >= 0xC4 && t.text.compare(i, 3, "\xE2\x99\xAA") != 0) beyond = true;
                    }
                    if (chars > 32) ++longLines;
                    if (beyond) ++outside;
                }
                if (lines > 3) ++manyLines;
            }
        }
        for (const XNode& k : x->kids) todo.push_back(&k);
    }
    if (bad == 0) c.Pass();
    std::sort(times.begin(), times.end());
    int close = 0, overlap = 0;
    for (size_t i = 1; i < times.size(); ++i) {
        if (captions && times[i].first < times[i - 1].second) ++overlap;
        const int64_t gap = times[i].first - times[i - 1].second;
        if (gap >= 0 && gap < 2) ++close;
    }
    if (close) c.Warn(name + ": " + std::to_string(close) + tr(" línea(s) empiezan menos de 2 fotogramas después de la anterior (SMPTE RDD 52)", " cue(s) start less than 2 frames after the previous one (SMPTE RDD 52)"));
    if (wide) c.Warn(name + ": " + std::to_string(wide) + tr(" línea(s) de subtítulo de más de 79 caracteres (SMPTE RDD 52)", " subtitle line(s) over 79 characters (SMPTE RDD 52)"));
    if (tall) c.Warn(name + ": " + std::to_string(tall) + tr(" subtítulo(s) con más de tres líneas (SMPTE RDD 52)", " subtitle(s) with more than three lines (SMPTE RDD 52)"));
    if (underFrames) c.Warn(name + ": " + std::to_string(underFrames) + tr(" línea(s) duran menos de 15 fotogramas (SMPTE Bv2.1)", " cue(s) last less than 15 frames (SMPTE Bv2.1)"));
    if (tooShort) c.Warn(name + ": " + std::to_string(tooShort) + tr(" caption(s) permanecen menos de 0,5 s (ISDCF Doc 9)", " caption(s) stay less than 0.5 s (ISDCF Doc 9)"));
    if (overlap) c.Warn(name + ": " + std::to_string(overlap) + tr(" caption(s) empiezan antes de que termine el anterior; los dispositivos muestran uno cada vez (ISDCF Doc 9)", " caption(s) start before the previous one ends; caption devices show one at a time (ISDCF Doc 9)"));
    if (longLines) c.Warn(name + ": " + std::to_string(longLines) + tr(" línea(s) de caption de más de 32 caracteres (ISDCF Doc 9 aconseja 30)", " caption line(s) over 32 characters (ISDCF Doc 9 advises 30)"));
    if (manyLines) c.Warn(name + ": " + std::to_string(manyLines) + tr(" caption(s) con más de tres líneas (ISDCF Doc 9)", " caption(s) with more than three lines (ISDCF Doc 9)"));
    if (outside) c.Warn(name + ": " + std::to_string(outside) + tr(" línea(s) de caption usan caracteres fuera de ISO 8859-1; puede que los dispositivos no los muestren (ISDCF Doc 9)", " caption line(s) use characters outside ISO 8859-1; caption devices may not show them (ISDCF Doc 9)"));
    if (firstReel && earliest >= 0 && earliest < 4 * (int64_t)rate) c.Warn(name + tr(": la primera línea empieza antes de 4 s desde el inicio de la composición y puede perderse", ": the first cue starts less than 4 s into the composition and may be missed"));
    if (cues == 0) c.Warn(name + tr(": documento sin ningún elemento Subtitle; una bobina sin texto lleva uno vacío (SMPTE RP 428-22)", ": no Subtitle element; a reel with nothing to show carries an empty one (SMPTE RP 428-22)"));
}

// The picture frames the compositions of a folder play, to count the check against.
long long PictureFrames(const std::wstring& folder) {
    long long sum = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        std::error_code fe;
        std::wstring ext = entry.path().extension().wstring();
        for (wchar_t& ch : ext) ch = (wchar_t)towlower(ch);
        std::string xml;
        if (ext != L".xml" || entry.file_size(fe) > (32u << 20) || !ReadFileText(entry.path().wstring(), xml) || xml.find("CompositionPlaylist") == std::string::npos) continue;
        for (const char* tag : {"MainPicture>", "MainStereoscopicPicture"}) {
            for (size_t at = xml.find(tag); at != std::string::npos; at = xml.find(tag, at + 1)) {
                const size_t end = xml.find(tag, at + 1);   // the closing tag
                if (end == std::string::npos) break;
                const std::string body = xml.substr(at, end - at);
                size_t d = body.find("<Duration>");
                size_t skip = 10;
                if (d == std::string::npos) { d = body.find("<IntrinsicDuration>"); skip = 19; }
                if (d != std::string::npos) sum += std::atoll(body.c_str() + d + skip);
                at = end;
            }
        }
    }
    return sum;
}

VerifyResult VerifyFolder(const std::wstring& folder, const VerifyLog& log, VerifyControl* control);

} // namespace

VerifyResult VerifyDcp(const std::wstring& folder, const VerifyLog& log, VerifyControl* control) {
    if (control) {
        control->frames = 0;
        control->hashDone = 0;
        control->essenceDone = 0;
        control->essenceOver = false;
        control->framesTotal = PictureFrames(folder);
        control->pausedMs = 0;
        control->pauseFromMs = 0;
        control->endMs = 0;
        control->startMs = VerifyControl::NowMs();
    }
    VerifyResult r = VerifyFolder(folder, log, control);
    if (control) {
        control->endMs = VerifyControl::NowMs();
        r.seconds = control->Elapsed();
        r.frames = control->frames;
    }
    return r;
}

namespace {

VerifyResult VerifyFolder(const std::wstring& folder, const VerifyLog& log, VerifyControl* control) {
    Ctx c;
    c.log = log;
    c.control = control;
    const std::wstring dir = folder + L"\\";
    if (control) {   // every file is read twice: for its digest and for its essence
        uint64_t bytes = 0;
        std::error_code ec;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(folder, std::filesystem::directory_options::skip_permission_denied, ec)) {
            std::error_code fe;
            if (entry.is_regular_file(fe)) bytes += entry.file_size(fe);
        }
        control->done = 0;
        control->total = bytes * 2;
    }
    {
        Bytes cplId;
        std::string title, e;
        std::vector<ContentKey> keys;
        if (ReadKeyFile(KeyFilePathFor(folder), cplId, title, keys, e))
            for (const ContentKey& k : keys) c.keys[HexString(k.keyId)] = k.key;
    }

    if (control && !control->keyPath.empty()) {
        Bytes cplId;
        std::string title, e;
        std::vector<ContentKey> keys;
        if (ReadContentKeys(control->keyPath, cplId, title, keys, e))
            for (const ContentKey& k : keys) c.keys[HexString(k.keyId)] = k.key;
        else c.Warn(tr("no se pudo usar el archivo de claves indicado: ", "the key file given could not be used: ") + e);
    }

    // ---- ASSETMAP / VOLINDEX ----
    std::wstring amPath = dir + L"ASSETMAP.xml";
    if (!FileExists(amPath)) amPath = dir + L"ASSETMAP";
    if (!c.Check(FileExists(amPath), tr("ASSETMAP no encontrado", "ASSETMAP not found"))) { c.Info(tr("Verificación: 1 error", "Verification: 1 error")); c.res.checks = std::max(c.res.checks, 1); return c.res; }
    const bool interop = FileExists(dir + L"ASSETMAP") && !FileExists(dir + L"ASSETMAP.xml");
    const std::wstring viPath = dir + (interop ? L"VOLINDEX" : L"VOLINDEX.xml");
    const bool hasVolindex = c.Check(FileExists(viPath), tr("VOLINDEX no encontrado", "VOLINDEX not found"));
    std::string text, err;
    XNode am;
    if (hasVolindex) {
        XNode vi;
        std::string viText, viErr;
        ReadFileText(viPath, viText);
        c.Check(ParseXml(viText, vi, viErr) && vi.name == "VolumeIndex", tr("VOLINDEX no es un VolumeIndex bien formado", "VOLINDEX is not a well-formed VolumeIndex"));
    }
    ReadFileText(amPath, text);
    if (!c.Check(ParseXml(text, am, err), tr("ASSETMAP no es XML bien formado: ", "ASSETMAP is not well-formed XML: ") + err)) return c.res;
    const bool amInterop = am.ns.find("digicine") != std::string::npos;
    c.Check(amInterop == interop, tr("el espacio de nombres de ASSETMAP no corresponde a su nombre de archivo (Interop/SMPTE)", "ASSETMAP namespace does not match its file name (Interop/SMPTE)"));
    c.Info(std::string(tr("Estándar: ", "Standard: ")) + (amInterop ? "Interop" : "SMPTE"));

    std::map<std::string, std::wstring> paths;   // asset id -> file name
    std::string pklId;
    uint64_t amLenBad = 0;
    if (const XNode* list = am.Find("AssetList")) {
        for (const XNode& a : list->kids) {
            if (a.name != "Asset") continue;
            const std::string id = Lower(a.Text("Id"));
            const XNode* chunks = a.Find("ChunkList");
            const XNode* ch = chunks ? chunks->Find("Chunk") : nullptr;
            if (!ch) { c.Error(tr("asset del ASSETMAP sin chunk: ", "ASSETMAP asset without a chunk: ") + id); continue; }
            const std::wstring file = Utf8ToWide(ch->Text("Path"));
            paths[id] = file;
            if (file.size() > 100) c.Warn(tr("nombre de archivo de más de 100 caracteres; algunos servidores no lo aceptan: ", "file name over 100 characters; some servers reject it: ") + ch->Text("Path"));
            if (a.Find("PackingList")) pklId = id;
            const bool exists = FileExists(dir + file);
            c.Check(exists, tr("falta un archivo del ASSETMAP: ", "ASSETMAP file is missing: ") + ch->Text("Path"));
            if (exists) {
                const std::string len = ch->Text("Length");
                if (!len.empty() && std::strtoull(len.c_str(), nullptr, 10) != FileSize(dir + file)) { ++amLenBad; c.Error(tr("la longitud del ASSETMAP difiere del tamaño del archivo: ", "ASSETMAP length differs from the file size: ") + ch->Text("Path")); }
                else c.Pass();
            }
        }
    }
    if (!c.Check(!pklId.empty() && paths.count(pklId) != 0, tr("ASSETMAP no enumera ninguna PKL", "ASSETMAP does not list a PKL"))) return c.res;

    // Files in the folder that the ASSETMAP does not list.
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
        std::set<std::wstring> listed;
        for (auto& kv : paths) listed.insert(kv.second);
        listed.insert(L"ASSETMAP"); listed.insert(L"ASSETMAP.xml"); listed.insert(L"VOLINDEX"); listed.insert(L"VOLINDEX.xml");
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (!listed.count(fd.cFileName)) c.Warn(tr("archivo no listado en el ASSETMAP: ", "file not listed in the ASSETMAP: ") + WideToUtf8(fd.cFileName));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }

    // ---- PKL ----
    XNode pkl;
    ReadFileText(dir + paths[pklId], text);
    if (!c.Check(ParseXml(text, pkl, err), tr("la PKL no es XML bien formado: ", "PKL is not well-formed XML: ") + err)) return c.res;
    c.Check((pkl.ns.find("digicine") != std::string::npos) == amInterop, tr("el espacio de nombres de la PKL difiere del estándar del ASSETMAP", "PKL namespace differs from the ASSETMAP standard"));
    std::map<std::string, PklAsset> assets;
    if (const XNode* list = pkl.Find("AssetList")) {
        for (const XNode& a : list->kids) {
            if (a.name != "Asset") continue;
            PklAsset pa;
            pa.id = Lower(a.Text("Id"));
            pa.hash = a.Text("Hash");
            pa.type = a.Text("Type");
            pa.size = std::strtoull(a.Text("Size").c_str(), nullptr, 10);
            if (!c.Check(assets.count(pa.id) == 0, tr("id de asset duplicado en la PKL: ", "duplicate asset id in the PKL: ") + pa.id)) continue;
            assets[pa.id] = pa;
        }
    }
    c.Check(!assets.empty(), tr("la PKL no enumera ningún asset", "the PKL lists no assets"));
    if (pkl.Find("Signature")) {
        std::string d;
        const SigStatus st = VerifySignedDocument(text, d);
        if (st == SigStatus::Ok) { c.Pass(); c.Info("PKL: " + d); }
        else if (st == SigStatus::CannotCheck) c.Warn(tr("firma de la PKL no comprobada (", "PKL signature not checked (") + d + ")");
        else c.Error(tr("la comprobación de la firma de la PKL falló: ", "PKL signature check failed: ") + d);
    }
    (void)amLenBad;
    Hasher hasher;
    hasher.control = control;
    {
        std::string playlists;   // the text of the compositions, lower case: where each asset id appears first is when it plays
        for (auto& kv : assets) {
            auto it = paths.find(kv.first);
            std::string xml;
            if (it != paths.end() && kv.second.type.compare(0, 8, "text/xml") == 0 && ReadFileText(dir + it->second, xml)) playlists += Lower(xml);
        }
        std::vector<std::pair<size_t, Hasher::Item>> order;
        for (auto& kv : assets) {
            const PklAsset& pa = kv.second;
            auto it = paths.find(pa.id);
            if (!c.Check(it != paths.end(), tr("un asset de la PKL no está en el ASSETMAP: ", "PKL asset is not in the ASSETMAP: ") + pa.id)) continue;
            Hasher::Item item;
            item.file = dir + it->second;
            item.wanted = pa.size;
            item.expected = pa.hash;
            order.push_back({playlists.find(pa.id), item});
        }
        std::stable_sort(order.begin(), order.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        for (auto& o : order) hasher.items.push_back(o.second);
    }
    hasher.Start();

    // A version file (VF) points at tracks that stay in the original package, normally a folder beside it.
    // Those are only looked for: their essence and hashes are checked when the original itself is verified.
    std::map<std::string, std::wstring> external;   // asset id -> folder of the neighbouring package that holds it
    std::set<std::wstring> externalUsed;
    bool externalRead = false;
    int externalCount = 0;
    auto findExternal = [&](const std::string& id) -> const std::wstring* {
        if (!externalRead) {
            externalRead = true;
            std::error_code ec;
            std::filesystem::path self = std::filesystem::path(folder);
            if (!self.has_filename()) self = self.parent_path();
            for (const auto& entry : std::filesystem::directory_iterator(self.parent_path(), std::filesystem::directory_options::skip_permission_denied, ec)) {
                std::error_code fe;
                if (!entry.is_directory(fe) || std::filesystem::equivalent(entry.path(), self, fe)) continue;
                const std::wstring other = entry.path().wstring() + L"\\";
                std::wstring map = other + L"ASSETMAP.xml";
                if (!FileExists(map)) map = other + L"ASSETMAP";
                if (!FileExists(map)) continue;
                std::string t, e;
                XNode doc;
                ReadFileText(map, t);
                if (!ParseXml(t, doc, e)) continue;
                if (const XNode* list = doc.Find("AssetList"))
                    for (const XNode& a : list->kids) {
                        const XNode* chunks = a.Find("ChunkList");
                        const XNode* ch = chunks ? chunks->Find("Chunk") : nullptr;
                        if (ch && FileExists(other + Utf8ToWide(ch->Text("Path")))) external.emplace(Lower(a.Text("Id")), entry.path().filename().wstring());
                    }
            }
        }
        const auto it = external.find(id);
        return it == external.end() ? nullptr : &it->second;
    };

    // ---- CPLs ----
    int cplCount = 0;
    for (auto& kv : assets) {
        if (kv.second.type.find("asdcpKind=CPL") == std::string::npos) {
            // SMPTE packing lists may type the CPL as plain "text/xml": the root element says what it is.
            if (kv.second.type.compare(0, 8, "text/xml") != 0 || !paths.count(kv.first)) continue;
            XNode doc;
            ReadFileText(dir + paths[kv.first], text);
            if (!ParseXml(text, doc, err) || doc.name != "CompositionPlaylist") continue;
        }
        ++cplCount;
        const std::wstring cplFile = paths[kv.first];
        const std::string cname = WideToUtf8(cplFile);
        XNode cpl;
        ReadFileText(dir + cplFile, text);
        if (!c.Check(ParseXml(text, cpl, err), cname + tr(": XML mal formado: ", ": not well-formed XML: ") + err)) continue;
        c.Check(cpl.name == "CompositionPlaylist", cname + tr(": la raíz no es CompositionPlaylist", ": root is not a CompositionPlaylist"));
        c.Check((cpl.ns.find("digicine") != std::string::npos) == amInterop, cname + tr(": el espacio de nombres de la CPL difiere del estándar del ASSETMAP", ": CPL namespace differs from the ASSETMAP standard"));
        c.Check(Lower(cpl.Text("Id")) == kv.first, cname + tr(": el Id de la CPL difiere de la PKL", ": CPL Id differs from the PKL"));
        c.Check(!cpl.Text("ContentTitleText").empty(), cname + tr(": ContentTitleText está vacío", ": ContentTitleText is empty"));
        if (!amInterop && cpl.Text("AnnotationText") != cpl.Text("ContentTitleText"))
            c.Warn(cname + tr(": falta AnnotationText o difiere de ContentTitleText (SMPTE RDD 52)", ": AnnotationText is missing or differs from ContentTitleText (SMPTE RDD 52)"));
        const std::string titleText = cpl.Text("ContentTitleText");
        const auto fields = 1 + std::count(titleText.begin(), titleText.end(), '_');
        if (fields != 12) c.Info(cname + tr(": el título no sigue la convención de nombres ISDCF (campos: ", ": the title does not follow the ISDCF naming convention (fields: ") + std::to_string(fields) + "/12)");
        const std::string kind = cpl.Text("ContentKind");
        c.Check(std::find_if(std::begin(kKinds), std::end(kKinds), [&](const char* k) { return kind == k; }) != std::end(kKinds),
                cname + ": ContentKind '" + kind + tr("' no está permitido", "' is not allowed"));
        const std::string cplText = text;
        const bool cplSigned = cpl.Find("Signature") != nullptr;
        const XNode* reels = cpl.Find("ReelList");
        if (!c.Check(reels && !reels->kids.empty(), cname + tr(": la CPL no tiene bobinas", ": the CPL has no reels"))) continue;
        {
            const std::string issued = cpl.Text("IssueDate");
            static const char* shape = "dddd-dd-ddTdd:dd:dd";
            bool dated = issued.size() >= 19;
            for (int i = 0; dated && i < 19; ++i) dated = shape[i] == 'd' ? (issued[(size_t)i] >= '0' && issued[(size_t)i] <= '9') : issued[(size_t)i] == shape[i];
            c.Check(dated, cname + tr(": IssueDate no es una fecha válida: «", ": IssueDate is not a valid date: \"") + issued + tr("»", "\""));
            std::set<std::string> ids{cpl.Text("Id")};
            bool unique = true;
            for (const XNode& reel : reels->kids) unique &= ids.insert(reel.Text("Id")).second;
            c.Check(unique, cname + tr(": hay identificadores repetidos (CPL y bobinas)", ": repeated identifiers (CPL and reels)"));
        }
        int fixedRate = 0, reelNo = 0;
        bool anyEncrypted = false, anyClear = false;
        int64_t totalFrames = 0;
        for (const XNode& reel : reels->kids) {
            ++reelNo;
            const std::string rn = cname + tr(" bobina ", " reel ") + std::to_string(reelNo);
            const XNode* al = reel.Find("AssetList");
            if (!c.Check(al != nullptr, rn + tr(": no hay AssetList", ": no AssetList"))) continue;
            const XNode* pic = al->Find("MainPicture");
            if (!pic) pic = al->Find("MainStereoscopicPicture");
            if (!c.Check(pic != nullptr, rn + tr(": no hay MainPicture", ": no MainPicture"))) continue;
            int n = 0, d = 0;
            const bool rateOk = ParseRate(pic->Text("EditRate"), n, d);
            c.Check(rateOk && d == 1, rn + tr(": la cadencia de edición de la imagen no es un número entero", ": picture edit rate is not an integer rate"));
            if (!rateOk) continue;
            if (fixedRate == 0) {
                fixedRate = n;
                if (n != 24 && n != 25 && n != 30 && n != 48 && n != 50 && n != 60)
                    c.Warn(rn + ": " + std::to_string(n) + tr(" fps está fuera de Bv2.1 (24, 25, 30, 48, 50, 60); muchas salas no lo reproducen", " fps is outside Bv2.1 (24, 25, 30, 48, 50, 60); many cinemas cannot play it"));
            }
            c.Check(n == fixedRate, rn + tr(": bobinas con distintas cadencias", ": reels with different frame rates"));
            const int64_t dur = std::strtoll(pic->Text("Duration").c_str(), nullptr, 10);
            const int64_t entry = std::strtoll(pic->Text("EntryPoint").c_str(), nullptr, 10);
            const int64_t intrinsic = std::strtoll(pic->Text("IntrinsicDuration").c_str(), nullptr, 10);
            c.Check(dur > 0 && entry >= 0 && entry + dur <= intrinsic, rn + tr(": EntryPoint/Duration de la imagen superan la duración intrínseca", ": picture EntryPoint/Duration exceed the intrinsic duration"));
            totalFrames += dur;
            c.Check(dur >= n, rn + tr(": la bobina dura menos de 1 segundo (SMPTE ST 429-7)", ": the reel is shorter than 1 second (SMPTE ST 429-7)"));
            for (const char* kindName : {"MainPicture", "MainStereoscopicPicture", "MainSound", "MainSubtitle", "ClosedCaption", "MainClosedCaption"}) {
                for (const XNode& one : al->kids) {   // every one of them: a reel can carry several caption tracks
                if (one.name != kindName) continue;
                const XNode* a = &one;
                const std::string id = Lower(a->Text("Id"));
                const bool inPkl = assets.count(id) != 0 && paths.count(id) != 0;
                if (!inPkl && !assets.count(id) && !paths.count(id))
                    if (const std::wstring* where = findExternal(id)) {
                        c.Pass();
                        ++externalCount;
                        externalUsed.insert(*where);
                        if (!a->Text("KeyId").empty()) anyEncrypted = true;
                        else anyClear = true;
                        if (std::strcmp(kindName, "MainSound") == 0) c.Check(std::strtoll(a->Text("Duration").c_str(), nullptr, 10) == dur, rn + tr(": la duración del sonido difiere de la de la imagen", ": sound duration differs from the picture duration"));
                        continue;
                    }
                if (!c.Check(inPkl, rn + ": " + kindName + " " + id + tr(" no está en la PKL/ASSETMAP", " is not in the PKL/ASSETMAP"))) continue;
                const std::wstring file = paths[id];
                const std::string fname = WideToUtf8(file);
                c.expectKeyId = Lower(a->Text("KeyId"));
                if (!c.expectKeyId.empty()) anyEncrypted = true;
                else anyClear = true;
                const int64_t adur = std::strtoll(a->Text("Duration").c_str(), nullptr, 10);
                if (std::strcmp(kindName, "MainPicture") == 0 || std::strcmp(kindName, "MainStereoscopicPicture") == 0) {
                    c.Check(assets[id].type == "application/mxf", rn + tr(": la imagen no es un asset MXF", ": picture is not an MXF asset"));
                    CheckPicture(c, dir + file, fname, n, adur, std::strcmp(kindName, "MainStereoscopicPicture") == 0);
                } else if (std::strcmp(kindName, "MainSound") == 0) {
                    c.Check(adur == dur, rn + tr(": la duración del sonido difiere de la de la imagen", ": sound duration differs from the picture duration"));
                    CheckSound(c, dir + file, fname, n, adur);
                } else {
                    c.Check(adur <= dur, rn + tr(": los subtítulos son más largos que la imagen", ": subtitle is longer than the picture"));
                    if (!amInterop && adur < dur) c.Warn(rn + tr(": el texto temporizado es más corto que la imagen (SMPTE RDD 52)", ": the timed text is shorter than the picture (SMPTE RDD 52)"));
                    if (amInterop) {
                        XNode sx;
                        ReadFileText(dir + file, text);
                        if (c.Check(ParseXml(text, sx, err), fname + tr(": el XML de subtítulos no está bien formado: ", ": subtitle XML is not well-formed: ") + err))
                            c.Check(sx.name == "DCSubtitle", fname + tr(": la raíz no es DCSubtitle", ": root is not a DCSubtitle"));
                    } else {
                        CheckSmpteSubtitles(c, dir + file, fname, id, n, adur, std::strcmp(kindName, "MainSubtitle") != 0, reelNo == 1);
                    }
                }
                }
            }
        }
        c.expectKeyId.clear();
        if (!amInterop && kind == "feature")
            for (const char* mark : {"FFEC", "FFMC"})
                if (cplText.find(std::string(">") + mark + "<") == std::string::npos) c.Warn(cname + tr(": un largometraje sin el marcador ", ": a feature without the ") + mark + tr(" (SMPTE Bv2.1)", " marker (SMPTE Bv2.1)"));
        if (anyEncrypted && anyClear) c.Warn(cname + tr(": unas pistas van cifradas y otras no (SMPTE Bv2.1)", ": some tracks are encrypted and others are not (SMPTE Bv2.1)"));
        if (anyEncrypted) c.Check(cplSigned && cpl.Find("Signer") != nullptr, cname + tr(": una composición cifrada debe estar firmada (Signer y Signature)", ": an encrypted composition must be signed (Signer and Signature)"));
        if (cplSigned) {
            // Servers check the signing certificates against the CPL IssueDate (ISDCF, expired CPL signer certificates).
            const std::string issued = cpl.Text("IssueDate").substr(0, 19);
            for (size_t p = 0; issued.size() == 19 && (p = cplText.find("X509Certificate>", p)) != std::string::npos;) {
                p += 16;
                const size_t end = cplText.find('<', p);
                if (end == std::string::npos) break;
                std::string b64 = cplText.substr(p, end - p);
                p = cplText.find('>', end);
                b64.erase(std::remove_if(b64.begin(), b64.end(), [](char ch) { return isspace((unsigned char)ch) != 0; }), b64.end());
                CertInfo ci;
                std::string e;
                if (ParseCertificate(FromBase64(b64), ci, e) && !ci.validFrom.empty() && (issued < ci.validFrom || issued > ci.validTo))
                    c.Warn(cname + tr(": el certificado de firma no era válido en la fecha de emisión: ", ": a signing certificate was not valid on the issue date: ") + ci.subjectCommonName);
                if (p == std::string::npos) break;
            }
            std::string d;
            const SigStatus st = VerifySignedDocument(cplText, d);
            if (st == SigStatus::Ok) { c.Pass(); c.Info(cname + ": " + d); }
            else if (st == SigStatus::CannotCheck) c.Warn(cname + tr(": firma no comprobada (", ": signature not checked (") + d + ")");
            else c.Error(cname + tr(": la comprobación de la firma falló: ", ": signature check failed: ") + d);
        }
        if (fixedRate > 0) {
            char b[160];
            const int64_t s = totalFrames / fixedRate;
            snprintf(b, sizeof(b), tr("%s: %d bobina(s), %lld fotogramas a %d fps (%02lld:%02lld:%02lld)", "%s: %d reel(s), %lld frames at %d fps (%02lld:%02lld:%02lld)"), cname.c_str(), reelNo,
                          (long long)totalFrames, fixedRate, (long long)(s / 3600), (long long)((s / 60) % 60), (long long)(s % 60));
            c.Info(b);
        }
    }
    // ---- the digests, once their thread is through ----
    if (control) control->essenceOver = true;
    while (!hasher.finished && !c.Stop()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (hasher.thread.joinable()) hasher.thread.join();
    for (const Hasher::Item& item : hasher.items) {
        if (!item.done) continue;   // cancelled before it was read
        const std::string nm = WideToUtf8(item.file.substr(dir.size()));
        c.Check(item.size == item.wanted, tr("el tamaño de la PKL difiere del archivo: ", "PKL size differs from the file: ") + nm);
        if (item.hash != item.expected) c.Error(tr("el SHA-1 de la PKL no coincide con el archivo: ", "PKL SHA-1 does not match the file: ") + nm); else c.Pass();
    }
    c.Check(cplCount > 0, tr("la PKL no enumera ninguna CPL", "the PKL lists no CPL"));
    if (externalCount) {
        std::string names;
        for (const std::wstring& n : externalUsed) names += (names.empty() ? "" : ", ") + WideToUtf8(n);
        c.Info(tr("Archivo de versión: ", "Version file: ") + std::to_string(externalCount) + tr(" pista(s) están en el paquete original (", " track(s) are in the original package (") + names + tr("); compruébelo también a él.", "); verify that one too."));
    }

    if (c.Stop()) {
        c.res.cancelled = true;
        c.Info(tr("Verificación cancelada: no se llegó a comprobar todo.", "Verification cancelled: not everything was checked."));
        return c.res;
    }
    char b[160];
    snprintf(b, sizeof(b), tr("Verificación: %d comprobaciones, %d error(es), %d aviso(s) - %s", "Verification: %d checks, %d error(s), %d warning(s) - %s"), c.res.checks, c.res.errors, c.res.warnings,
                  c.res.Ok() ? tr("SUPERADA", "PASSED") : tr("FALLIDA", "FAILED"));
    c.Info(b);
    return c.res;
}

std::string Html(const std::string& s) {
    std::string o;
    for (char c : s) { if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else o += c; }
    return o;
}

// Size of every picture frame (ciphertext size when encrypted), then a graph of the bit rate with the 250 Mbit/s limit.
std::string BitrateSection(const std::wstring& path, int64_t entry, int64_t frames, int fps, int reel, const VerifyControl* control) {
    ASDCP::JP2K::MXFReader mono;
    ASDCP::JP2K::MXFSReader stereo;
    const bool is3d = ASDCP_FAILURE(mono.OpenRead(WideToUtf8(path)));
    if (is3d && ASDCP_FAILURE(stereo.OpenRead(WideToUtf8(path)))) return std::string(tr("<p>Bobina ", "<p>Reel ")) + std::to_string(reel) + tr(": no se puede leer la imagen.</p>\n", ": the picture cannot be read.</p>\n");
    ASDCP::JP2K::FrameBuffer fb(8u << 20);
    std::vector<double> mbps;
    for (int64_t i = entry; i < entry + frames && !(control && control->cancel); ++i) {
        double bytes = 0;
        for (int eye = 0; eye < (is3d ? 2 : 1); ++eye) {
            const Kumu::Result_t r = is3d ? stereo.ReadFrame((uint32_t)i, eye ? ASDCP::JP2K::SP_RIGHT : ASDCP::JP2K::SP_LEFT, fb, nullptr, nullptr)
                                          : mono.ReadFrame((uint32_t)i, fb, nullptr, nullptr);
            if (ASDCP_FAILURE(r)) return std::string(tr("<p>Bobina ", "<p>Reel ")) + std::to_string(reel) + tr(": fotograma ", ": frame ") + std::to_string(i) + tr(" no se puede leer.</p>\n", " cannot be read.</p>\n");
            bytes += fb.Size();
        }
        mbps.push_back(bytes * 8.0 * fps / 1e6);
    }
    if (mbps.empty()) return std::string();
    double peak = 0, sum = 0;
    for (double v : mbps) { peak = std::max(peak, v); sum += v; }
    const int W = 900, H = 220, n = (int)std::min<size_t>(mbps.size(), (size_t)W);
    const double top = std::max(275.0, peak * 1.05);
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(1);
    o << tr("<h2>Bobina ", "<h2>Reel ") << reel << tr(" tasa de bits de imagen</h2>\n<p>media ", " picture bit rate</h2>\n<p>average ") << sum / mbps.size() << tr(" Mbit/s, pico ", " Mbit/s, peak ") << peak << " Mbit/s, " << mbps.size() << tr(" fotogramas</p>\n", " frames</p>\n")
      << "<svg viewBox=\"0 0 " << W << ' ' << H << "\" width=\"100%\"><rect width=\"" << W << "\" height=\"" << H << "\" fill=\"#14141a\"/><polyline fill=\"none\" stroke=\"#4cc2ff\" points=\"";
    for (int x = 0; x < n; ++x) {   // the largest frame of each column, so peaks are never lost
        const size_t a = mbps.size() * (size_t)x / n, b = std::max(a + 1, mbps.size() * (size_t)(x + 1) / n);
        double v = 0;
        for (size_t i = a; i < b; ++i) v = std::max(v, mbps[i]);
        o << (double)x * W / std::max(1, n - 1) << ',' << H - v / top * H << ' ';
    }
    const double y = H - 250.0 / top * H;
    o << "\"/><line x1=\"0\" x2=\"" << W << "\" y1=\"" << y << "\" y2=\"" << y << "\" stroke=\"#e5484d\" stroke-dasharray=\"6 4\"/><text x=\"6\" y=\"" << y - 4 << "\" fill=\"#e5484d\" font-size=\"12\">250 Mbit/s</text></svg>\n";
    return o.str();
}
} // namespace

bool WriteVerifyReport(const std::wstring& folder, const std::wstring& htmlPath, std::string& err) {
    std::vector<std::string> lines;
    const VerifyResult r = VerifyDcp(folder, [&](const std::string& l) { lines.push_back(l); });
    return SaveVerifyReport(folder, htmlPath, lines, r, err);
}

bool SaveVerifyReport(const std::wstring& folder, const std::wstring& htmlPath, const std::vector<std::string>& lines, const VerifyResult& r, std::string& err, const VerifyControl* control) {
    std::ostringstream h;
    h << "<!DOCTYPE html>\n<html lang=\"" << tr("es", "en") << "\"><head><meta charset=\"utf-8\"><title>" << tr("Informe del DCP", "DCP report") << "</title><style>body{font:14px Segoe UI,sans-serif;max-width:960px;margin:24px auto;padding:0 12px}"
      << ".e{color:#c62a2f}.w{color:#a35200}pre{white-space:pre-wrap}</style></head><body>\n<h1>" << Html(WideToUtf8(folder)) << "</h1>\n"
      << "<p><b class=\"" << (r.Ok() ? "" : "e") << "\">" << (r.Ok() ? tr("SUPERADA", "PASSED") : tr("FALLIDA", "FAILED")) << "</b>: " << r.checks << tr(" comprobaciones, ", " checks, ") << r.errors << tr(" error(es), ", " error(s), ") << r.warnings << tr(" aviso(s)", " warning(s)") << "</p>\n<pre>";
    for (const std::string& l : lines)
        h << "<span class=\"" << (l.rfind("ERROR", 0) == 0 ? "e" : l.rfind(tr("aviso", "warning"), 0) == 0 ? "w" : "") << "\">" << Html(l) << "</span>\n";
    h << "</pre>\n";
    DcpInfo dcp;
    std::string e;
    if (ReadDcp(folder, 0, dcp, e)) {
        int n = 0;
        for (const DcpReelInfo& reel : dcp.reels) {
            int rate = 24;
            ASDCP::JP2K::PictureDescriptor pd{};
            ASDCP::JP2K::MXFReader rd;
            ASDCP::JP2K::MXFSReader srd;
            if (ASDCP_SUCCESS(rd.OpenRead(WideToUtf8(reel.picture))) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd))) rate = (int)pd.EditRate.Numerator;
            else if (ASDCP_SUCCESS(srd.OpenRead(WideToUtf8(reel.picture))) && ASDCP_SUCCESS(srd.FillPictureDescriptor(pd))) rate = (int)pd.EditRate.Numerator;
            h << BitrateSection(reel.picture, reel.pictureEntry, reel.duration, rate, ++n, control);
        }
    }
    h << tr("<p>No es un validador certificado: las KDM no se comprueban.</p>\n</body></html>\n", "<p>Not a certified validator: KDMs are not checked.</p>\n</body></html>\n");
    std::ofstream f(htmlPath, std::ios::binary);
    f << h.str();
    if (!f) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(htmlPath); return false; }
    return true;
}
