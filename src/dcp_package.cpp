#include "i18n.h"
#include "dcp_package.h"

#include "crypto_dcp.h"
#include "subtitles.h"
#include "util.h"

#include <algorithm>
#include <list>

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <fstream>
#include <sstream>

#include "AS_DCP.h"
#include "Metadata.h"

namespace {

const char* CplNs(bool interop) {
    return interop ? "http://www.digicine.com/PROTO-ASDCP-CPL-20040511#" : "http://www.smpte-ra.org/schemas/429-7/2006/CPL";
}
const char* PklNs(bool interop) {
    return interop ? "http://www.digicine.com/PROTO-ASDCP-PKL-20040311#" : "http://www.smpte-ra.org/schemas/429-8/2007/PKL";
}
const char* AmNs(bool interop) {
    return interop ? "http://www.digicine.com/PROTO-ASDCP-AM-20040311#" : "http://www.smpte-ra.org/schemas/429-9/2007/AM";
}

bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>& data) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return !data.empty();
}

std::string Hex(const uint8_t u[16]) {
    std::string s;
    static const char* d = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) { s += d[u[i] >> 4]; s += d[u[i] & 15]; }
    return s;
}

std::string XmlEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        default: o += c;
        }
    }
    return o;
}

bool WriteText(const std::wstring& path, const std::string& text, std::string& err) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(path); return false; }
    f << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" << text;
    return f.good();
}

} // namespace

const ContentKindInfo* ContentKinds(int& count) {
    static const ContentKindInfo k[] = {
        {"feature", "FTR", nullptr},       {"short", "SHR", nullptr},  {"trailer", "TLR", nullptr}, {"test", "TST", nullptr},
        {"transitional", "XSN", nullptr},  {"rating", "RTG", nullptr}, {"teaser", "TSR", nullptr},  {"policy", "POL", nullptr},
        {"psa", "PSA", nullptr},           {"advertisement", "ADV", nullptr},
        // added by the ISDCF registry, with their own scope
        {"clip", "CLP", "http://www.smpte-ra.org/schemas/429-16/2014/CPL-Metadata#scope/content-kind"},
        {"promo", "PRO", "http://www.smpte-ra.org/schemas/429-16/2014/CPL-Metadata#scope/content-kind"},
        {"stereocard", "STR", "http://www.smpte-ra.org/schemas/429-16/2014/CPL-Metadata#scope/content-kind"},
        {"episode", "EPS", "http://www.smpte-ra.org/schemas/2067-3/2013#content-kind"},
        {"highlights", "HLT", "http://www.smpte-ra.org/schemas/2067-3/2013#content-kind"},
        {"event", "EVT", "http://www.smpte-ra.org/schemas/2067-3/2013#content-kind"},
    };
    count = (int)(sizeof(k) / sizeof(k[0]));
    return k;
}

// The scope attribute of <ContentKind>: kinds outside SMPTE 429-7 say where they are defined (SMPTE CPLs only).
static std::string KindScope(const std::string& name) {
    int n = 0;
    const ContentKindInfo* k = ContentKinds(n);
    for (int i = 0; i < n; ++i)
        if (name == k[i].name && k[i].scope) return std::string(" scope=\"") + k[i].scope + "\"";
    return {};
}

struct CcTrack {   // one closed caption track of a reel
    uint8_t id[16] = {}, res[16] = {}, key[16] = {};
    std::string file, hash, language;
    uint64_t bytes = 0;
    bool has = false;
};

// One reel: its own picture and sound MXF files, identifiers and digests.
struct TrackView {   // the fields of one timed-text track (subtitles or closed captions) of a reel
    uint8_t* id; uint8_t* res; uint8_t* key; std::string* file; std::string* hash; uint64_t* bytes; bool* has;
};

namespace {
// One KLV packet of an MXF file, and reading an unfinished one packet by packet (no index needed).
struct Klv {
    uint8_t key[16] = {};
    uint64_t value = 0, size = 0;   // where its value starts and how long the whole packet is
    bool Essence(uint8_t kind) const {   // a frame of picture (0x15) or sound (0x16)
        static const uint8_t generic[12] = {0x06, 0x0e, 0x2b, 0x34, 0x01, 0x02, 0x01, 0x01, 0x0d, 0x01, 0x03, 0x01};
        return !std::memcmp(key, generic, 12) && key[12] == kind;
    }
};

struct TrackFile {
    HANDLE h = INVALID_HANDLE_VALUE;
    uint64_t length = 0;
    ~TrackFile() { Close(); }
    void Close() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    bool Open(const std::wstring& path) {
        h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        LARGE_INTEGER n{};
        if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &n)) return false;
        length = (uint64_t)n.QuadPart;
        return true;
    }
    bool Read(uint64_t at, uint8_t* to, uint32_t n) {
        LARGE_INTEGER p{};
        p.QuadPart = (LONGLONG)at;
        DWORD got = 0;
        return SetFilePointerEx(h, p, nullptr, FILE_BEGIN) && ReadFile(h, to, n, &got, nullptr) && got == n;
    }
    bool Packet(uint64_t at, Klv& k) {
        uint8_t b[25] = {};
        if (at + 17 > length) return false;
        const uint32_t have = (uint32_t)std::min<uint64_t>(sizeof b, length - at);
        if (!Read(at, b, have) || b[0] != 0x06 || b[1] != 0x0e || b[2] != 0x2b || b[3] != 0x34) return false;
        std::memcpy(k.key, b, 16);
        uint64_t n = b[16];
        k.value = 17;
        if (n & 0x80) {
            const unsigned bytes = (unsigned)(n & 0x7f);
            if (!bytes || bytes > 8 || 17 + bytes > have) return false;
            n = 0;
            for (unsigned i = 0; i < bytes; ++i) n = (n << 8) | b[17 + i];
            k.value += bytes;
        }
        if (n > length) return false;
        k.size = k.value + n;
        return at + k.size <= length;   // a packet cut short does not count
    }
    bool FindEssence(uint8_t kind, uint64_t& at) {   // behind the header and the body partition pack
        Klv k;
        at = 0;
        for (int i = 0; i < 10000 && Packet(at, k); ++i, at += k.size)
            if (k.Essence(kind)) return true;
        return false;
    }
    bool Cut(uint64_t n) {
        LARGE_INTEGER p{};
        p.QuadPart = (LONGLONG)n;
        if (n > length || !SetFilePointerEx(h, p, nullptr, FILE_BEGIN) || !SetEndOfFile(h)) return false;
        length = n;
        return true;
    }
};

} // namespace

struct Reel {
    uint8_t picId[16] = {}, sndId[16] = {}, reelId[16] = {}, subId[16] = {};
    uint8_t markId[16] = {}, subRes[16] = {};
    std::vector<CcTrack> cc;      // closed captions: further timed-text assets
    uint8_t picKey[16] = {}, sndKey[16] = {}, subKey[16] = {};   // KeyId of each encrypted asset
    std::string picFinal, sndFinal;   // resumed reel: it is written under the saved names until it is closed
    std::string picFile, sndFile, subFile, fontFile;   // fontFile: Interop only (separate asset)
    uint8_t fontId[16] = {};
    uint64_t fontBytes = 0;
    std::string fontHash;
    uint64_t picBytes = 0, sndBytes = 0, subBytes = 0;
    bool resumed = false;         // reopened from an interrupted run: already in the journal
    bool picExt = false, sndExt = false, subExt = false;   // referenced from another package: not part of this PKL / ASSETMAP
    std::string picHash, sndHash, subHash;
    int64_t frames = 0;           // picture frames in this reel
    bool sndOpen = false;
    bool hasSub = false;          // timed-text (subtitle) asset written for this reel
    TrackView Sub() { return {subId, subRes, subKey, &subFile, &subHash, &subBytes, &hasSub}; }
    static TrackView Cc(CcTrack& c) { return {c.id, c.res, c.key, &c.file, &c.hash, &c.bytes, &c.has}; }
};

struct DcpPackage::Impl {
    std::string tag;   // title part of the file names (empty = ids only)
    ASDCP::JP2K::MXFWriter pic;
    ASDCP::JP2K::MXFSWriter picS;   // stereoscopic picture writer
    bool stereo = false;
    int eye = 0;                    // next eye to write: 0 left, 1 right
    ASDCP::PCM::MXFWriter snd;
    std::wstring mcaSource;         // sound MXF whose channel labels are repeated in the CPL (first reel)
    ASDCP::JP2K::FrameBuffer picBuf;
    ASDCP::PCM::FrameBuffer sndBuf;
    ASDCP::PCM::AudioDescriptor adesc;
    bool picOpen = false;         // current reel's writers
    bool finished = false;
    bool haveDescriptor = false;  // picture descriptor taken from the first codestream
    ASDCP::JP2K::PictureDescriptor pd{};
    std::vector<Reel> reels;
    std::function<void(int, const std::string&, const std::string&, int64_t)> reelClosed;
    Bytes contentKey;                                   // one AES-128 key shared by every asset of the DCP
    std::unique_ptr<ASDCP::AESEncContext> picEnc, sndEnc;
    std::unique_ptr<ASDCP::HMACContext> picMac, sndMac;
    uint8_t cplId[16] = {}, pklId[16] = {}, cvId[16] = {}, amId[16] = {}, metaId[16] = {};
    std::string cplName, pklName;
    Reel& Current() { return reels.back(); }
};

DcpPackage::DcpPackage() : m_impl(new Impl) {}
DcpPackage::~DcpPackage() = default;

int DcpPackage::ReelCount() const { return (int)m_impl->reels.size(); }

std::vector<ContentKey> DcpPackage::Keys() const {
    std::vector<ContentKey> k;
    if (!m_settings.encrypt) return k;
    const int clear = m_settings.clearTracks;
    for (const Reel& r : m_impl->reels) {
        if (!(clear & 1)) k.push_back({"MDIK", Bytes(r.picKey, r.picKey + 16), m_impl->contentKey});
        if (r.sndBytes > 0 && !(clear & 2)) k.push_back({"MDAK", Bytes(r.sndKey, r.sndKey + 16), m_impl->contentKey});
        if (r.hasSub && !(clear & 4)) k.push_back({"MDSK", Bytes(r.subKey, r.subKey + 16), m_impl->contentKey});
        for (const CcTrack& c : r.cc) if (c.has && !(clear & 4)) k.push_back({"MDSK", Bytes(c.key, c.key + 16), m_impl->contentKey});
    }
    return k;
}

Bytes DcpPackage::CplId() const { return Bytes(m_impl->cplId, m_impl->cplId + 16); }
Bytes DcpPackage::ContentKeyValue() const { return m_impl->contentKey; }

static void NewReel(DcpPackage::Impl& im, int index, bool interop) {
    Reel r;
    NewUuid(r.picId);
    NewUuid(r.sndId);
    NewUuid(r.reelId);
    NewUuid(r.subId);
    NewUuid(r.fontId);
    NewUuid(r.picKey);
    NewUuid(r.markId);
    NewUuid(r.subRes);
    NewUuid(r.sndKey);
    NewUuid(r.subKey);
    r.subFile = "SUB_" + im.tag + std::to_string(index + 1) + "_" + Hex(r.subId).substr(0, 10) + (interop ? ".xml" : ".mxf");
    r.picFile = "PIC_" + im.tag + std::to_string(index + 1) + "_" + Hex(r.picId).substr(0, 10) + ".mxf";
    r.sndFile = "SND_" + im.tag + std::to_string(index + 1) + "_" + Hex(r.sndId).substr(0, 10) + ".mxf";
    im.reels.push_back(r);
}

namespace {
// Adds the MCA label sub-descriptors to the sound MXF that has just been opened (what asdcp-wrap and libdcp do).
bool WriteSoundLabels(ASDCP::PCM::MXFWriter& w, const std::string& labels, std::string& err) {
    // the descriptors keep a reference to this pointer until the file is finalised: it must outlive the writer
    static const ASDCP::Dictionary* dict = &ASDCP::DefaultSMPTEDict();
    ASDCP::MXF::WaveAudioDescriptor* wave = nullptr;
    w.OP1aHeader().GetMDObjectByType(dict->ul(ASDCP::MDD_WaveAudioDescriptor), reinterpret_cast<ASDCP::MXF::InterchangeObject**>(&wave));
    ASDCP::MXF::ASDCP_MCAConfigParser parser(dict);
    if (!wave || !parser.DecodeString(labels)) { err = tr("no se pueden etiquetar los canales de sonido (", "cannot label the sound channels (") + labels + ")"; return false; }
    wave->ChannelAssignment = dict->ul(ASDCP::MDD_DCAudioChannelCfg_4_WTF);   // Channel Configuration 4 plus MCA labels (RDD 52 10.3.1)
    for (ASDCP::MXF::InterchangeObject* o : parser) {
        w.OP1aHeader().AddChildObject(o);   // the header owns it from here
        wave->SubDescriptors.push_back(o->InstanceUID);
    }
    return true;
}
// The MCA label sub-descriptors of a sound MXF as the CPL extension of ISDCF Doc 4 (MCASubDescriptors, XML form of SMPTE ST 2001-1).
// Empty when the file has no labels.
std::string McaXml(const std::wstring& path) {
    ASDCP::PCM::MXFReader rd;
    if (path.empty() || ASDCP_FAILURE(rd.OpenRead(WideToUtf8(path)))) return {};
    const ASDCP::Dictionary& dict = ASDCP::DefaultSMPTEDict();
    auto hex = [](const byte_t* p, int n) {
        static const char* d = "0123456789abcdef";
        std::string s;
        for (int i = 0; i < n; ++i) { s += d[p[i] >> 4]; s += d[p[i] & 15]; }
        return s;
    };
    auto urn = [&](const Kumu::UUID& u) {
        const std::string h = hex(u.Value(), 16);
        return "urn:uuid:" + h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
    };
    std::string out;
    auto add = [&](ASDCP::MDD_t type, const char* element) {
        std::list<ASDCP::MXF::InterchangeObject*> list;
        rd.OP1aHeader().GetMDObjectsByType(dict.ul(type), list);
        std::vector<std::pair<ui32_t, std::string>> items;
        for (ASDCP::MXF::InterchangeObject* o : list) {
            const auto* l = static_cast<ASDCP::MXF::MCALabelSubDescriptor*>(o);
            const std::string ul = hex(l->MCALabelDictionaryID.Value(), 16);
            auto field = [](const char* name, const std::string& v) { return "              <r1:" + std::string(name) + ">" + XmlEscape(v) + "</r1:" + name + ">\n"; };
            std::string x = std::string("            <r0:") + element + ">\n";
            x += field("InstanceID", urn(Kumu::UUID(l->InstanceUID.Value())));
            x += field("MCALabelDictionaryID", "urn:smpte:ul:" + ul.substr(0, 8) + "." + ul.substr(8, 8) + "." + ul.substr(16, 8) + "." + ul.substr(24, 8));
            x += field("MCALinkID", urn(l->MCALinkID));
            x += field("MCATagSymbol", std::string(l->MCATagSymbol.c_str()));
            if (!l->MCATagName.empty()) x += field("MCATagName", std::string(l->MCATagName.const_get().c_str()));
            if (!l->MCAChannelID.empty()) x += field("MCAChannelID", std::to_string(l->MCAChannelID.const_get()));
            if (!l->RFC5646SpokenLanguage.empty()) x += field("RFC5646SpokenLanguage", std::string(l->RFC5646SpokenLanguage.const_get().c_str()));
            if (type == ASDCP::MDD_AudioChannelLabelSubDescriptor) {
                const auto* c = static_cast<ASDCP::MXF::AudioChannelLabelSubDescriptor*>(o);
                if (!c->SoundfieldGroupLinkID.empty()) x += field("SoundfieldGroupLinkID", urn(c->SoundfieldGroupLinkID.const_get()));
            }
            x += std::string("            </r0:") + element + ">\n";
            items.push_back({l->MCAChannelID.empty() ? 0u : l->MCAChannelID.const_get(), x});
        }
        std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& it : items) out += it.second;
    };
    add(ASDCP::MDD_SoundfieldGroupLabelSubDescriptor, "SoundfieldGroupLabelSubDescriptor");
    add(ASDCP::MDD_AudioChannelLabelSubDescriptor, "AudioChannelLabelSubDescriptor");
    if (out.empty()) return {};
    return "          <mca:MCASubDescriptors xmlns:mca=\"http://isdcf.com/ns/cplmd/mca\" xmlns:r0=\"http://www.smpte-ra.org/reg/395/2014/13/1/aaf\" "
           "xmlns:r1=\"http://www.smpte-ra.org/reg/335/2012\">\n" + out + "          </mca:MCASubDescriptors>\n";
}
} // namespace

bool DcpPackage::Begin(const DcpSettings& s, std::string& err) {
    m_settings = s;
    if (!CreateDirectoryW(s.folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        err = tr("no se puede crear la carpeta ", "cannot create folder ") + WideToUtf8(s.folder);
        return false;
    }
    Impl& im = *m_impl;
    im.stereo = s.stereo;
    NewUuid(im.cplId);
    NewUuid(im.pklId);
    NewUuid(im.cvId);
    NewUuid(im.amId);
    NewUuid(im.metaId);
    if (s.encrypt) {
        if (s.interop) m_settings.clearTracks |= 4;   // Interop subtitle files are XML and cannot be encrypted
        // a version file takes the key of its original, so one KDM for it opens both the referenced tracks and its own
        im.contentKey = s.contentKey.size() == 16 ? s.contentKey : RandomBytes(16);
    }
    im.tag.clear();
    if (s.filesByTitle) {   // plain ASCII only: some servers reject anything else in file names
        for (char c : s.title)
            if (im.tag.size() < 48) im.tag += isalnum((unsigned char)c) || c == '-' ? c : '_';
        im.tag += '_';
    }
    im.cplName = "CPL_" + im.tag + Hex(im.cplId).substr(0, 12) + ".xml";
    im.pklName = "PKL_" + im.tag + Hex(im.pklId).substr(0, 12) + ".xml";
    NewReel(im, 0, m_settings.interop);
    return true;
}

// Closes the writers of the current reel and records the sizes and digests of its files.
static bool CloseReel(DcpPackage::Impl& im, const std::wstring& folder, std::string& err) {
    Reel& r = im.Current();
    const bool hadSound = r.sndOpen;
    if (im.picOpen && ASDCP_FAILURE(im.stereo ? im.picS.Finalize() : im.pic.Finalize())) { err = tr("no se puede finalizar el MXF de imagen", "cannot finalize picture MXF"); return false; }
    if (hadSound && ASDCP_FAILURE(im.snd.Finalize())) { err = tr("no se puede finalizar el MXF de sonido", "cannot finalize sound MXF"); return false; }
    im.picOpen = false;
    r.sndOpen = false;
    for (auto [file, final] : {std::pair<std::string*, std::string*>{&r.picFile, &r.picFinal}, {&r.sndFile, &r.sndFinal}}) {
        if (final->empty()) continue;
        if (!MoveFileExW((folder + L"\\" + Utf8ToWide(*file)).c_str(), (folder + L"\\" + Utf8ToWide(*final)).c_str(), MOVEFILE_REPLACE_EXISTING)) {
            err = tr("no se puede renombrar el MXF reanudado", "cannot rename the resumed MXF");
            return false;
        }
        *file = *final;
        final->clear();
    }
    r.picHash = Sha1Base64File(folder + L"\\" + Utf8ToWide(r.picFile), r.picBytes);
    if (hadSound) r.sndHash = Sha1Base64File(folder + L"\\" + Utf8ToWide(r.sndFile), r.sndBytes);
    if (im.reelClosed && !r.resumed) im.reelClosed((int)(&r - &im.reels[0]), r.picFile, hadSound ? r.sndFile : std::string(), r.frames);
    return true;
}

bool DcpPackage::Suspend(std::string& picFile, std::string& sndFile, int64_t& frames, std::string& err) {
    Impl& im = *m_impl;
    frames = 0;
    if (!im.picOpen) return true;
    Reel& r = im.Current();
    if (ASDCP_FAILURE(im.stereo ? im.picS.Finalize() : im.pic.Finalize())) { err = tr("no se puede finalizar el MXF de imagen", "cannot finalize picture MXF"); return false; }
    im.picOpen = false;
    if (r.sndOpen) {
        if (ASDCP_FAILURE(im.snd.Finalize())) { err = tr("no se puede finalizar el MXF de sonido", "cannot finalize sound MXF"); return false; }
        r.sndOpen = false;
        sndFile = r.sndFile;
    }
    picFile = r.picFile;
    frames = r.frames;
    return true;
}

bool DcpPackage::Resume(const std::wstring& pic, const std::wstring& snd, int64_t frames, std::string& err,
                        const std::function<bool(int64_t)>& go) {
    const std::string bad = tr("no se puede leer el progreso guardado", "the saved progress cannot be read");
    Impl& im = *m_impl;
    const bool is3d = im.stereo;
    const int eyes = is3d ? 2 : 1;
    const int hz = m_settings.soundRate == 96000 ? 96000 : 48000;
    const uint64_t soundBytes = (uint64_t)(hz / m_settings.frameRate) * (uint64_t)std::clamp(m_settings.soundChannels, 2, 16) * 3;
    if (frames <= 0 || frames > 0x7fffffff / 2) { err = bad; return false; }

    // ---- picture: where the frames kept are, from the index of the file or, without one, frame by frame ----
    TrackFile picture;
    uint64_t picStart = 0;
    if (!picture.Open(pic) || !picture.FindEssence(0x15, picStart)) { err = bad; return false; }
    std::vector<ui64_t> offsets;
    offsets.reserve((size_t)frames);
    {
        ASDCP::JP2K::MXFReader mono;
        ASDCP::JP2K::MXFSReader stereo;
        if (ASDCP_SUCCESS(is3d ? stereo.OpenRead(WideToUtf8(pic)) : mono.OpenRead(WideToUtf8(pic)))) {
            for (int64_t i = 0; i < frames; ++i) {
                Kumu::fpos_t at = 0;
                i8_t temporal = 0, key = 0;
                const ASDCP::Result_t r = is3d ? stereo.LocateFrame((uint32_t)i, at, temporal, key) : mono.LocateFrame((uint32_t)i, at, temporal, key);
                if (ASDCP_FAILURE(r) || (uint64_t)at < picStart || (i ? (uint64_t)at - picStart <= offsets.back() : (uint64_t)at != picStart)) break;
                offsets.push_back((uint64_t)at - picStart);
            }
        }
    }
    uint64_t picEnd = 0;
    Klv k;
    if ((int64_t)offsets.size() == frames) {
        picEnd = offsets.back();
        for (int eye = 0; eye < eyes; ++eye) {
            if (!picture.Packet(picStart + picEnd, k) || !k.Essence(0x15)) { offsets.clear(); break; }
            picEnd += k.size;
        }
    } else offsets.clear();
    if (offsets.empty()) {   // the run that was writing it did not close it: walk over the frames that are there
        picEnd = 0;
        for (int64_t i = 0; i < frames * eyes; ++i) {
            if (i % eyes == 0) {
                if (go && !go(i / eyes)) { err.clear(); return false; }
                offsets.push_back(picEnd);
            }
            if (!picture.Packet(picStart + picEnd, k) || !k.Essence(0x15)) { err = bad; return false; }
            picEnd += k.size;
        }
    }
    // the stream properties are those of the first frame kept
    if (!picture.Packet(picStart, k) || k.size - k.value > (8u << 20) || (im.picBuf.Capacity() < k.size - k.value && ASDCP_FAILURE(im.picBuf.Capacity((uint32_t)(k.size - k.value))))
        || !picture.Read(picStart + k.value, im.picBuf.Data(), (uint32_t)(k.size - k.value))) { err = bad; return false; }
    im.picBuf.Size((uint32_t)(k.size - k.value));
    if (!DescribePicture(err)) return false;

    // ---- sound: every frame has the same size ----
    TrackFile sound;
    uint64_t sndStart = 0, sndEnd = 0;
    if (!snd.empty()) {
        if (!sound.Open(snd) || !sound.FindEssence(0x16, sndStart) || !sound.Packet(sndStart, k) || k.size - k.value != soundBytes) { err = bad; return false; }
        const uint64_t one = k.size;
        sndEnd = one * (uint64_t)frames;
        if (!sound.Packet(sndStart + sndEnd - one, k) || !k.Essence(0x16) || k.size != one) { err = bad; return false; }
    }

    // ---- everything is there: cut what follows the frames kept and go on writing in the same files ----
    if (!picture.Cut(picStart + picEnd) || (!snd.empty() && !sound.Cut(sndStart + sndEnd))) { err = bad; return false; }
    picture.Close();
    sound.Close();
    if (!StartReelIfFull(err)) return false;
    Reel& cur = im.Current();
    const auto nameOf = [](const std::wstring& path) { return WideToUtf8(path.substr(path.find_last_of(L"\\/") + 1)); };
    cur.picFinal = cur.picFile;   // they take their names when the reel is closed
    cur.picFile = nameOf(pic);
    if (!OpenPicture(err, true)) return false;
    const ASDCP::Result_t rp = is3d ? im.picS.Continue(picStart, offsets.data(), (uint32_t)frames, picEnd)
                                    : im.pic.Continue(picStart, offsets.data(), (uint32_t)frames, picEnd);
    if (ASDCP_FAILURE(rp)) { err = bad; return false; }
    if (!snd.empty()) {
        cur.sndFinal = cur.sndFile;
        cur.sndFile = nameOf(snd);
        if (!OpenSound(err, true)) return false;
        if (ASDCP_FAILURE(im.snd.Continue(sndStart, (uint32_t)frames, sndEnd))) { err = bad; return false; }
    }
    cur.frames = frames;
    m_framesWritten += frames;
    return true;
}

void DcpPackage::SetReelClosedCallback(std::function<void(int, const std::string&, const std::string&, int64_t)> cb) { m_impl->reelClosed = std::move(cb); }

int64_t DcpPackage::ReelStart(int64_t k) const {
    if (!m_settings.reelStarts.empty()) return k <= 0 ? 0 : (k - 1 < (int64_t)m_settings.reelStarts.size() ? m_settings.reelStarts[(size_t)k - 1] : m_settings.totalFrames);
    return m_settings.reelFrames > 0 ? k * m_settings.reelFrames : 0;
}

int64_t DcpPackage::ReelLength(int64_t k) const {
    const int64_t reels = m_settings.reelStarts.empty() ? (m_settings.reelFrames > 0 ? (m_settings.totalFrames + m_settings.reelFrames - 1) / m_settings.reelFrames : 1)
                                                         : (int64_t)m_settings.reelStarts.size() + 1;
    const int64_t end = k + 1 >= reels ? m_settings.totalFrames : ReelStart(k + 1);
    return std::max<int64_t>(1, end - ReelStart(k));
}

// Start the next reel when the current one is full (also right after reels taken over from an earlier run).
bool DcpPackage::StartReelIfFull(std::string& err) {
    Impl& im = *m_impl;
    if (im.eye == 0 && (m_settings.reelFrames > 0 || !m_settings.reelStarts.empty()) && im.Current().frames >= ReelLength((int64_t)im.reels.size() - 1) &&
        (int64_t)im.reels.size() <= (int64_t)m_settings.reelStarts.size() + (m_settings.reelStarts.empty() ? 1000000 : 0)) {
        if (!CloseReel(im, m_settings.folder, err)) return false;
        NewReel(im, (int)im.reels.size(), m_settings.interop);
    }
    return true;
}

// Stream properties come from the first codestream (SIZ / COD / QCD markers).
bool DcpPackage::DescribePicture(std::string& err) {
    Impl& im = *m_impl;
    if (ASDCP_FAILURE(ASDCP::JP2K::ParseMetadataIntoDesc(im.picBuf, im.pd))) { err = tr("falló el análisis del codestream", "codestream parse failed"); return false; }
    im.pd.EditRate = ASDCP::Rational(m_settings.frameRate, 1);
    im.pd.SampleRate = ASDCP::Rational(m_settings.frameRate, 1);
    im.pd.StoredWidth = m_settings.canvasWidth;
    im.pd.StoredHeight = m_settings.canvasHeight;
    im.haveDescriptor = true;
    return true;
}

bool DcpPackage::OpenPicture(std::string& err, bool keep) {
    Impl& im = *m_impl;
    Reel& cur = im.Current();
    im.pd.ContainerDuration = (uint32_t)ReelLength((int64_t)im.reels.size() - 1);
    ASDCP::WriterInfo wi;
    wi.LabelSetType = m_settings.interop ? ASDCP::LS_MXF_INTEROP : ASDCP::LS_MXF_SMPTE;
    wi.ProductVersion = "1.0.0";
    wi.CompanyName = "WinDCP";
    wi.ProductName = "WinDCP";
    std::memcpy(wi.AssetUUID, cur.picId, 16);
    NewUuid(reinterpret_cast<uint8_t*>(wi.ContextID));
    if (m_settings.encrypt && !(m_settings.clearTracks & 1)) {
        wi.EncryptedEssence = true;
        wi.UsesHMAC = true;
        std::memcpy(wi.CryptographicKeyID, cur.picKey, 16);
        im.picEnc.reset(new ASDCP::AESEncContext);
        im.picMac.reset(new ASDCP::HMACContext);
        const Bytes iv = RandomBytes(16);
        if (ASDCP_FAILURE(im.picEnc->InitKey(im.contentKey.data())) || ASDCP_FAILURE(im.picEnc->SetIVec(iv.data())) ||
            ASDCP_FAILURE(im.picMac->InitKey(im.contentKey.data(), wi.LabelSetType))) {
            err = tr("no se puede inicializar el cifrado de imagen", "cannot initialise the picture encryption");
            return false;
        }
    } else {
        im.picEnc.reset();
        im.picMac.reset();
    }
    const std::string path = WideToUtf8(m_settings.folder) + "\\" + cur.picFile;
    ASDCP::Result_t r = im.stereo ? im.picS.OpenWrite(path, wi, im.pd, 16384, keep) : im.pic.OpenWrite(path, wi, im.pd, 16384, keep);
    if (ASDCP_FAILURE(r)) { err = std::string(tr("no se puede abrir el MXF de imagen: ", "cannot open picture MXF: ")) + (const char*)r; return false; }
    im.picOpen = true;
    return true;
}

bool DcpPackage::WritePicture(const std::vector<uint8_t>& cs, std::string& err) {
    Impl& im = *m_impl;
    if (cs.empty()) { err = tr("codestream vacío", "empty codestream"); return false; }

    if (!StartReelIfFull(err)) return false;

    if (im.picBuf.Capacity() < cs.size()) {
        if (ASDCP_FAILURE(im.picBuf.Capacity((uint32_t)cs.size()))) { err = tr("búfer de imagen", "picture buffer"); return false; }
    }
    std::memcpy(im.picBuf.Data(), cs.data(), cs.size());
    im.picBuf.Size((uint32_t)cs.size());

    if (!im.haveDescriptor && !DescribePicture(err)) return false;

    if (!im.picOpen && !OpenPicture(err, false)) return false;
    ASDCP::Result_t r = im.stereo ? im.picS.WriteFrame(im.picBuf, im.eye == 0 ? ASDCP::JP2K::SP_LEFT : ASDCP::JP2K::SP_RIGHT, im.picEnc.get(), im.picMac.get())
                                  : im.pic.WriteFrame(im.picBuf, im.picEnc.get(), im.picMac.get());
    if (ASDCP_FAILURE(r)) { err = std::string(tr("falló la escritura de imagen: ", "picture write failed: ")) + (const char*)r; return false; }
    if (im.stereo && im.eye == 0) { im.eye = 1; return true; }   // the frame counts once both eyes are in
    im.eye = 0;
    im.Current().frames++;
    ++m_framesWritten;
    return true;
}

// The <MainSoundConfiguration> of the CPL: the soundfield and what every channel of the file holds.
std::string DcpPackage::SoundConfiguration() const {
    const bool seven = m_settings.signLanguage.empty() ? m_settings.soundChannels >= 12 : m_settings.sevenOne;
    std::string r = seven ? "71/L,R,C,LFE,Lss,Rss" : "51/L,R,C,LFE,Ls,Rs";
    if (!m_settings.signLanguage.empty())   // 16 channels, the sign language video is the 15th
        return r + "," + (m_settings.soundHi ? "HI" : "-") + "," + (m_settings.soundVi ? "VIN" : "-") + (seven ? ",-,-,Lrs,Rrs,-,-,SLVS,-" : ",-,-,-,-,-,-,SLVS,-");
    if (seven) r += std::string(",") + (m_settings.soundHi ? "HI" : "-") + "," + (m_settings.soundVi ? "VIN" : "-") + ",-,-,Lrs,Rrs,-,-,-,-";
    else if (m_settings.soundChannels >= 8) r += std::string(",") + (m_settings.soundHi ? "HI" : "-") + "," + (m_settings.soundVi ? "VIN" : "-");
    return r;
}

// The same in the syntax of the MXF channel labels.
std::string DcpPackage::SoundLabelString() const {
    const std::string hi = m_settings.soundHi ? "HI" : "-", vi = m_settings.soundVi ? "VIN" : "-";
    if (!m_settings.signLanguage.empty())
        return m_settings.soundChannels >= 12 && m_settings.sevenOne ? "71(L,R,C,LFE,Lss,Rss," + hi + "," + vi + ",-,-,Lrs,Rrs),-,-,SLVS,-"
                                                                     : "51(L,R,C,LFE,Ls,Rs)," + hi + "," + vi + ",-,-,-,-,-,-,SLVS,-";
    if (m_settings.soundChannels >= 12) return "71(L,R,C,LFE,Lss,Rss," + hi + "," + vi + ",-,-,Lrs,Rrs)";
    std::string r = "51(L,R,C,LFE,Ls,Rs)";
    if (m_settings.soundHi) r += ",HI";
    else if (m_settings.soundVi) r += ",-";
    if (m_settings.soundVi) r += ",VIN";
    return r;
}

bool DcpPackage::OpenSound(std::string& err, bool keep) {
    Impl& im = *m_impl;
    const int rate = m_settings.frameRate;
    const int hz = m_settings.soundRate == 96000 ? 96000 : 48000;
    Reel& cur = im.Current();
    im.adesc.EditRate = ASDCP::Rational(rate, 1);
    im.adesc.AudioSamplingRate = ASDCP::Rational(hz, 1);
    im.adesc.Locked = 1;
    const int nch = std::clamp(m_settings.soundChannels, 2, 16);
    im.adesc.ChannelCount = nch;
    im.adesc.QuantizationBits = 24;
    im.adesc.BlockAlign = nch * 3;
    im.adesc.AvgBps = hz * nch * 3;
    im.adesc.LinkedTrackID = 2;
    im.adesc.ContainerDuration = (uint32_t)ReelLength((int64_t)im.reels.size() - 1);
    // SMPTE packages label every channel (MCA, ST 377-4); Interop keeps the plain channel configuration
    im.adesc.ChannelFormat = m_settings.interop ? (nch >= 12 ? ASDCP::PCM::CF_CFG_5 : ASDCP::PCM::CF_CFG_1) : ASDCP::PCM::CF_NONE;
    im.sndBuf.Capacity(ASDCP::PCM::CalcFrameBufferSize(im.adesc));

    ASDCP::WriterInfo wi;
    wi.LabelSetType = m_settings.interop ? ASDCP::LS_MXF_INTEROP : ASDCP::LS_MXF_SMPTE;
    wi.ProductVersion = "1.0.0";
    wi.CompanyName = "WinDCP";
    wi.ProductName = "WinDCP";
    std::memcpy(wi.AssetUUID, cur.sndId, 16);
    NewUuid(reinterpret_cast<uint8_t*>(wi.ContextID));
    if (m_settings.encrypt && !(m_settings.clearTracks & 2)) {
        wi.EncryptedEssence = true;
        wi.UsesHMAC = true;
        std::memcpy(wi.CryptographicKeyID, cur.sndKey, 16);
        im.sndEnc.reset(new ASDCP::AESEncContext);
        im.sndMac.reset(new ASDCP::HMACContext);
        const Bytes iv = RandomBytes(16);
        if (ASDCP_FAILURE(im.sndEnc->InitKey(im.contentKey.data())) || ASDCP_FAILURE(im.sndEnc->SetIVec(iv.data())) ||
            ASDCP_FAILURE(im.sndMac->InitKey(im.contentKey.data(), wi.LabelSetType))) {
            err = tr("no se puede inicializar el cifrado de sonido", "cannot initialise the sound encryption");
            return false;
        }
    } else {
        im.sndEnc.reset();
        im.sndMac.reset();
    }
    const std::string path = WideToUtf8(m_settings.folder) + "\\" + cur.sndFile;
    ASDCP::Result_t r = im.snd.OpenWrite(path, wi, im.adesc, 16384, keep);
    if (ASDCP_FAILURE(r)) { err = std::string(tr("no se puede abrir el MXF de sonido: ", "cannot open sound MXF: ")) + (const char*)r; return false; }
    if (!m_settings.interop && !m_settings.noMca && nch >= 6 && !WriteSoundLabels(im.snd, SoundLabelString(), err)) return false;
    cur.sndOpen = true;
    if (im.mcaSource.empty()) im.mcaSource = m_settings.folder + L"\\" + Utf8ToWide(cur.sndFinal.empty() ? cur.sndFile : cur.sndFinal);
    return true;
}

bool DcpPackage::WriteSound(const int32_t* samples, size_t frames, std::string& err) {
    Impl& im = *m_impl;
    const int rate = m_settings.frameRate;
    const int hz = m_settings.soundRate == 96000 ? 96000 : 48000;
    const size_t spf = (size_t)(hz / rate);   // an integer for 24, 25, 30, 48, 50 and 60 fps
    if (!im.Current().sndOpen && !OpenSound(err, false)) return false;

    // Pack each sample as 24-bit little-endian PCM (the top 24 bits of the S32 value).
    const size_t nch = (size_t)std::clamp(m_settings.soundChannels, 2, 16);
    const size_t frameBytes = spf * nch * 3;
    if (im.sndBuf.Capacity() < frameBytes) im.sndBuf.Capacity((uint32_t)frameBytes);
    for (size_t f = 0; f < frames; ++f) {
        uint8_t* out = im.sndBuf.Data();
        const int32_t* in = samples + f * spf * nch;
        for (size_t i = 0; i < spf * nch; ++i) {
            const uint32_t v = (uint32_t)in[i];
            out[i * 3 + 0] = (uint8_t)(v >> 8);
            out[i * 3 + 1] = (uint8_t)(v >> 16);
            out[i * 3 + 2] = (uint8_t)(v >> 24);
        }
        im.sndBuf.Size((uint32_t)frameBytes);
        ASDCP::Result_t r = im.snd.WriteFrame(im.sndBuf, im.sndEnc.get(), im.sndMac.get());
        if (ASDCP_FAILURE(r)) { err = std::string(tr("falló la escritura de sonido: ", "sound write failed: ")) + (const char*)r; return false; }
    }
    return true;
}

bool DcpPackage::AddExistingReel(const std::wstring& pic, const std::wstring& snd, const std::wstring& sub, std::string& err, int refMask) {
    Impl& im = *m_impl;
    if (im.finished) { err = tr("el paquete ya está terminado", "the package is already finished"); return false; }
    if (!(im.reels.size() == 1 && im.reels[0].frames == 0 && im.reels[0].picBytes == 0)) NewReel(im, (int)im.reels.size(), m_settings.interop);
    Reel& r = im.Current();
    r.resumed = (refMask & 8) != 0;
    const std::wstring dir = m_settings.folder;
    auto copyIn = [&](const std::wstring& from, const std::string& to, bool ref) {
        if (ref) return true;
        if (_wcsicmp(from.c_str(), (dir + L"\\" + Utf8ToWide(to)).c_str()) == 0) return true;   // already in place (resuming)
        if (!CopyFileW(from.c_str(), (dir + L"\\" + Utf8ToWide(to)).c_str(), FALSE)) { err = tr("no se puede copiar ", "cannot copy ") + WideToUtf8(from); return false; }
        return true;
    };
    auto keyOf = [&](const ASDCP::WriterInfo& wi, uint8_t* dst) {
        if (!wi.EncryptedEssence) return;
        std::memcpy(dst, wi.CryptographicKeyID, 16);
        m_settings.encrypt = true;
    };
    {
        ASDCP::JP2K::PictureDescriptor pd{};
        ASDCP::WriterInfo wi;
        {
            ASDCP::EssenceType_t et = ASDCP::ESS_UNKNOWN;
            ASDCP::EssenceType(WideToUtf8(pic), et);
            bool ok;
            if (et == ASDCP::ESS_JPEG_2000_S) {
                ASDCP::JP2K::MXFSReader rd;
                ok = ASDCP_SUCCESS(rd.OpenRead(WideToUtf8(pic))) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd)) && ASDCP_SUCCESS(rd.FillWriterInfo(wi));
                m_settings.stereo = true;
                im.stereo = true;
            } else if (et == ASDCP::ESS_MPEG2_VES) {   // Interop only
                ASDCP::MPEG2::MXFReader rd;
                ASDCP::MPEG2::VideoDescriptor vd{};
                ok = m_settings.interop && ASDCP_SUCCESS(rd.OpenRead(WideToUtf8(pic))) && ASDCP_SUCCESS(rd.FillVideoDescriptor(vd)) && ASDCP_SUCCESS(rd.FillWriterInfo(wi));
                pd.EditRate = vd.EditRate;
                pd.StoredWidth = vd.StoredWidth;
                pd.StoredHeight = 1080;
                pd.ContainerDuration = vd.ContainerDuration;
            } else {
                ASDCP::JP2K::MXFReader rd;
                ok = ASDCP_SUCCESS(rd.OpenRead(WideToUtf8(pic))) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd)) && ASDCP_SUCCESS(rd.FillWriterInfo(wi));
            }
            if (!ok) { err = tr("no es un MXF de imagen legible: ", "not a readable picture MXF: ") + WideToUtf8(pic); return false; }
        }
        if ((wi.LabelSetType == ASDCP::LS_MXF_INTEROP) != m_settings.interop)
            { err = std::string(tr("el MXF de imagen es ", "the picture MXF is ")) + (m_settings.interop ? tr("SMPTE pero el paquete es Interop", "SMPTE but the package is Interop") : tr("Interop pero el paquete es SMPTE", "Interop but the package is SMPTE")); return false; }
        std::memcpy(r.picId, wi.AssetUUID, 16);
        keyOf(wi, r.picKey);
        r.frames = pd.ContainerDuration;
        if (refMask & 8) {
            // resuming: the settings of the package are already right
        } else if (im.reels.size() == 1 || m_settings.frameRate == 0 || m_settings.canvasWidth == 0) {
            m_settings.frameRate = (int)pd.EditRate.Numerator;
            m_settings.canvasWidth = (int)pd.StoredWidth;
            m_settings.canvasHeight = (int)pd.StoredHeight;
            m_settings.is4k = pd.StoredWidth > 2048;
        } else if ((int)pd.EditRate.Numerator != m_settings.frameRate) {
            err = tr("las bobinas tienen distintas cadencias", "the reels have different frame rates");
            return false;
        }
        r.picFile = "PIC_" + im.tag + std::to_string(im.reels.size()) + "_" + Hex(r.picId).substr(0, 10) + ".mxf";
        const bool refPic = (refMask & 1) != 0;
        if (!copyIn(pic, r.picFile, refPic)) return false;
        if (refPic) {
            r.picExt = true;
            r.picHash = Sha1Base64File(pic, r.picBytes);
            if (r.picHash.empty()) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(pic); return false; }
        }
        if (!(refMask & 8)) {
            if (im.reels.size() > 1) m_settings.reelStarts.push_back(m_settings.totalFrames);
            m_settings.totalFrames += r.frames;
        }
    }
    if (!snd.empty()) {
        ASDCP::PCM::MXFReader rd;
        ASDCP::PCM::AudioDescriptor ad{};
        ASDCP::WriterInfo wi;
        if (ASDCP_FAILURE(rd.OpenRead(WideToUtf8(snd))) || ASDCP_FAILURE(rd.FillAudioDescriptor(ad)) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) {
            err = tr("no es un MXF de sonido legible: ", "not a readable sound MXF: ") + WideToUtf8(snd);
            return false;
        }
        std::memcpy(r.sndId, wi.AssetUUID, 16);
        keyOf(wi, r.sndKey);
        m_settings.soundChannels = (int)ad.ChannelCount;
        const int hz = (int)ad.AudioSamplingRate.Numerator;
        if (im.reels.size() > 1 && hz != m_settings.soundRate) { err = tr("las bobinas tienen distintas frecuencias de muestreo", "the reels have different sample rates"); return false; }
        m_settings.soundRate = hz;
        r.sndFile = "SND_" + im.tag + std::to_string(im.reels.size()) + "_" + Hex(r.sndId).substr(0, 10) + ".mxf";
        const bool refSnd = (refMask & 2) != 0;
        if (!copyIn(snd, r.sndFile, refSnd)) return false;
        if (im.mcaSource.empty()) im.mcaSource = refSnd ? snd : m_settings.folder + L"\\" + Utf8ToWide(r.sndFile);
        r.sndBytes = 0;   // hashed by Finish
        if (refSnd) {
            r.sndExt = true;
            r.sndHash = Sha1Base64File(snd, r.sndBytes);
            if (r.sndHash.empty()) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(snd); return false; }
        }
    }
    if (!sub.empty()) {
        if (m_settings.interop) { err = tr("desde la herramienta de ensamblado no se pueden añadir XML de subtítulos Interop; use el estándar SMPTE", "Interop subtitle XML files cannot be added from the assemble tool; use the SMPTE standard"); return false; }
        ASDCP::TimedText::MXFReader rd;
        ASDCP::TimedText::TimedTextDescriptor td;
        ASDCP::WriterInfo wi;
        if (ASDCP_FAILURE(rd.OpenRead(WideToUtf8(sub))) || ASDCP_FAILURE(rd.FillTimedTextDescriptor(td)) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) {
            err = tr("no es un MXF de subtítulos legible: ", "not a readable subtitle MXF: ") + WideToUtf8(sub);
            return false;
        }
        std::memcpy(r.subId, wi.AssetUUID, 16);
        std::memcpy(r.subRes, td.AssetID, 16);
        keyOf(wi, r.subKey);
        r.subFile = "SUB_" + im.tag + std::to_string(im.reels.size()) + "_" + Hex(r.subId).substr(0, 10) + ".mxf";
        const bool refSub = (refMask & 4) != 0;
        if (!copyIn(sub, r.subFile, refSub)) return false;
        r.hasSub = true;
        if (refSub) {
            r.subExt = true;
            r.subHash = Sha1Base64File(sub, r.subBytes);
        } else {
            r.subHash = Sha1Base64File(dir + L"\\" + Utf8ToWide(r.subFile), r.subBytes);
        }
    }
    return true;
}

bool DcpPackage::AttachSubtitle(int index, const std::wstring& path, std::string& err) {
    Impl& im = *m_impl;
    if (index < 0 || index >= (int)im.reels.size()) { err = tr("no hay bobina ", "no reel ") + std::to_string(index + 1); return false; }
    Reel& r = im.reels[(size_t)index];
    const std::wstring dir = m_settings.folder;
    if (m_settings.interop) {
        std::ifstream f(path, std::ios::binary);
        std::string xml((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (xml.empty()) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(path); return false; }
        r.subFile = "SUB_" + im.tag + std::to_string(index + 1) + "_" + Hex(r.subId).substr(0, 10) + ".xml";
        {   // copied byte for byte: the file brings its own XML declaration
            std::ofstream out(dir + L"\\" + Utf8ToWide(r.subFile), std::ios::binary | std::ios::trunc);
            out.write(xml.data(), (std::streamsize)xml.size());
            if (!out.good()) { err = tr("no se puede escribir ", "cannot write ") + r.subFile; return false; }
        }
        // the font next to the XML (LoadFont URI)
        const size_t u = xml.find("URI=\"");
        if (u != std::string::npos) {
            const size_t e2 = xml.find('"', u + 5);
            const std::string fontName = xml.substr(u + 5, e2 - u - 5);
            std::wstring folder = path.substr(0, path.find_last_of(L"\\/") + 1);
            const std::wstring src = folder + Utf8ToWide(fontName);
            if (GetFileAttributesW(src.c_str()) != INVALID_FILE_ATTRIBUTES) {
                r.fontFile = fontName;
                if (!CopyFileW(src.c_str(), (dir + L"\\" + Utf8ToWide(fontName)).c_str(), FALSE)) { err = tr("no se puede copiar la fuente ", "cannot copy the font ") + fontName; return false; }
                r.fontHash = Sha1Base64File(dir + L"\\" + Utf8ToWide(fontName), r.fontBytes);
            }
        }
        r.hasSub = true;
        r.subHash = Sha1Base64File(dir + L"\\" + Utf8ToWide(r.subFile), r.subBytes);
        return true;
    }
    ASDCP::TimedText::MXFReader rd;
    ASDCP::TimedText::TimedTextDescriptor td;
    ASDCP::WriterInfo wi;
    if (ASDCP_FAILURE(rd.OpenRead(WideToUtf8(path))) || ASDCP_FAILURE(rd.FillTimedTextDescriptor(td)) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) {
        err = tr("no es un MXF de subtítulos legible: ", "not a readable subtitle MXF: ") + WideToUtf8(path);
        return false;
    }
    if (wi.EncryptedEssence) { err = tr("no se puede adjuntar un MXF de subtítulos cifrado", "an encrypted subtitle MXF cannot be attached"); return false; }
    std::memcpy(r.subId, wi.AssetUUID, 16);
    std::memcpy(r.subRes, td.AssetID, 16);
    r.subFile = "SUB_" + im.tag + std::to_string(index + 1) + "_" + Hex(r.subId).substr(0, 10) + ".mxf";
    if (!CopyFileW(path.c_str(), (dir + L"\\" + Utf8ToWide(r.subFile)).c_str(), FALSE)) { err = tr("no se puede copiar ", "cannot copy ") + WideToUtf8(path); return false; }
    r.hasSub = true;
    r.subHash = Sha1Base64File(dir + L"\\" + Utf8ToWide(r.subFile), r.subBytes);
    return true;
}

bool DcpPackage::AttachSubtitleXml(int index, const std::string& xml, const uint8_t xmlResourceId[16], const std::vector<SubResource>& resources, std::string& err) {
    Impl& im = *m_impl;
    if (m_settings.interop) { err = tr("solo subtítulos SMPTE", "SMPTE subtitles only"); return false; }
    if (index < 0 || index >= (int)im.reels.size()) { err = tr("no hay bobina ", "no reel ") + std::to_string(index + 1); return false; }
    Reel& r = im.reels[(size_t)index];
    const std::wstring dir = m_settings.folder;
    std::memcpy(r.subRes, xmlResourceId, 16);
    ASDCP::TimedText::MXFWriter tw;
    ASDCP::TimedText::TimedTextDescriptor td;
    td.EditRate = ASDCP::Rational(m_settings.frameRate, 1);
    td.ContainerDuration = (uint32_t)r.frames;
    std::memcpy(td.AssetID, r.subRes, 16);
    td.NamespaceName = "http://www.smpte-ra.org/schemas/428-7/2010/DCST";
    for (const SubResource& sr : resources) {
        ASDCP::TimedText::TimedTextResourceDescriptor rd;
        std::memcpy(rd.ResourceID, sr.id, 16);
        rd.Type = (ASDCP::TimedText::MIMEType_t)sr.type;
        td.ResourceList.push_back(rd);
    }
    ASDCP::WriterInfo wi;
    wi.LabelSetType = ASDCP::LS_MXF_SMPTE;
    wi.ProductVersion = "1.0.0";
    wi.CompanyName = "WinDCP";
    wi.ProductName = "WinDCP";
    std::memcpy(wi.AssetUUID, r.subId, 16);
    NewUuid(reinterpret_cast<uint8_t*>(wi.ContextID));
    std::unique_ptr<ASDCP::AESEncContext> subEnc;
    std::unique_ptr<ASDCP::HMACContext> subMac;
    if (m_settings.encrypt && !(m_settings.clearTracks & 4)) {
        wi.EncryptedEssence = true;
        wi.UsesHMAC = true;
        std::memcpy(wi.CryptographicKeyID, r.subKey, 16);
        subEnc.reset(new ASDCP::AESEncContext);
        subMac.reset(new ASDCP::HMACContext);
        const Bytes iv = RandomBytes(16);
        if (ASDCP_FAILURE(subEnc->InitKey(im.contentKey.data())) || ASDCP_FAILURE(subEnc->SetIVec(iv.data())) ||
            ASDCP_FAILURE(subMac->InitKey(im.contentKey.data(), wi.LabelSetType))) {
            err = tr("no se puede inicializar el cifrado de subtítulos", "cannot initialise the subtitle encryption");
            return false;
        }
    }
    r.subFile = "SUB_" + im.tag + std::to_string(index + 1) + "_" + Hex(r.subId).substr(0, 10) + ".mxf";
    const std::string path = WideToUtf8(dir) + "\\" + r.subFile;
    if (ASDCP_FAILURE(tw.OpenWrite(path, wi, td))) { err = tr("no se puede abrir el MXF de subtítulos", "cannot open the subtitle MXF"); return false; }
    if (ASDCP_FAILURE(tw.WriteTimedTextResource(xml, subEnc.get(), subMac.get()))) { err = tr("no se pueden escribir los subtítulos", "cannot write the subtitles"); return false; }
    for (const SubResource& sr : resources) {
        ASDCP::TimedText::FrameBuffer fb((uint32_t)sr.data.size());
        std::memcpy(fb.Data(), sr.data.data(), sr.data.size());
        fb.Size((uint32_t)sr.data.size());
        fb.AssetID(sr.id);
        fb.MIMEType(sr.type == (int)ASDCP::TimedText::MT_PNG ? "image/png" : "application/x-font-opentype");
        if (ASDCP_FAILURE(tw.WriteAncillaryResource(fb, subEnc.get(), subMac.get()))) { err = tr("no se puede incrustar un recurso de subtítulos", "cannot embed a subtitle resource"); return false; }
    }
    if (ASDCP_FAILURE(tw.Finalize())) { err = tr("no se puede finalizar el MXF de subtítulos", "cannot finalize the subtitle MXF"); return false; }
    r.hasSub = true;
    r.subHash = Sha1Base64File(dir + L"\\" + Utf8ToWide(r.subFile), r.subBytes);
    return true;
}

bool DcpPackage::Finish(std::string& err) {
    Impl& im = *m_impl;
    if (im.finished) return true;
    if (im.reels.empty() || im.reels.back().frames == 0) { err = tr("no se escribió ninguna imagen", "no picture was written"); return false; }
    const std::wstring dir = m_settings.folder;

    // Close the last reel's writers, then take the digests of every asset.
    if (im.picOpen || im.Current().sndOpen) {
        if (!CloseReel(im, dir, err)) return false;
    }
    im.finished = true;
    for (Reel& r : im.reels) {
        if (!r.picExt) r.picHash = Sha1Base64File(dir + L"\\" + Utf8ToWide(r.picFile), r.picBytes);
        if (r.sndBytes == 0 && !r.sndExt) r.sndHash = Sha1Base64File(dir + L"\\" + Utf8ToWide(r.sndFile), r.sndBytes);
    }

    // ---- Subtitles: one timed-text asset per reel (SMPTE: MXF with the font inside; Interop: XML + font file) ----
    const std::string now = IsoNow();
    // ccIndex < 0: the subtitle track; otherwise that closed caption track
    auto writeTrack = [&](const std::vector<SubtitleCue>& cuesAll, int ccIndex, const std::string& ccLanguage) -> bool {
    if (cuesAll.empty()) return true;
    // Closed caption devices show one caption at a time (ISDCF Doc 9): none may start before the previous one ends.
    std::vector<SubtitleCue> ordered = cuesAll;
    if (ccIndex >= 0) {
        std::stable_sort(ordered.begin(), ordered.end(), [](const SubtitleCue& a, const SubtitleCue& b) { return a.startFrame < b.startFrame; });
        std::vector<SubtitleCue> one;
        for (const SubtitleCue& c : ordered) {
            if (!one.empty() && c.startFrame == one.back().startFrame) {
                one.back().text += "\n" + c.text;
                one.back().endFrame = std::max(one.back().endFrame, c.endFrame);
                continue;
            }
            if (!one.empty()) one.back().endFrame = std::min(one.back().endFrame, c.startFrame);
            one.push_back(c);
        }
        ordered.swap(one);
    }
    // Each cue lasts 15 frames or more and leaves 2 frames before the next one (RDD 52 7.2.5). Cues that overlap on purpose stay.
    std::stable_sort(ordered.begin(), ordered.end(), [](const SubtitleCue& a, const SubtitleCue& b) { return a.startFrame < b.startFrame; });
    for (size_t i = 0; i < ordered.size(); ++i) {
        SubtitleCue& c = ordered[i];
        size_t j = i + 1;
        while (j < ordered.size() && ordered[j].startFrame < c.endFrame) ++j;
        const bool overlaps = j != i + 1;
        if (overlaps) continue;
        const int64_t limit = j < ordered.size() ? ordered[j].startFrame - 2 : m_settings.totalFrames;
        if (c.endFrame - c.startFrame < 15) c.endFrame = std::max(c.endFrame, std::min(c.startFrame + 15, limit));
        if (j < ordered.size() && c.endFrame > limit && limit > c.startFrame) c.endFrame = limit;
    }
    {
        std::vector<uint8_t> fontData;
        if (!m_settings.subStyle.fontPath.empty() && !ReadWholeFile(m_settings.subStyle.fontPath, fontData)) {
            err = tr("no se puede leer la fuente de subtítulos ", "cannot read subtitle font ") + WideToUtf8(m_settings.subStyle.fontPath);
            return false;
        }
        std::wstring ext = m_settings.subStyle.fontPath;
        ext = ext.size() >= 4 ? ext.substr(ext.size() - 4) : L".ttf";
        for (size_t k = 0; k < im.reels.size(); ++k) {
            Reel& r = im.reels[k];
            if (ccIndex >= 0)
                while ((int)r.cc.size() <= ccIndex) {
                    CcTrack c;
                    NewUuid(c.id); NewUuid(c.res); NewUuid(c.key);
                    const std::string n = r.cc.empty() ? std::string() : std::to_string(r.cc.size() + 1) + "_";
                    c.file = "CC_" + n + std::to_string(k + 1) + "_" + Hex(c.id).substr(0, 10) + (m_settings.interop ? ".xml" : ".mxf");
                    r.cc.push_back(c);
                }
            if (ccIndex >= 0) r.cc[(size_t)ccIndex].language = ccLanguage;
            TrackView tv = ccIndex >= 0 ? Reel::Cc(r.cc[(size_t)ccIndex]) : r.Sub();
            const int64_t reelStart = ReelStart((int64_t)k);
            const int64_t reelEnd = reelStart + r.frames;
            std::vector<SubtitleCue> rel;
            for (const SubtitleCue& c : ordered) {
                const int64_t s = std::max(c.startFrame, reelStart), e = std::min(c.endFrame, reelEnd);
                if (e <= s) continue;
                rel.push_back({s - reelStart, e - reelStart, c.text});
            }
            // SMPTE: every reel carries the same tracks, so a reel without lines gets an empty one (Bv2.1). Interop
            // does the opposite: an asset with no subtitles is an error there.
            if (rel.empty() && m_settings.interop) continue;
            if (m_settings.interop) {
                if (!fontData.empty() && r.fontFile.empty()) {
                    r.fontFile = "FONT_" + std::to_string(k + 1) + "_" + Hex(r.fontId).substr(0, 10) + WideToUtf8(ext);
                    std::ofstream ff(dir + L"\\" + Utf8ToWide(r.fontFile), std::ios::binary | std::ios::trunc);
                    ff.write((const char*)fontData.data(), (std::streamsize)fontData.size());
                    if (!ff.good()) { err = tr("no se puede escribir el archivo de fuente", "cannot write font file"); return false; }
                    ff.close();
                    r.fontHash = Sha1Base64File(dir + L"\\" + Utf8ToWide(r.fontFile), r.fontBytes);
                }
                SubtitleStyle interopStyle = m_settings.subStyle;
                interopStyle.language = PrimaryLanguage(ccIndex >= 0 ? ccLanguage : interopStyle.language);
                const std::string xml = InteropSubtitleXml(rel, m_settings.frameRate, UuidUrn(tv.id), m_settings.title,
                                                           (int)k + 1, r.frames, interopStyle, r.fontFile);
                std::string e2;
                if (!WriteText(dir + L"\\" + Utf8ToWide((*tv.file)), xml, e2)) { err = e2; return false; }
                (*tv.has) = true;
                (*tv.hash) = Sha1Base64File(dir + L"\\" + Utf8ToWide((*tv.file)), (*tv.bytes));
                continue;
            }
            SubtitleStyle style = m_settings.subStyle;
            style.language = PrimaryLanguage(ccIndex >= 0 ? ccLanguage : style.language);
            const std::string xml = SmpteSubtitleXml(rel, m_settings.frameRate, UuidUrn(tv.res), m_settings.title,
                                                     (int)k + 1, r.frames, style,
                                                     fontData.empty() ? std::string() : UuidUrn(r.fontId), now.substr(0, 19));   // SMPTE 428-7 dates carry no time zone
            ASDCP::TimedText::MXFWriter tw;
            ASDCP::TimedText::TimedTextDescriptor td;
            td.EditRate = ASDCP::Rational(m_settings.frameRate, 1);
            td.ContainerDuration = (uint32_t)r.frames;
            std::memcpy(td.AssetID, tv.res, 16);   // the resource (XML) id differs from the MXF asset id
            td.NamespaceName = "http://www.smpte-ra.org/schemas/428-7/2010/DCST";
            if (!fontData.empty()) {
                ASDCP::TimedText::TimedTextResourceDescriptor rd;
                std::memcpy(rd.ResourceID, r.fontId, 16);
                rd.Type = ASDCP::TimedText::MT_OPENTYPE;
                td.ResourceList.push_back(rd);
            }
            ASDCP::WriterInfo wi;
            wi.LabelSetType = ASDCP::LS_MXF_SMPTE;
            wi.ProductVersion = "1.0.0";
            wi.CompanyName = "WinDCP";
            wi.ProductName = "WinDCP";
            std::memcpy(wi.AssetUUID, tv.id, 16);
            NewUuid(reinterpret_cast<uint8_t*>(wi.ContextID));
            std::unique_ptr<ASDCP::AESEncContext> subEnc;
            std::unique_ptr<ASDCP::HMACContext> subMac;
            if (m_settings.encrypt && !(m_settings.clearTracks & 4)) {
                wi.EncryptedEssence = true;
                wi.UsesHMAC = true;
                std::memcpy(wi.CryptographicKeyID, tv.key, 16);
                subEnc.reset(new ASDCP::AESEncContext);
                subMac.reset(new ASDCP::HMACContext);
                const Bytes iv = RandomBytes(16);
                if (ASDCP_FAILURE(subEnc->InitKey(im.contentKey.data())) || ASDCP_FAILURE(subEnc->SetIVec(iv.data())) ||
                    ASDCP_FAILURE(subMac->InitKey(im.contentKey.data(), wi.LabelSetType))) {
                    err = tr("no se puede inicializar el cifrado de subtítulos", "cannot initialise the subtitle encryption");
                    return false;
                }
            }
            const std::string path = WideToUtf8(dir) + "\\" + (*tv.file);
            if (ASDCP_FAILURE(tw.OpenWrite(path, wi, td))) { err = tr("no se puede abrir el MXF de subtítulos", "cannot open subtitle MXF"); return false; }
            if (ASDCP_FAILURE(tw.WriteTimedTextResource(xml, subEnc.get(), subMac.get()))) { err = tr("no se pueden escribir los subtítulos", "cannot write subtitles"); return false; }
            if (!fontData.empty()) {
                ASDCP::TimedText::FrameBuffer fb((uint32_t)fontData.size());
                std::memcpy(fb.Data(), fontData.data(), fontData.size());
                fb.Size((uint32_t)fontData.size());
                fb.AssetID(r.fontId);
                fb.MIMEType("application/x-font-opentype");
                if (ASDCP_FAILURE(tw.WriteAncillaryResource(fb, subEnc.get(), subMac.get()))) { err = tr("no se puede incrustar la fuente de subtítulos", "cannot embed subtitle font"); return false; }
            }
            if (ASDCP_FAILURE(tw.Finalize())) { err = tr("no se puede finalizar el MXF de subtítulos", "cannot finalize subtitle MXF"); return false; }
            (*tv.has) = true;
            (*tv.hash) = Sha1Base64File(dir + L"\\" + Utf8ToWide((*tv.file)), (*tv.bytes));
        }
    }
    return true;
    };
    if (!writeTrack(m_settings.subtitles, -1, std::string())) return false;
    int ccTracks = 0;
    if (!m_settings.captions.empty() && !writeTrack(m_settings.captions, ccTracks++, m_settings.captionLanguage)) return false;
    for (const CaptionTrack& t : m_settings.extraCaptions)
        if (!t.cues.empty() && !writeTrack(t.cues, ccTracks++, t.language)) return false;

    const std::string title = XmlEscape(m_settings.title);
    const std::string fps = std::to_string(m_settings.frameRate) + " 1";
    std::string aspect = std::to_string(m_settings.canvasWidth) + " " + std::to_string(m_settings.canvasHeight);
    if (m_settings.interop) {   // Interop writes the ratio as a decimal number
        char ab[32];
        snprintf(ab, sizeof(ab), "%.2f", (double)m_settings.canvasWidth / m_settings.canvasHeight);
        aspect = ab;
    }
    const bool io = m_settings.interop;
    const std::string annotation = XmlEscape(m_settings.annotation.empty() ? m_settings.title : m_settings.annotation);
    const std::string issuer = XmlEscape(m_settings.issuer.empty() ? "WinDCP" : m_settings.issuer);
    const std::string creator = XmlEscape(m_settings.creator.empty() ? "WinDCP" : m_settings.creator);
    const std::string cver = XmlEscape(m_settings.contentVersion.empty() ? m_settings.title : m_settings.contentVersion);

    // ---- CPL: one Reel per reel of the programme ----
    std::ostringstream cpl;
    const bool signedDoc = m_settings.sign || m_settings.encrypt;
    const std::shared_ptr<Signer>& signer = m_settings.signer;
    if (signedDoc && !signer) { err = tr("no hay cadena de certificados del firmante", "no signer certificate chain"); return false; }
    if (signedDoc && !SignerValidNow(*signer, err)) return false;
    const std::string dsigNs = " xmlns:dsig=\"http://www.w3.org/2000/09/xmldsig#\"";
    auto keyLine = [&](const uint8_t* id, int bit) {
        return m_settings.encrypt && !(m_settings.clearTracks & bit) ? "          <KeyId>" + UuidUrn(id) + "</KeyId>\n" : std::string();
    };
    cpl << "<CompositionPlaylist xmlns=\"" << CplNs(io) << "\"" << (signedDoc ? dsigNs : std::string()) << ">\n"
        << "  <Id>" << UuidUrn(im.cplId) << "</Id>\n"
        << "  <AnnotationText>" << annotation << "</AnnotationText>\n"
        << "  <IssueDate>" << now << "</IssueDate>\n"
        << "  <Issuer>" << issuer << "</Issuer>\n"
        << "  <Creator>" << creator << "</Creator>\n"
        << "  <ContentTitleText>" << title << "</ContentTitleText>\n"
        << "  <ContentKind" << KindScope(m_settings.contentKind) << ">" << XmlEscape(m_settings.contentKind.empty() ? "feature" : m_settings.contentKind) << "</ContentKind>\n"
        << "  <ContentVersion>\n"
        << "    <Id>" << UuidUrn(im.cvId) << "</Id>\n"
        << "    <LabelText>" << cver << "</LabelText>\n"
        << "  </ContentVersion>\n";
    {
        std::vector<std::pair<std::string, std::string>> ratings;
        if (!m_settings.ratingAgency.empty() && !m_settings.ratingLabel.empty()) ratings.push_back({m_settings.ratingAgency, m_settings.ratingLabel});
        for (const auto& r : m_settings.meta.ratings) if (!r.first.empty() && !r.second.empty()) ratings.push_back(r);
        if (ratings.empty()) {
            cpl << "  <RatingList></RatingList>\n";
        } else {
            cpl << "  <RatingList>\n";
            for (const auto& r : ratings)
                cpl << "    <Rating>\n      <Agency>" << XmlEscape(r.first) << "</Agency>\n      <Label>" << XmlEscape(r.second) << "</Label>\n    </Rating>\n";
            cpl << "  </RatingList>\n";
        }
    }
    cpl << "  <ReelList>\n";
    std::string e;
    int64_t totalFramesAll = 0;
    for (const Reel& r : im.reels) totalFramesAll += r.frames;
    for (const Reel& r : im.reels) {
        const std::string frames = std::to_string(r.frames);
        cpl << "    <Reel>\n"
            << "      <Id>" << UuidUrn(r.reelId) << "</Id>\n"
            << "      <AssetList>\n";
        std::string ccLanguage;
        auto asset = [&](const char* tag, const uint8_t* id, const std::string& note, const uint8_t* keyId, const std::string& hash, bool picture) {
            // Extension elements live in their own namespace (SMPTE 429-10 3D picture, 429-12 closed captions, Interop closed captions); their children stay in the CPL one.
            std::string pfx, decl, extra;
            if (std::strcmp(tag, "MainStereoscopicPicture") == 0) { pfx = "msp:"; decl = " xmlns:msp=\"http://www.smpte-ra.org/schemas/429-10/2008/Main-Stereo-Picture-CPL\""; }
            else if (std::strcmp(tag, "ClosedCaption") == 0) {
                pfx = "tt:"; decl = " xmlns:tt=\"http://www.smpte-ra.org/schemas/429-12/2008/TT\"";
                extra = "          <tt:Language>" + XmlEscape(ccLanguage) + "</tt:Language>\n";
            } else if (!io && std::strcmp(tag, "MainSound") == 0 && !m_settings.meta.audioLanguage.empty()) {
                extra = "          <Language>" + XmlEscape(m_settings.meta.audioLanguage) + "</Language>\n";
            } else if (!io && std::strcmp(tag, "MainSubtitle") == 0 && !m_settings.subStyle.language.empty()) {
                extra = "          <Language>" + XmlEscape(PrimaryLanguage(m_settings.subStyle.language)) + "</Language>\n";
            } else if (std::strcmp(tag, "MainClosedCaption") == 0) { pfx = "cc:"; decl = " xmlns:cc=\"http://www.digicine.com/PROTO-ASDCP-CC-CPL-20070926#\""; }
            cpl << "        <" << pfx << tag << decl << ">\n"
                << "          <Id>" << UuidUrn(id) << "</Id>\n"
                << "          <AnnotationText>" << title << note << "</AnnotationText>\n"
                << "          <EditRate>" << fps << "</EditRate>\n"
                << "          <IntrinsicDuration>" << frames << "</IntrinsicDuration>\n"
                << "          <EntryPoint>0</EntryPoint>\n"
                << "          <Duration>" << frames << "</Duration>\n"
                << keyLine(keyId, picture ? 1 : std::strcmp(tag, "MainSound") == 0 ? 2 : 4)
                << "          <Hash>" << hash << "</Hash>\n";
            if (picture)
                cpl << "          <FrameRate>" << fps << "</FrameRate>\n"
                    << "          <ScreenAspectRatio>" << aspect << "</ScreenAspectRatio>\n";
            cpl << extra << "        </" << pfx << tag << ">\n";
        };
        if (!io) {
            // Markers (FFOC / LFOC by default, others from the settings) and, in the first reel, the SMPTE 429-16 metadata asset.
            const int64_t reelIndex = &r - &im.reels[0];
            std::vector<std::pair<std::string, int64_t>> here;   // (label, offset inside this reel)
            const int64_t reelStart = ReelStart(reelIndex);
            // the automatic ones, unless the settings place their own (a label may appear only once)
            auto given = [&](const char* label) { for (const auto& mk : m_settings.markers) if (mk.first == label) return true; return false; };
            if (reelIndex == 0 && !given("FFOC")) here.push_back({"FFOC", 1});
            if (reelIndex + 1 == (int64_t)im.reels.size() && !given("LFOC")) here.push_back({"LFOC", std::max<int64_t>(1, r.frames - 1)});
            for (const auto& mk : m_settings.markers)
                if (mk.second >= reelStart && mk.second < reelStart + r.frames) here.push_back({mk.first, mk.second - reelStart});
            if (!here.empty()) {
                cpl << "        <MainMarkers>\n"
                    << "          <Id>" << UuidUrn(r.markId) << "</Id>\n"
                    << "          <EditRate>" << fps << "</EditRate>\n"
                    << "          <IntrinsicDuration>" << frames << "</IntrinsicDuration>\n";
                cpl << "          <MarkerList>\n";
                for (const auto& mk : here)
                {
                    const auto note = m_settings.markerNotes.find(mk.first);
                    cpl << "          <Marker>\n            <Label scope=\"http://www.smpte-ra.org/schemas/429-7/2006/CPL#standard-markers\">" << mk.first
                        << "</Label>\n" << (note == m_settings.markerNotes.end() || note->second.empty() ? std::string() : "            <AnnotationText>" + XmlEscape(note->second) + "</AnnotationText>\n")
                        << "            <Offset>" << mk.second << "</Offset>\n          </Marker>\n";
                }
                cpl << "          </MarkerList>\n";
                cpl << "        </MainMarkers>\n";
            }
        }
        // Schema order: MainPicture, MainSound, MainSubtitle.
        // A stereoscopic picture is an extension element (SMPTE 429-10): it goes after MainSound and MainSubtitle.
        if (!m_settings.stereo) asset("MainPicture", r.picId, "", r.picKey, r.picHash, true);
        if (r.sndBytes > 0) asset("MainSound", r.sndId, "", r.sndKey, r.sndHash, false);
        if (r.hasSub) asset("MainSubtitle", r.subId, tr(" subtítulos", " subtitles"), r.subKey, r.subHash, false);
        for (const CcTrack& c : r.cc)
            if (c.has) { ccLanguage = c.language; asset(io ? "MainClosedCaption" : "ClosedCaption", c.id, " closed captions", c.key, c.hash, false); }
        if (m_settings.stereo) asset("MainStereoscopicPicture", r.picId, "", r.picKey, r.picHash, true);
        if (!io) {
            const int64_t reelIndex = &r - &im.reels[0];
            if (reelIndex == 0) {
                const DcpMetadata& m = m_settings.meta;
                const std::string full = XmlEscape(!m.fullTitle.empty() ? m.fullTitle : (m_settings.fullTitle.empty() ? m_settings.title : m_settings.fullTitle));
                std::string altList, lumLine, langList;
                if (!m.altVersions.empty()) {
                    altList = "          <meta:AlternateContentVersionList>\n";
                    for (const std::string& v : m.altVersions) {
                        uint8_t id[16];
                        NewUuid(id);
                        altList += "            <meta:ContentVersion>\n              <Id>" + UuidUrn(id) + "</Id>\n              <LabelText>" + XmlEscape(v) + "</LabelText>\n            </meta:ContentVersion>\n";
                    }
                    altList += "          </meta:AlternateContentVersionList>\n";
                }
                if (m.luminance > 0.0) {
                    char lb[32];
                    snprintf(lb, sizeof(lb), "%.2f", m.luminance);
                    lumLine = std::string("          <meta:Luminance units=\"") + (m.luminanceUnit == 1 ? "candela-per-square-metre" : "foot-lambert") + "\">" + lb + "</meta:Luminance>\n";
                }
                // ISDCF: every language of the main subtitle track, the primary one first (closed captions carry their own).
                if (m_settings.interop == false && !m_settings.subtitles.empty()) {
                    std::string all;
                    for (const std::string& l : SplitLanguages(m_settings.subStyle.language)) all += (all.empty() ? "" : " ") + l;
                    if (!all.empty()) langList = "          <meta:MainSubtitleLanguageList>" + XmlEscape(all) + "</meta:MainSubtitleLanguageList>\n";
                }
                cpl << "        <meta:CompositionMetadataAsset xmlns:meta=\"http://www.smpte-ra.org/schemas/429-16/2014/CPL-Metadata\">\n"
                    << "          <Id>" << UuidUrn(im.metaId) << "</Id>\n"
                    << "          <EditRate>" << fps << "</EditRate>\n"
                    << "          <IntrinsicDuration>" << totalFramesAll << "</IntrinsicDuration>\n"
                    << "          <meta:FullContentTitleText>" << full << "</meta:FullContentTitleText>\n"
                    << (m.releaseTerritory.empty() ? std::string() : "          <meta:ReleaseTerritory>" + XmlEscape(m.releaseTerritory) + "</meta:ReleaseTerritory>\n")
                    << "          <meta:VersionNumber status=\"" << (m.versionStatus == 1 ? "temp" : (m.versionStatus == 2 ? "pre" : "final")) << "\">" << std::max(0, m.versionNumber) << "</meta:VersionNumber>\n"
                    << (m.chain.empty() ? std::string() : "          <meta:Chain>" + XmlEscape(m.chain) + "</meta:Chain>\n")
                    << (m.distributor.empty() ? std::string() : "          <meta:Distributor>" + XmlEscape(m.distributor) + "</meta:Distributor>\n")
                    << (m.facility.empty() ? std::string() : "          <meta:Facility>" + XmlEscape(m.facility) + "</meta:Facility>\n")
                    << altList
                    << lumLine
                    << "          <meta:MainSoundConfiguration>" << SoundConfiguration() << "</meta:MainSoundConfiguration>\n"
                    << "          <meta:MainSoundSampleRate>" << (m_settings.soundRate == 96000 ? 96000 : 48000) << " 1</meta:MainSoundSampleRate>\n"
                    << "          <meta:MainPictureStoredArea>\n            <meta:Width>" << m_settings.canvasWidth << "</meta:Width>\n"
                    << "            <meta:Height>" << m_settings.canvasHeight << "</meta:Height>\n          </meta:MainPictureStoredArea>\n"
                    << "          <meta:MainPictureActiveArea>\n            <meta:Width>" << (m_settings.activeWidth > 0 ? m_settings.activeWidth : m_settings.canvasWidth) << "</meta:Width>\n"
                    << "            <meta:Height>" << (m_settings.activeHeight > 0 ? m_settings.activeHeight : m_settings.canvasHeight) << "</meta:Height>\n          </meta:MainPictureActiveArea>\n"
                    << langList
                    << "          <meta:ExtensionMetadataList>\n            <meta:ExtensionMetadata scope=\"http://isdcf.com/ns/cplmd/app\">\n"
                    << "              <meta:Name>Application</meta:Name>\n              <meta:PropertyList>\n                <meta:Property>\n"
                    << "                  <meta:Name>DCP Constraints Profile</meta:Name>\n                  <meta:Value>SMPTE-RDD-52:2020-Bv2.1</meta:Value>\n"
                    << "                </meta:Property>\n              </meta:PropertyList>\n            </meta:ExtensionMetadata>\n"
                    << (m_settings.signLanguage.empty() ? std::string() :
                        "            <meta:ExtensionMetadata scope=\"http://isdcf.com/2017/10/SignLanguageVideo\">\n              <meta:Name>Sign Language Video</meta:Name>\n"
                        "              <meta:PropertyList>\n                <meta:Property>\n                  <meta:Name>Language Tag</meta:Name>\n                  <meta:Value>"
                        + XmlEscape(m_settings.signLanguage) + "</meta:Value>\n                </meta:Property>\n              </meta:PropertyList>\n            </meta:ExtensionMetadata>\n")
                    << "          </meta:ExtensionMetadataList>\n"
                    << McaXml(im.mcaSource)
                    << "        </meta:CompositionMetadataAsset>\n";
            }
        }
        cpl << "      </AssetList>\n    </Reel>\n";
    }
    cpl << "  </ReelList>\n";
    std::string cplText;
    if (signedDoc) {
        // Signer element + enveloped XML signature (SMPTE 430-3): required for encrypted compositions.
        const std::string head = cpl.str() + SignerElement(*signer) + "  ";
        const std::string tail = "\n</CompositionPlaylist>\n";
        cplText = head + SignEnveloped(head, tail, std::string(" xmlns=\"") + CplNs(io) + "\"" + dsigNs, *signer, io) + tail;
    } else {
        cplText = cpl.str() + "</CompositionPlaylist>\n";
    }
    if (!WriteText(dir + L"\\" + Utf8ToWide(im.cplName), cplText, e)) { err = e; return false; }
    uint64_t cplBytes = 0;
    const std::string cplHash = Sha1Base64File(dir + L"\\" + Utf8ToWide(im.cplName), cplBytes);

    // ---- PKL: digests of every asset ----
    std::ostringstream pkl;
    pkl << "<PackingList xmlns=\"" << PklNs(io) << "\"" << (signedDoc ? dsigNs : std::string()) << ">\n"
        << "  <Id>" << UuidUrn(im.pklId) << "</Id>\n"
        << "  <AnnotationText>" << annotation << "</AnnotationText>\n"
        << "  <IssueDate>" << now << "</IssueDate>\n"
        << "  <Issuer>" << issuer << "</Issuer>\n"
        << "  <Creator>" << creator << "</Creator>\n"
        << "  <AssetList>\n"
        << "    <Asset>\n"
        << "      <Id>" << UuidUrn(im.cplId) << "</Id>\n"
        << "      <AnnotationText>" << title << "</AnnotationText>\n"
        << "      <Hash>" << cplHash << "</Hash>\n"
        << "      <Size>" << cplBytes << "</Size>\n"
        << "      <Type>text/xml;asdcpKind=CPL</Type>\n"
        << "    </Asset>\n";
    for (const Reel& r : im.reels) {
        if (!r.picExt) pkl << "    <Asset>\n"
            << "      <Id>" << UuidUrn(r.picId) << "</Id>\n"
            << "      <AnnotationText>" << title << " picture</AnnotationText>\n"
            << "      <Hash>" << r.picHash << "</Hash>\n"
            << "      <Size>" << r.picBytes << "</Size>\n"
            << "      <Type>application/mxf</Type>\n"
            << "    </Asset>\n";
        if (r.hasSub && !r.subExt) {
            pkl << "    <Asset>\n"
                << "      <Id>" << UuidUrn(r.subId) << "</Id>\n"
                << "      <AnnotationText>" << title << " subtitles</AnnotationText>\n"
                << "      <Hash>" << r.subHash << "</Hash>\n"
                << "      <Size>" << r.subBytes << "</Size>\n"
                << "      <Type>" << (io ? "text/xml;asdcpKind=Subtitle" : "application/mxf") << "</Type>\n"
                << "    </Asset>\n";
        }
        {   // the Interop font file serves the subtitles and the captions: listed whichever of the two uses it
            if (!r.fontFile.empty() && !r.subExt) {
                pkl << "    <Asset>\n"
                    << "      <Id>" << UuidUrn(r.fontId) << "</Id>\n"
                    << "      <AnnotationText>" << title << " font</AnnotationText>\n"
                    << "      <Hash>" << r.fontHash << "</Hash>\n"
                    << "      <Size>" << r.fontBytes << "</Size>\n"
                    << "      <Type>application/ttf</Type>\n"
                    << "    </Asset>\n";
            }
        }
        for (const CcTrack& c : r.cc) if (c.has) {
            pkl << "    <Asset>\n"
                << "      <Id>" << UuidUrn(c.id) << "</Id>\n"
                << "      <AnnotationText>" << title << " closed captions</AnnotationText>\n"
                << "      <Hash>" << c.hash << "</Hash>\n"
                << "      <Size>" << c.bytes << "</Size>\n"
                << "      <Type>" << (io ? "text/xml;asdcpKind=Subtitle" : "application/mxf") << "</Type>\n"
                << "    </Asset>\n";
        }
        if (r.sndBytes > 0 && !r.sndExt) {
            pkl << "    <Asset>\n"
                << "      <Id>" << UuidUrn(r.sndId) << "</Id>\n"
                << "      <AnnotationText>" << title << " sound</AnnotationText>\n"
                << "      <Hash>" << r.sndHash << "</Hash>\n"
                << "      <Size>" << r.sndBytes << "</Size>\n"
                << "      <Type>application/mxf</Type>\n"
                << "    </Asset>\n";
        }
    }
    pkl << "  </AssetList>\n";
    std::string pklText;
    if (signedDoc) {
        const std::string head = pkl.str() + SignerElement(*signer) + "  ";
        const std::string tail = "\n</PackingList>\n";
        pklText = head + SignEnveloped(head, tail, std::string(" xmlns=\"") + PklNs(io) + "\"" + dsigNs, *signer, io) + tail;
    } else {
        pklText = pkl.str() + "</PackingList>\n";
    }
    if (!WriteText(dir + L"\\" + Utf8ToWide(im.pklName), pklText, e)) { err = e; return false; }
    uint64_t pklBytes = 0;
    Sha1Base64File(dir + L"\\" + Utf8ToWide(im.pklName), pklBytes);

    // ---- ASSETMAP and VOLINDEX ----
    auto chunk = [](const std::string& path, uint64_t len) {
        return std::string("      <Chunk>\n        <Path>") + XmlEscape(path) +
               "</Path>\n        <VolumeIndex>1</VolumeIndex>\n        <Offset>0</Offset>\n        <Length>" +
               std::to_string(len) + "</Length>\n      </Chunk>\n";
    };
    std::ostringstream am;
    am << "<AssetMap xmlns=\"" << AmNs(io) << "\">\n"
       << "  <Id>" << UuidUrn(im.amId) << "</Id>\n"
       << "  <AnnotationText>" << annotation << "</AnnotationText>\n"
       << (io ? "" : "  <Creator>" + creator + "</Creator>\n")
       << "  <VolumeCount>1</VolumeCount>\n"
       << "  <IssueDate>" << now << "</IssueDate>\n"
       << "  <Issuer>" << issuer << "</Issuer>\n"
       << (io ? "  <Creator>" + creator + "</Creator>\n" : "")
       << "  <AssetList>\n"
       << "    <Asset>\n      <Id>" << UuidUrn(im.pklId) << "</Id>\n      <PackingList>true</PackingList>\n"
       << "      <ChunkList>\n" << chunk(im.pklName, pklBytes) << "      </ChunkList>\n    </Asset>\n"
       << "    <Asset>\n      <Id>" << UuidUrn(im.cplId) << "</Id>\n"
       << "      <ChunkList>\n" << chunk(im.cplName, cplBytes) << "      </ChunkList>\n    </Asset>\n";
    for (const Reel& r : im.reels) {
        if (!r.picExt) am << "    <Asset>\n      <Id>" << UuidUrn(r.picId) << "</Id>\n"
           << "      <ChunkList>\n" << chunk(r.picFile, r.picBytes) << "      </ChunkList>\n    </Asset>\n";
        if (r.hasSub && !r.subExt) {
            am << "    <Asset>\n      <Id>" << UuidUrn(r.subId) << "</Id>\n"
               << "      <ChunkList>\n" << chunk(r.subFile, r.subBytes) << "      </ChunkList>\n    </Asset>\n";
        }
        {
            if (!r.fontFile.empty() && !r.subExt)
                am << "    <Asset>\n      <Id>" << UuidUrn(r.fontId) << "</Id>\n"
                   << "      <ChunkList>\n" << chunk(r.fontFile, r.fontBytes) << "      </ChunkList>\n    </Asset>\n";
        }
        for (const CcTrack& c : r.cc)
            if (c.has) am << "    <Asset>\n      <Id>" << UuidUrn(c.id) << "</Id>\n"
               << "      <ChunkList>\n" << chunk(c.file, c.bytes) << "      </ChunkList>\n    </Asset>\n";
        if (r.sndBytes > 0 && !r.sndExt) {
            am << "    <Asset>\n      <Id>" << UuidUrn(r.sndId) << "</Id>\n"
               << "      <ChunkList>\n" << chunk(r.sndFile, r.sndBytes) << "      </ChunkList>\n    </Asset>\n";
        }
    }
    am << "  </AssetList>\n</AssetMap>\n";
    if (!WriteText(dir + (io ? L"\\ASSETMAP" : L"\\ASSETMAP.xml"), am.str(), e)) { err = e; return false; }
    if (!WriteText(dir + (io ? L"\\VOLINDEX" : L"\\VOLINDEX.xml"),
                   std::string("<VolumeIndex xmlns=\"") + AmNs(io) + "\">\n  <Index>1</Index>\n</VolumeIndex>\n", e)) {
        err = e;
        return false;
    }
    return true;
}
