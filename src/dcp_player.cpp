#include "i18n.h"
#include "dcp_player.h"
#include "speakers.h"
#include "settings.h"
#include <array>

#include "crypto_dcp.h"
#include "dcp_tools.h"
#include "gpu_j2k.h"
#include "util.h"
#include "xml_tree.h"
#include "xyz_display.h"

#include "AS_DCP.h"

#include <openjpeg.h>

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>

namespace {

double NowSec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string Lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

bool ReadText(const std::wstring& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

// ---- JPEG 2000 decoding from memory ----
struct MemIn {
    const uint8_t* data;
    size_t size, pos;
};

OPJ_SIZE_T MemRead(void* buf, OPJ_SIZE_T n, void* user) {
    MemIn* m = (MemIn*)user;
    if (m->pos >= m->size) return (OPJ_SIZE_T)-1;
    const size_t k = std::min<size_t>(n, m->size - m->pos);
    std::memcpy(buf, m->data + m->pos, k);
    m->pos += k;
    return k;
}
OPJ_OFF_T MemSkip(OPJ_OFF_T n, void* user) {
    MemIn* m = (MemIn*)user;
    const OPJ_OFF_T k = std::min<OPJ_OFF_T>(n, (OPJ_OFF_T)(m->size - m->pos));
    m->pos += (size_t)k;
    return k;
}
OPJ_BOOL MemSeek(OPJ_OFF_T n, void* user) {
    MemIn* m = (MemIn*)user;
    if (n < 0 || (size_t)n > m->size) return OPJ_FALSE;
    m->pos = (size_t)n;
    return OPJ_TRUE;
}
void Quiet(const char*, void*) {}

struct Planes {
    std::vector<int32_t> c[3];
    int w = 0, h = 0;
};

bool DecodeJ2k(const uint8_t* data, size_t size, int reduce, int threads, Planes& out, std::string& err) {
    opj_dparameters_t p;
    opj_set_default_decoder_parameters(&p);
    p.cp_reduce = (OPJ_UINT32)reduce;
    opj_codec_t* codec = opj_create_decompress(OPJ_CODEC_J2K);
    opj_set_info_handler(codec, Quiet, nullptr);
    opj_set_warning_handler(codec, Quiet, nullptr);
    opj_set_error_handler(codec, Quiet, nullptr);
    MemIn mem{data, size, 0};
    opj_stream_t* st = opj_stream_create(1 << 20, OPJ_TRUE);
    opj_stream_set_read_function(st, MemRead);
    opj_stream_set_skip_function(st, MemSkip);
    opj_stream_set_seek_function(st, MemSeek);
    opj_stream_set_user_data(st, &mem, nullptr);
    opj_stream_set_user_data_length(st, size);
    opj_image_t* img = nullptr;
    bool ok = opj_setup_decoder(codec, &p) && opj_codec_set_threads(codec, std::max(1, threads)) &&
              opj_read_header(st, codec, &img) && opj_decode(codec, st, img) && opj_end_decompress(codec, st);
    if (ok && (img->numcomps < 3 || !img->comps[0].data)) ok = false;
    if (ok) {
        out.w = (int)img->comps[0].w;
        out.h = (int)img->comps[0].h;
        for (int c = 0; c < 3; ++c) out.c[c].assign(img->comps[c].data, img->comps[c].data + (size_t)out.w * out.h);
    } else {
        err = tr("falló la decodificación JPEG 2000", "JPEG 2000 decoding failed");
    }
    if (img) opj_image_destroy(img);
    opj_stream_destroy(st);
    opj_destroy_codec(codec);
    return ok;
}

int64_t ParseTc(const std::string& s, int rate) {
    int h, m, sec, f;
    if (std::sscanf(s.c_str(), "%d:%d:%d:%d", &h, &m, &sec, &f) != 4) return -1;
    return ((int64_t)h * 3600 + m * 60 + sec) * rate + f;
}

uint32_t ParseArgb(const std::string& s) {
    unsigned v = 0xFFFFFFFF;
    if (s.size() == 8) std::sscanf(s.c_str(), "%8x", &v);
    return v & 0xFFFFFF;
}

} // namespace

bool DecodeXyz(const uint8_t* data, size_t size, std::vector<int32_t> (&planes)[3], int& width, int& height, std::string& err) {
    Planes p;
    if (!DecodeJ2k(data, size, 0, (int)std::max(1u, std::thread::hardware_concurrency()), p, err)) return false;
    for (int c = 0; c < 3; ++c) planes[c].swap(p.c[c]);
    width = p.w;
    height = p.h;
    return true;
}

struct DcpPlayer::Impl {
    struct Reel {
        std::wstring picPath, sndPath, subPath;
        std::vector<std::pair<std::string, std::wstring>> ccPaths;   // language, file
        int64_t start = 0, frames = 0, entry = 0, sndEntry = 0;
        std::unique_ptr<ASDCP::JP2K::MXFReader> pic;
        std::unique_ptr<ASDCP::JP2K::MXFSReader> picS;   // stereoscopic picture: the left eye is shown
        std::unique_ptr<ASDCP::PCM::MXFReader> snd;
        std::unique_ptr<ASDCP::AESDecContext> picDec, sndDec;
        std::unique_ptr<ASDCP::HMACContext> picMac, sndMac;
        ASDCP::PCM::AudioDescriptor ad{};
        bool picEnc = false, sndEnc = false, picOk = true, sndOk = true;
    };
    std::vector<Reel> reels;
    std::map<std::string, Bytes> keys;
    XyzDisplay xyz;
    std::atomic<HWAVEOUT> wo{nullptr};
    std::atomic<bool> audioLive{false};
    ASDCP::JP2K::FrameBuffer picBuf{4u << 20};
    std::unique_ptr<ASDCP::JP2K::SFrameBuffer> sbuf;
    ASDCP::PCM::FrameBuffer sndBuf;
    int threads = 4;
    GpuJ2kDecoder gpuDec;
    bool gpuReady = false;
    bool useGpu = true;

    int ReelFor(int64_t frame) const {
        for (size_t i = 0; i < reels.size(); ++i)
            if (frame >= reels[i].start && frame < reels[i].start + reels[i].frames) return (int)i;
        return -1;
    }
};

static std::mutex g_devMutex;
static std::string g_devName;

std::vector<std::string> DcpPlayer::OutputDevices() {
    std::vector<std::string> v;
    const UINT n = waveOutGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
        WAVEOUTCAPSW c{};
        if (waveOutGetDevCapsW(i, &c, sizeof(c)) == MMSYSERR_NOERROR) v.push_back(WideToUtf8(c.szPname));
    }
    return v;
}

void DcpPlayer::SetOutputDevice(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_devMutex);
    g_devName = name;
}

static UINT ResolveOutputDevice() {
    std::string want;
    { std::lock_guard<std::mutex> lock(g_devMutex); want = g_devName; }
    if (want.empty()) return WAVE_MAPPER;
    const UINT n = waveOutGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
        WAVEOUTCAPSW c{};
        // the capability name is cut at 31 characters: compare the beginning
        if (waveOutGetDevCapsW(i, &c, sizeof(c)) == MMSYSERR_NOERROR && WideToUtf8(c.szPname).compare(0, want.size() < 31 ? want.size() : 31, want, 0, want.size() < 31 ? want.size() : 31) == 0) return i;
    }
    return WAVE_MAPPER;
}

unsigned DcpPlayer::OutputDeviceId() { return ResolveOutputDevice(); }

DcpPlayer::DcpPlayer() : m_impl(new Impl) {}
DcpPlayer::~DcpPlayer() { Close(); }

void DcpPlayer::Close() {
    if (!m_open && !m_video.joinable()) return;
    m_stop = true;
    m_cv.notify_all();
    if (m_video.joinable()) m_video.join();
    if (m_audio.joinable()) m_audio.join();
    m_stop = false;
    m_impl.reset(new Impl);
    m_subs.clear();
    m_captions.clear();
    m_info = PlayerInfo{};
    m_open = false;
    m_playing = false;
    m_want = -1;
    m_wantSerial = m_doneSerial = m_takenSerial = 0;
    m_latest = PlayerFrame{};
}

std::string DcpPlayer::LastError() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_error;
}

bool DcpPlayer::Open(const std::wstring& folderIn, std::string& err, const std::wstring& keyPath, const std::wstring& ovFolder) {
    Close();
    m_impl.reset(new Impl);
    m_subs.clear();
    m_captions.clear();
    m_info = PlayerInfo{};
    Impl& im = *m_impl;
    im.threads = (int)std::max(2u, std::min(8u, std::thread::hardware_concurrency()));
    std::wstring folder = folderIn;
    while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) folder.pop_back();
    const std::wstring dir = folder + L"\\";

    // Keys written next to the DCP by WinDCP's own encryption.
    {
        Bytes cpl;
        std::string title, e;
        std::vector<ContentKey> keys;
        if (ReadKeyFile(KeyFilePathFor(folder), cpl, title, keys, e))
            for (const ContentKey& k : keys) im.keys[HexString(k.keyId)] = k.key;
        if (!keyPath.empty()) {
            keys.clear();
            if (!ReadContentKeys(keyPath, cpl, title, keys, e)) { err = e; return false; }
            for (const ContentKey& k : keys) im.keys[HexString(k.keyId)] = k.key;
        }
    }

    std::wstring amPath = dir + L"ASSETMAP.xml";
    if (GetFileAttributesW(amPath.c_str()) == INVALID_FILE_ATTRIBUTES) amPath = dir + L"ASSETMAP";
    std::string text, e;
    XNode am;
    if (!ReadText(amPath, text) || !ParseXml(text, am, e)) { err = tr("esta carpeta no tiene un ASSETMAP legible", "this folder has no readable ASSETMAP"); return false; }
    m_info.standard = am.ns.find("digicine") != std::string::npos ? "Interop" : "SMPTE";
    std::map<std::string, std::wstring> paths;
    std::string pklId;
    if (const XNode* list = am.Find("AssetList")) {
        for (const XNode& a : list->kids) {
            const XNode* ch = a.Find("ChunkList") ? a.Find("ChunkList")->Find("Chunk") : nullptr;
            if (!ch) continue;
            const std::string id = Lower(a.Text("Id"));
            paths[id] = Utf8ToWide(ch->Text("Path"));
            if (a.Find("PackingList")) pklId = id;
        }
    }
    if (pklId.empty() || !paths.count(pklId)) { err = tr("no hay lista de empaquetado en el ASSETMAP", "no packing list in the ASSETMAP"); return false; }
    XNode pkl;
    if (!ReadText(dir + paths[pklId], text) || !ParseXml(text, pkl, e)) { err = tr("lista de empaquetado ilegible", "unreadable packing list"); return false; }
    std::string cplId;
    if (const XNode* list = pkl.Find("AssetList"))
        for (const XNode& a : list->kids)
            if (a.Text("Type").find("asdcpKind=CPL") != std::string::npos) { cplId = Lower(a.Text("Id")); break; }
    // SMPTE packing lists (DCP-o-matic among them) type the CPL as plain "text/xml": the root element says what it is.
    if (cplId.empty())
        if (const XNode* list = pkl.Find("AssetList"))
            for (const XNode& a : list->kids) {
                const std::string id = Lower(a.Text("Id"));
                XNode doc;
                if (a.Text("Type").compare(0, 8, "text/xml") != 0 || !paths.count(id)) continue;
                if (ReadText(dir + paths[id], text) && ParseXml(text, doc, e) && doc.name == "CompositionPlaylist") { cplId = id; break; }
            }
    if (cplId.empty() || !paths.count(cplId)) { err = tr("el DCP no tiene lista de composición", "the DCP has no composition playlist"); return false; }
    XNode cpl;
    if (!ReadText(dir + paths[cplId], text) || !ParseXml(text, cpl, e)) { err = tr("lista de composición ilegible", "unreadable composition playlist"); return false; }
    m_info.title = cpl.Text("ContentTitleText");
    const XNode* reels = cpl.Find("ReelList");
    if (!reels || reels->kids.empty()) { err = tr("la composición no tiene bobinas", "the composition has no reels"); return false; }

    int64_t total = 0;
    m_markers.clear();
    m_reelStarts.clear();
    std::map<std::string, std::wstring> ov;
    bool ovRead = false;
    for (const XNode& reel : reels->kids) {
        const XNode* al = reel.Find("AssetList");
        const XNode* pic = al ? al->Find("MainPicture") : nullptr;
        if (!pic && al) pic = al->Find("MainStereoscopicPicture");
        if (!pic) continue;
        Impl::Reel r;
        int n = 0, d = 0;
        if (std::sscanf(pic->Text("EditRate").c_str(), "%d %d", &n, &d) == 2 && n > 0) m_info.fps = n;
        r.frames = std::strtoll(pic->Text("Duration").c_str(), nullptr, 10);
        r.entry = std::strtoll(pic->Text("EntryPoint").c_str(), nullptr, 10);
        r.start = total;
        total += r.frames;
        m_reelStarts.push_back(r.start);
        if (const XNode* mm = al->Find("MainMarkers"))
            if (const XNode* list = mm->Find("MarkerList"))
                for (const XNode& k : list->kids) {
                    const std::string label = k.Text("Label");
                    if (!label.empty()) m_markers.push_back({label, r.start + std::strtoll(k.Text("Offset").c_str(), nullptr, 10)});
                }
        auto bare = [](std::string id) { const size_t c = id.rfind(':'); if (c != std::string::npos) id = id.substr(c + 1); return Lower(id); };
        for (const XNode& a : al->kids) {   // a version file: fetch what it references from the original
            if (a.name == "MainMarkers" || paths.count(Lower(a.Text("Id")))) continue;
            if (!ovRead) { AddOvAssets(folder, ovFolder, ov); ovRead = true; }
        }
        auto pathOf = [&](const XNode* a) {
            if (!a) return std::wstring();
            auto it = paths.find(Lower(a->Text("Id")));
            if (it != paths.end()) return dir + it->second;
            auto o = ov.find(bare(a->Text("Id")));
            return o == ov.end() ? std::wstring() : o->second;
        };
        r.picPath = pathOf(pic);
        r.sndPath = pathOf(al->Find("MainSound"));
        r.subPath = pathOf(al->Find("MainSubtitle"));
        for (const XNode& a : al->kids)
            if (a.name == "ClosedCaption" || a.name == "MainClosedCaption") r.ccPaths.push_back({a.Text("Language"), pathOf(&a)});
        if (const XNode* snd = al->Find("MainSound")) r.sndEntry = std::strtoll(snd->Text("EntryPoint").c_str(), nullptr, 10);
        if (r.picPath.empty() || r.frames <= 0) { err = tr("una bobina no tiene imagen (si es un archivo de versión, elija la carpeta de su original)", "a reel has no picture (if this is a version file, choose the folder of its original)"); return false; }
        im.reels.push_back(std::move(r));
    }
    if (im.reels.empty()) { err = tr("no hay ninguna bobina reproducible", "no playable reel"); return false; }
    m_info.frames = total;
    m_info.reels = (int)im.reels.size();

    // Readers (the picture readers belong to the video thread, the sound readers to the audio thread).
    for (Impl::Reel& r : im.reels) {
        ASDCP::JP2K::PictureDescriptor pd;
        ASDCP::WriterInfo wi;
        {
            ASDCP::EssenceType_t et = ASDCP::ESS_UNKNOWN;
            ASDCP::EssenceType(WideToUtf8(r.picPath), et);
            if (et == ASDCP::ESS_JPEG_2000_S) {   // 3D: the left eye is played
                r.picS.reset(new ASDCP::JP2K::MXFSReader);
                if (ASDCP_FAILURE(r.picS->OpenRead(WideToUtf8(r.picPath)))) { err = tr("no se puede abrir ", "cannot open ") + WideToUtf8(r.picPath); return false; }
                r.picS->FillPictureDescriptor(pd);
                r.picS->FillWriterInfo(wi);
                m_info.stereo = true;
            } else {
                r.pic.reset(new ASDCP::JP2K::MXFReader);
                if (ASDCP_FAILURE(r.pic->OpenRead(WideToUtf8(r.picPath)))) { err = tr("no se puede abrir ", "cannot open ") + WideToUtf8(r.picPath); return false; }
                r.pic->FillPictureDescriptor(pd);
                r.pic->FillWriterInfo(wi);
            }
        }
        m_info.width = (int)pd.StoredWidth;
        m_info.height = (int)pd.StoredHeight;
        if (wi.EncryptedEssence) {
            m_info.encrypted = true;
            r.picEnc = true;
            auto it = im.keys.find(HexString(Bytes(wi.CryptographicKeyID, wi.CryptographicKeyID + 16)));
            if (it == im.keys.end()) { m_info.keysMissing = true; r.picOk = false; }
            else {
                r.picDec.reset(new ASDCP::AESDecContext);
                r.picDec->InitKey(it->second.data());
                if (wi.UsesHMAC) { r.picMac.reset(new ASDCP::HMACContext); r.picMac->InitKey(it->second.data(), wi.LabelSetType); }
            }
        }
        if (!r.sndPath.empty()) {
            r.snd.reset(new ASDCP::PCM::MXFReader);
            if (ASDCP_FAILURE(r.snd->OpenRead(WideToUtf8(r.sndPath)))) { r.snd.reset(); continue; }
            r.snd->FillAudioDescriptor(r.ad);
            m_info.soundChannels = (int)r.ad.ChannelCount;
            m_info.soundRate = r.ad.AudioSamplingRate.Numerator == 96000 ? 96000 : 48000;
            ASDCP::WriterInfo sw;
            r.snd->FillWriterInfo(sw);
            if (sw.EncryptedEssence) {
                m_info.encrypted = true;
                r.sndEnc = true;
                auto it = im.keys.find(HexString(Bytes(sw.CryptographicKeyID, sw.CryptographicKeyID + 16)));
                if (it == im.keys.end()) { m_info.keysMissing = true; r.sndOk = false; }
                else {
                    r.sndDec.reset(new ASDCP::AESDecContext);
                    r.sndDec->InitKey(it->second.data());
                    if (sw.UsesHMAC) { r.sndMac.reset(new ASDCP::HMACContext); r.sndMac->InitKey(it->second.data(), sw.LabelSetType); }
                }
            }
        }
    }
    if (m_info.keysMissing) {
        err = keyPath.empty() ? tr("DCP cifrado y sin clave: indique una KDM hecha para WinDCP o su archivo _KEYS.txt en el campo de claves.",
                                   "Encrypted DCP and no key: give a KDM made for WinDCP or its _KEYS.txt file in the key field.")
                              : tr("DCP cifrado: el archivo de claves indicado no contiene la clave de este DCP (es de otra composición).",
                                   "Encrypted DCP: the key file given does not hold the key of this DCP (it belongs to another composition).");
        return false;
    }

    // ---- Subtitles ----
    std::function<void(const XNode&, uint32_t, int, std::vector<SubCue>&, int64_t, int)> walk;
    walk = [&](const XNode& n, uint32_t rgb, int size, std::vector<SubCue>& out, int64_t base, int rate) {
        if (n.name == "Font") {
            if (!n.Attr("Color").empty()) rgb = ParseArgb(n.Attr("Color"));
            if (!n.Attr("Size").empty()) size = std::atoi(n.Attr("Size").c_str());
        }
        if (n.name == "Subtitle") {
            SubCue cue;
            const int64_t a = ParseTc(n.Attr("TimeIn"), rate), b = ParseTc(n.Attr("TimeOut"), rate);
            if (a < 0 || b <= a) return;
            cue.in = base + a;
            cue.out = base + b;
            int effect = 0;
            uint32_t effectRgb = 0;
            std::function<void(const XNode&, uint32_t, int)> texts = [&](const XNode& t, uint32_t c2, int s2) {
                if (t.name == "Font") {
                    if (!t.Attr("Color").empty()) c2 = ParseArgb(t.Attr("Color"));
                    if (!t.Attr("Size").empty()) s2 = std::atoi(t.Attr("Size").c_str());
                    if (!t.Attr("Effect").empty()) effect = t.Attr("Effect") == "border" ? 1 : (t.Attr("Effect") == "shadow" ? 2 : 0);
                    if (!t.Attr("EffectColor").empty()) effectRgb = ParseArgb(t.Attr("EffectColor"));
                }
                if (t.name == "Text") {
                    SubLine l;
                    l.text = t.text;
                    for (const XNode& k : t.kids) { if (!l.text.empty() && !k.text.empty()) l.text += ' '; l.text += k.text; }
                    const std::string va = t.Attr("Valign").empty() ? t.Attr("VAlign") : t.Attr("Valign");
                    const std::string ha = t.Attr("Halign").empty() ? t.Attr("HAlign") : t.Attr("Halign");
                    const std::string vp = t.Attr("Vposition").empty() ? t.Attr("VPosition") : t.Attr("Vposition");
                    l.valign = va == "top" ? 1 : (va == "center" ? 2 : 0);
                    const std::string hp = t.Attr("Hposition").empty() ? t.Attr("HPosition") : t.Attr("Hposition");
                    l.hpos = hp.empty() ? 0.0 : std::atof(hp.c_str());
                    l.effect = effect;
                    l.effectRgb = effectRgb;
                    l.halign = ha == "left" ? 0 : (ha == "right" ? 2 : 1);
                    l.vpos = vp.empty() ? 8.0 : std::atof(vp.c_str());
                    l.size = s2;
                    l.rgb = c2;
                    if (!l.text.empty()) cue.lines.push_back(l);
                    return;
                }
                for (const XNode& k : t.kids) texts(k, c2, s2);
            };
            for (const XNode& k : n.kids) texts(k, rgb, size);
            if (!cue.lines.empty()) out.push_back(cue);
            return;
        }
        for (const XNode& k : n.kids) walk(k, rgb, size, out, base, rate);
    };
    auto readCues = [&](const std::wstring& path, int64_t start, std::vector<SubCue>& out) {
        if (path.empty()) return;
        std::string xml;
        if (path.size() > 4 && Lower(WideToUtf8(path.substr(path.size() - 4))) == ".xml") {
            ReadText(path, xml);
        } else {
            ASDCP::TimedText::MXFReader tr;
            if (ASDCP_FAILURE(tr.OpenRead(WideToUtf8(path)))) return;
            ASDCP::WriterInfo sw;
            tr.FillWriterInfo(sw);
            std::unique_ptr<ASDCP::AESDecContext> dec;
            std::unique_ptr<ASDCP::HMACContext> mac;
            if (sw.EncryptedEssence) {
                auto it = im.keys.find(HexString(Bytes(sw.CryptographicKeyID, sw.CryptographicKeyID + 16)));
                if (it == im.keys.end()) return;
                dec.reset(new ASDCP::AESDecContext);
                dec->InitKey(it->second.data());
                if (sw.UsesHMAC) { mac.reset(new ASDCP::HMACContext); mac->InitKey(it->second.data(), sw.LabelSetType); }
            }
            if (ASDCP_FAILURE(tr.ReadTimedTextResource(xml, dec.get(), mac.get()))) return;
        }
        XNode root;
        if (xml.empty() || !ParseXml(xml, root, e)) return;
        int rate = m_info.fps;
        const std::string tcr = root.Text("TimeCodeRate");
        if (!tcr.empty()) rate = std::max(1, std::atoi(tcr.c_str()));
        walk(root, 0xFFFFFF, 42, out, start, rate);
    };
    for (Impl::Reel& r : im.reels) {
        readCues(r.subPath, r.start, m_subs);
        for (size_t i = 0; i < r.ccPaths.size(); ++i) {   // the same track sits in the same place in every reel
            if (i >= m_captions.size()) m_captions.push_back({r.ccPaths[i].first, {}});
            readCues(r.ccPaths[i].second, r.start, m_captions[i].cues);
        }
    }
    auto byStart = [](const SubCue& a, const SubCue& b) { return a.in < b.in; };
    for (CaptionTrack& t : m_captions) std::sort(t.cues.begin(), t.cues.end(), byStart);
    std::sort(m_subs.begin(), m_subs.end(), byStart);
    m_info.hasSubtitles = !m_subs.empty();

    {
        std::string gerr;
        im.gpuReady = im.gpuDec.Open(gerr);
        m_info.backend = im.gpuReady ? "GPU (CUDA, nvJPEG2000)" : tr("CPU (OpenJPEG): ", "CPU (OpenJPEG): ") + gerr;
    }
    m_open = true;
    m_stoppedAt = m_startFrame = 0;
    m_stop = false;
    m_video = std::thread([this] { VideoThread(); });
    m_audio = std::thread([this] { AudioThread(); });
    return true;
}

// ---------------------------------------------------------------------------------------------------
// Video
// ---------------------------------------------------------------------------------------------------
int DcpPlayer::ReduceFor(bool playing) const {
    const int q = m_quality;
    const bool big = m_info.width > 2048;
    if (q == 2) return 0;
    if (q == 1) return big ? 2 : 1;
    if (m_impl->useGpu && m_impl->gpuReady) return playing && big ? 1 : 0;   // the GPU keeps up at full 2K; 4K plays at half
    return playing ? (big ? 2 : 1) : 0;
}

// The decoders give a BT.709 signal. For a monitor that expects something else: back to linear light, to the monitor's
// primaries, and encoded with the sRGB curve (which Display P3 also uses).
static void ApplyMonitorProfile(std::vector<uint8_t>& rgba, int profile) {
    static const auto linear = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) { const float v = i / 255.0f; t[i] = std::pow(v, 2.2f); }
        return t;
    }();
    static const auto srgb = [] {
        std::array<uint8_t, 4096> t{};
        for (int i = 0; i < 4096; ++i) { const float v = i / 4095.0f; t[i] = (uint8_t)(255.0f * (v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f) + 0.5f); }
        return t;
    }();
    auto code = [](float v) { return srgb[(size_t)(std::clamp(v, 0.0f, 1.0f) * 4095.0f + 0.5f)]; };
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        const float r = linear[rgba[i]], g = linear[rgba[i + 1]], b = linear[rgba[i + 2]];
        if (profile == 2) {   // linear BT.709 -> P3-D65
            rgba[i] = code(0.82246f * r + 0.17754f * g);
            rgba[i + 1] = code(0.03319f * r + 0.96681f * g);
            rgba[i + 2] = code(0.01708f * r + 0.07240f * g + 0.91052f * b);
        } else {
            rgba[i] = code(r);
            rgba[i + 1] = code(g);
            rgba[i + 2] = code(b);
        }
    }
}

bool DcpPlayer::DecodeFrame(int64_t frame, int reduce, PlayerFrame& out, std::string& err) {
    Impl& im = *m_impl;
    const int ri = im.ReelFor(frame);
    if (ri < 0) { err = tr("fotograma fuera de rango", "frame out of range"); return false; }
    Impl::Reel& r = im.reels[(size_t)ri];
    if ((!r.pic && !r.picS) || !r.picOk) { err = tr("imagen ilegible", "picture not readable"); return false; }
    const uint32_t local = (uint32_t)(frame - r.start + r.entry);
    // decodes the codestream in im.picBuf
    auto decode = [&](PlayerFrame& to) -> bool {
        to.frame = frame;
        if (im.useGpu && im.gpuReady) {
            // nvJPEG2000 decodes the whole picture on the GPU; the reduction is a box filter in the colour kernel.
            std::string gerr;
            int ow = 0, oh = 0;
            if (im.gpuDec.DecodeToRgba(im.picBuf.RoData(), im.picBuf.Size(), 1 << std::min(reduce, 2), to.rgba, ow, oh, gerr)) {
                to.w = ow;
                to.h = oh;
                if (m_monitorProfile) ApplyMonitorProfile(to.rgba, m_monitorProfile);
                return true;
            }
            // The GPU could not decode this stream: use the CPU for the frame.
        }
        Planes pl;
        if (!DecodeJ2k(im.picBuf.RoData(), im.picBuf.Size(), reduce, im.threads, pl, err)) return false;
        to.w = pl.w;
        to.h = pl.h;
        to.rgba.resize((size_t)pl.w * pl.h * 4);
        im.xyz.ConvertParallel(pl.c[0].data(), pl.c[1].data(), pl.c[2].data(), (size_t)pl.w * pl.h, to.rgba.data(), im.threads);
        if (m_monitorProfile) ApplyMonitorProfile(to.rgba, m_monitorProfile);
        return true;
    };
    if (!r.picS) {
        if (ASDCP_FAILURE(r.pic->ReadFrame(local, im.picBuf, r.picDec.get(), r.picMac.get()))) { err = tr("no se puede leer el fotograma ", "cannot read frame ") + std::to_string(frame); return false; }
        return decode(out);
    }
    if (!im.sbuf) im.sbuf.reset(new ASDCP::JP2K::SFrameBuffer(4u << 20));
    if (ASDCP_FAILURE(r.picS->ReadFrame(local, *im.sbuf, r.picDec.get(), r.picMac.get()))) { err = tr("no se puede leer el fotograma ", "cannot read frame ") + std::to_string(frame); return false; }
    auto eye = [&](const ASDCP::JP2K::FrameBuffer& src, PlayerFrame& to) -> bool {
        if (im.picBuf.Capacity() < src.Size()) im.picBuf.Capacity(src.Size());
        std::memcpy(im.picBuf.Data(), src.RoData(), src.Size());
        im.picBuf.Size(src.Size());
        return decode(to);
    };
    const int view = m_eyeView;
    if (view < 2) return eye(view == 1 ? im.sbuf->Right : im.sbuf->Left, out);
    PlayerFrame right;
    if (!eye(im.sbuf->Left, out) || !eye(im.sbuf->Right, right)) return false;
    if (right.w != out.w || right.h != out.h) return true;
    const size_t w = (size_t)out.w, h = (size_t)out.h;
    uint32_t* l = reinterpret_cast<uint32_t*>(out.rgba.data());
    const uint32_t* rp = reinterpret_cast<const uint32_t*>(right.rgba.data());
    if (view == 4) {
        for (size_t i = 0; i < w * h; ++i) l[i] = (l[i] & 0xFF0000FFu) | (rp[i] & 0x00FFFF00u);   // red from the left, green and blue from the right
    } else if (view == 2) {   // each eye squeezed to half the width
        std::vector<uint32_t> row(w);
        for (size_t y = 0; y < h; ++y) {
            for (size_t x = 0; x < w / 2; ++x) { row[x] = l[y * w + x * 2]; row[w / 2 + x] = rp[y * w + x * 2]; }
            std::memcpy(l + y * w, row.data(), (w / 2) * 2 * 4);
        }
    } else {                  // top and bottom
        for (size_t y = 0; y < h / 2; ++y) std::memmove(l + y * w, l + y * 2 * w, w * 4);
        for (size_t y = 0; y < h / 2; ++y) std::memcpy(l + (h / 2 + y) * w, rp + y * 2 * w, w * 4);
    }
    return true;
}

void DcpPlayer::SetEyeView(int v) {
    if (m_eyeView.exchange(v) == v) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_wantSerial;
    m_cv.notify_all();
}

void DcpPlayer::SetMonitorProfile(int p) {
    if (m_monitorProfile.exchange(p) == p) return;
    // a paused picture has to be decoded again to show the new profile
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_wantSerial;
    m_cv.notify_all();
}

void DcpPlayer::RequestFrame(int64_t frame) {
    std::lock_guard<std::mutex> lock(m_mutex);
    frame = std::clamp<int64_t>(frame, 0, std::max<int64_t>(0, m_info.frames - 1));
    if (frame == m_want && m_doneSerial >= m_wantSerial && m_latest.frame == frame) return;
    if (frame != m_want || m_doneSerial >= m_wantSerial) {
        m_want = frame;
        ++m_wantSerial;
    }
    m_cv.notify_all();
}

bool DcpPlayer::TakeFrame(PlayerFrame& out) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_latest.serial == m_takenSerial || m_latest.rgba.empty()) return false;
    out = m_latest;
    m_takenSerial = m_latest.serial;
    return true;
}

void DcpPlayer::VideoThread() {
    uint64_t serial = 0;
    for (;;) {
        int64_t frame;
        uint64_t ws;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [&] { return m_stop || m_doneSerial < m_wantSerial; });
            if (m_stop) return;
            frame = m_want;
            ws = m_wantSerial;
        }
        PlayerFrame f;
        std::string err;
        const double t0 = NowSec();
        const bool ok = DecodeFrame(frame, ReduceFor(m_playing), f, err);
        const double ms = (NowSec() - t0) * 1000.0;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (ok) {
            f.serial = ++serial;
            m_latest = std::move(f);
            m_decodeMs = m_decodeMs * 0.8 + ms * 0.2;
            ++m_decoded;
            m_error.clear();
        } else {
            m_error = err;
        }
        m_doneSerial = ws;   // even on failure, so the thread does not spin on a bad frame
    }
}

// ---------------------------------------------------------------------------------------------------
// Sound
// ---------------------------------------------------------------------------------------------------
bool DcpPlayer::ReadAudioFrame(int64_t frame, std::vector<int16_t>& stereo, int speakers) {
    Impl& im = *m_impl;
    const int spf = m_info.soundRate / std::max(1, m_info.fps);
    stereo.assign((size_t)spf * (size_t)speakers, 0);
    const int ri = im.ReelFor(frame);
    if (ri < 0) return false;
    Impl::Reel& r = im.reels[(size_t)ri];
    if (!r.snd || !r.sndOk) return false;
    const uint32_t local = (uint32_t)(frame - r.start + r.sndEntry);
    if (im.sndBuf.Capacity() < ASDCP::PCM::CalcFrameBufferSize(r.ad)) im.sndBuf.Capacity(ASDCP::PCM::CalcFrameBufferSize(r.ad));
    if (ASDCP_FAILURE(r.snd->ReadFrame(local, im.sndBuf, r.sndDec.get(), r.sndMac.get()))) return false;
    const int ch = (int)r.ad.ChannelCount;
    const uint8_t* d = im.sndBuf.RoData();
    const size_t samples = std::min<size_t>((size_t)spf, im.sndBuf.Size() / (size_t)(3 * ch));
    const unsigned silent = m_silent;
    auto s24 = [&](size_t i, int c) -> float {
        if (silent >> c & 1) return 0.0f;
        const uint8_t* p = d + (i * (size_t)ch + (size_t)c) * 3;
        int32_t v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24);
        return (float)v / 2147483648.0f;
    };
    for (int c = 0; c < 16; ++c) m_readPeak[c] = 0.0f;
    for (size_t i = 0; i < samples; ++i)
        for (int c = 0; c < ch && c < 16; ++c) m_readPeak[c] = std::max(m_readPeak[c], std::fabs(s24(i, c)));
    if (speakers > 2) {   // channel by channel
        double one[16] = {};
        const int have = std::min(ch, 16);
        for (size_t i = 0; i < samples; ++i) {
            for (int c = 0; c < have; ++c) one[c] = s24(i, c);
            ToSpeakers(one, have, speakers, 32767.0, stereo.data() + i * (size_t)speakers);
        }
        return true;
    }
    for (size_t i = 0; i < samples; ++i) {
        float L, R;
        if (ch >= 6) {   // 5.1 (L R C LFE Ls Rs) to stereo, LFE left out
            const float c = s24(i, 2) * 0.7071f;
            L = s24(i, 0) + c + s24(i, 4) * 0.7071f;
            R = s24(i, 1) + c + s24(i, 5) * 0.7071f;
            if (ch >= 12) {   // 7.1: the rear surrounds sit at channels 11 and 12
                L += s24(i, 10) * 0.7071f;
                R += s24(i, 11) * 0.7071f;
            }
            L *= 0.6f;
            R *= 0.6f;
        } else if (ch == 1) {
            L = R = s24(i, 0);
        } else {
            L = s24(i, 0);
            R = s24(i, 1);
        }
        stereo[i * 2] = (int16_t)std::clamp(L * 32767.0f, -32768.0f, 32767.0f);
        stereo[i * 2 + 1] = (int16_t)std::clamp(R * 32767.0f, -32768.0f, 32767.0f);
    }
    return true;
}

bool DcpPlayer::ReadAudioChannels(int64_t frame, std::vector<float>& out, int& channels) {
    Impl& im = *m_impl;
    const int spf = m_info.soundRate / std::max(1, m_info.fps);
    const int ri = im.ReelFor(frame);
    channels = 2;
    if (ri < 0) return false;
    Impl::Reel& r = im.reels[(size_t)ri];
    if (!r.snd || !r.sndOk) return false;
    const int ch = (int)r.ad.ChannelCount;
    channels = ch >= 6 ? 6 : (ch == 1 ? 1 : 2);
    out.assign((size_t)spf * (size_t)channels, 0.0f);
    const uint32_t local = (uint32_t)(frame - r.start + r.sndEntry);
    if (im.sndBuf.Capacity() < ASDCP::PCM::CalcFrameBufferSize(r.ad)) im.sndBuf.Capacity(ASDCP::PCM::CalcFrameBufferSize(r.ad));
    if (ASDCP_FAILURE(r.snd->ReadFrame(local, im.sndBuf, r.sndDec.get(), r.sndMac.get()))) return false;
    const uint8_t* d = im.sndBuf.RoData();
    const size_t samples = std::min<size_t>((size_t)spf, im.sndBuf.Size() / (size_t)(3 * ch));
    for (size_t i = 0; i < samples; ++i)
        for (int c = 0; c < channels; ++c) {
            const uint8_t* p = d + (i * (size_t)ch + (size_t)c) * 3;
            const int32_t v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24);
            out[i * (size_t)channels + (size_t)c] = (float)v / 2147483648.0f;
        }
    return true;
}

void DcpPlayer::AudioThread() {
    Impl& im = *m_impl;
    constexpr int kBufs = 8, kFramesPerBuf = 2;
    const int spf = m_info.soundRate / std::max(1, m_info.fps);
    const unsigned device = ResolveOutputDevice();
    int speakers = m_info.soundChannels > 0 ? OutputSpeakers(device) : 2;
    HWAVEOUT wo = nullptr;
    if (speakers > 2 && !OpenSpeakers(&wo, device, m_info.soundRate, speakers)) speakers = 2;
    const bool dev = speakers > 2 || OpenSpeakers(&wo, device, m_info.soundRate, 2);
    WAVEHDR hdr[kBufs] = {};
    std::vector<int16_t> data[kBufs];
    if (dev) {
        for (int i = 0; i < kBufs; ++i) {
            data[i].assign((size_t)spf * kFramesPerBuf * speakers, 0);
            hdr[i].lpData = (LPSTR)data[i].data();
            hdr[i].dwBufferLength = (DWORD)(data[i].size() * 2);
            waveOutPrepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
        }
        waveOutSetVolume(wo, (DWORD)(m_volume * 0xFFFF) | ((DWORD)(m_volume * 0xFFFF) << 16));
        im.wo = wo;
        im.audioLive = true;
    }
    uint64_t gen = (uint64_t)-1;
    int64_t next = 0;
    bool running = false;
    std::vector<int16_t> tmp;
    while (!m_stop) {
        const uint64_t g = m_gen;
        if (g != gen) {
            gen = g;
            if (dev) waveOutReset(wo);
            std::lock_guard<std::mutex> lock(m_mutex);
            next = m_startFrame;
            running = m_playing;
            m_audioReady = g;
        }
        if (!dev || !running || m_info.soundChannels == 0) { Sleep(5); continue; }
        bool filled = false;
        for (int i = 0; i < kBufs; ++i) {
            if (hdr[i].dwFlags & WHDR_INQUEUE) continue;
            if (next >= m_info.frames + 2) break;
            float pk[16] = {};
            auto frame = [&](int64_t f) {   // one frame of the programme into tmp; silence outside it
                if (f < 0 || !ReadAudioFrame(f, tmp, speakers)) { tmp.assign((size_t)spf * speakers, 0); return; }
                for (int c = 0; c < 16; ++c) pk[c] = std::max(pk[c], m_readPeak[c]);
            };
            const int64_t delay = (int64_t)Settings().audioDelayMs * m_info.soundRate / 1000;
            for (int k = 0; k < kFramesPerBuf; ++k) {
                int16_t* out = data[i].data() + (size_t)k * spf * speakers;
                const int64_t from = (next + k) * spf - delay;
                const int64_t first = from >= 0 ? from / spf : -((-from + spf - 1) / spf);
                const size_t skip = (size_t)(from - first * spf);
                frame(first);
                std::memcpy(out, tmp.data() + skip * speakers, ((size_t)spf - skip) * speakers * 2);
                if (skip) {
                    frame(first + 1);
                    std::memcpy(out + ((size_t)spf - skip) * speakers, tmp.data(), skip * speakers * 2);
                }
            }
            for (int c = 0; c < 16; ++c) m_chPeak[c] = pk[c];
            waveOutWrite(wo, &hdr[i], sizeof(WAVEHDR));
            next += kFramesPerBuf;
            filled = true;
            if (m_gen != gen) break;
        }
        if (!filled) Sleep(4);
    }
    if (dev) {
        im.audioLive = false;
        im.wo = nullptr;
        waveOutReset(wo);
        for (int i = 0; i < kBufs; ++i) waveOutUnprepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
        waveOutClose(wo);
    }
}

// ---------------------------------------------------------------------------------------------------
// Transport
// ---------------------------------------------------------------------------------------------------
void DcpPlayer::SetUseGpu(bool gpu) {
    if (!m_impl) return;
    m_impl->useGpu = gpu;
    if (m_open) m_info.backend = gpu && m_impl->gpuReady ? "GPU (CUDA, nvJPEG2000)" : "CPU (OpenJPEG)";
}

void DcpPlayer::SetVolume(float v) {
    m_volume = std::clamp(v, 0.0f, 1.0f);
    HWAVEOUT wo = m_impl->wo;
    if (wo) waveOutSetVolume(wo, (DWORD)(m_volume * 0xFFFF) | ((DWORD)(m_volume * 0xFFFF) << 16));
}

void DcpPlayer::Play() {
    if (!m_open || m_playing) return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stoppedAt >= m_info.frames - 1) m_stoppedAt = 0;
        m_startFrame = m_stoppedAt;
        m_clockStart = NowSec();
        m_playing = true;
        ++m_gen;
    }
}

void DcpPlayer::Pause() {
    if (!m_open || !m_playing) return;
    const int64_t pos = Position();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stoppedAt = pos;
    m_playing = false;
    ++m_gen;
}

void DcpPlayer::Seek(int64_t frame) {
    if (!m_open) return;
    frame = std::clamp<int64_t>(frame, 0, std::max<int64_t>(0, m_info.frames - 1));
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stoppedAt = frame;
    m_startFrame = frame;
    m_clockStart = NowSec();
    ++m_gen;
}

int64_t DcpPlayer::Position() {
    if (!m_open) return 0;
    if (!m_playing) return m_stoppedAt;
    int64_t pos;
    HWAVEOUT wo = m_impl->wo;
    if (m_impl->audioLive && wo && m_info.soundChannels > 0 && m_audioReady == m_gen) {
        MMTIME t{};
        t.wType = TIME_SAMPLES;
        waveOutGetPosition(wo, &t, sizeof(t));
        pos = m_startFrame + (int64_t)((double)t.u.sample * m_info.fps / (double)m_info.soundRate);
    } else {
        pos = m_startFrame + (int64_t)((NowSec() - m_clockStart) * m_info.fps);
    }
    if (pos >= m_info.frames - 1) {
        pos = m_info.frames - 1;
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stoppedAt = pos;
        m_playing = false;
        ++m_gen;
    }
    return std::max<int64_t>(0, pos);
}
