#include "i18n.h"
#include "dcp_tools.h"

#include "crypto_dcp.h"
#include "subtitles.h"
#include "util.h"
#include "xml_tree.h"
#include "AS_DCP.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

namespace {

// A tool that fails or is cancelled leaves nothing half written: what appeared in the output folder since it started is
// removed (files that were there before are never touched), and the folder too if that leaves it empty.
struct PartialOutput {
    std::wstring folder;
    std::vector<std::wstring> before;
    bool keep = false;
    static std::vector<std::wstring> List(const std::wstring& dir) {
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return names;
        do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName); } while (FindNextFileW(h, &fd));
        FindClose(h);
        return names;
    }
    explicit PartialOutput(const std::wstring& dir) : folder(dir), before(List(dir)) {}
    ~PartialOutput() {
        if (keep || folder.empty()) return;
        for (const std::wstring& n : List(folder))
            if (std::find(before.begin(), before.end(), n) == before.end()) DeleteFileW((folder + L"\\" + n).c_str());
        RemoveDirectoryW(folder.c_str());
    }
};

// A tool must not write into a package it is reading: the new files would end up inside it (or over it).
bool OutputTouchesSource(const std::wstring& out, const std::wstring& source, std::string& err) {
    auto full = [](const std::wstring& p) {
        wchar_t b[4096] = {};
        const DWORD n = GetFullPathNameW(p.c_str(), (DWORD)(sizeof(b) / sizeof(b[0])), b, nullptr);
        std::wstring f = n > 0 && n < sizeof(b) / sizeof(b[0]) ? std::wstring(b, n) : p;
        while (!f.empty() && (f.back() == L'\\' || f.back() == L'/')) f.pop_back();
        for (wchar_t& c : f) c = (wchar_t)towlower(c);
        return f;
    };
    if (out.empty() || source.empty()) return false;
    const std::wstring o = full(out), s = full(source);
    if (o != s && o.compare(0, s.size() + 1, s + L"\\") != 0) return false;
    err = tr("la salida no puede estar dentro del DCP de origen: elija otra carpeta", "the output cannot be inside the source DCP: choose another folder");
    return true;
}


std::string Hex16(const uint8_t* u) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (int i = 0; i < 16; ++i) { s += d[u[i] >> 4]; s += d[u[i] & 15]; }
    return s;
}

bool HexToBytes(const std::string& hex, Bytes& out) {
    std::string h;
    for (char c : hex) if (isxdigit((unsigned char)c)) h += c;
    if (h.size() != 32) return false;
    out.clear();
    for (size_t i = 0; i < 32; i += 2) out.push_back((uint8_t)std::stoi(h.substr(i, 2), nullptr, 16));
    return true;
}

// Decryption contexts for one MXF.
struct Crypt {
    std::unique_ptr<ASDCP::AESDecContext> dec;
    std::unique_ptr<ASDCP::HMACContext> mac;
};

bool PrepareCrypt(const ASDCP::WriterInfo& wi, const KeySource& ks, Crypt& c, std::string& err) {
    if (!wi.EncryptedEssence) return true;
    Bytes key;
    if (!ks.hex.empty()) {
        if (!HexToBytes(ks.hex, key)) { err = tr("la clave debe tener 32 dígitos hexadecimales", "the key must be 32 hexadecimal digits"); return false; }
    } else if (!ks.keyFile.empty()) {
        Bytes cplId;
        std::string title, e;
        std::vector<ContentKey> keys;
        if (!ReadContentKeys(ks.keyFile, cplId, title, keys, e)) { err = tr("archivo de clave: ", "key file: ") + e; return false; }
        for (const ContentKey& k : keys)
            if (k.keyId.size() == 16 && std::memcmp(k.keyId.data(), wi.CryptographicKeyID, 16) == 0) key = k.key;
    }
    if (key.size() != 16) { err = tr("este MXF está cifrado (id de clave ", "this MXF is encrypted (key id ") + UuidUrn(wi.CryptographicKeyID) + tr(") y no se dio una clave que coincida", ") and no matching key was given"); return false; }
    c.dec.reset(new ASDCP::AESDecContext);
    c.mac.reset(new ASDCP::HMACContext);
    if (ASDCP_FAILURE(c.dec->InitKey(key.data())) || (wi.UsesHMAC && ASDCP_FAILURE(c.mac->InitKey(key.data(), wi.LabelSetType)))) {
        err = tr("no se puede inicializar el descifrado", "cannot initialise the decryption");
        return false;
    }
    if (!wi.UsesHMAC) c.mac.reset();
    return true;
}

void MakeDirs(const std::wstring& dir) {
    wchar_t full[MAX_PATH * 4];
    const DWORD n = GetFullPathNameW(dir.c_str(), (DWORD)(sizeof(full) / sizeof(full[0])), full, nullptr);
    SHCreateDirectoryExW(nullptr, n > 0 ? full : dir.c_str(), nullptr);
}

bool WriteBytes(const std::wstring& path, const void* data, size_t n) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write((const char*)data, (std::streamsize)n);
    return f.good();
}

void Le16(std::string& s, uint16_t v) { s += (char)(v & 255); s += (char)(v >> 8); }
void Le32(std::string& s, uint32_t v) { for (int i = 0; i < 4; ++i) s += (char)((v >> (8 * i)) & 255); }

} // namespace

bool DescribeMxf(const std::wstring& path, MxfSummary& out, std::string& err) {
    out = MxfSummary();
    const std::string p = WideToUtf8(path);
    ASDCP::EssenceType_t type;
    if (ASDCP_FAILURE(ASDCP::EssenceType(p, type))) { err = tr("no es un archivo MXF (o no contiene imagen, sonido ni subtítulos): ", "not an MXF file (or it holds no picture, sound or subtitles): ") + p; return false; }
    ASDCP::WriterInfo wi;
    char b[200];
    if (type == ASDCP::ESS_JPEG_2000 || type == ASDCP::ESS_JPEG_2000_S) {
        ASDCP::JP2K::PictureDescriptor pd{};
        bool ok;
        if (type == ASDCP::ESS_JPEG_2000_S) {
            ASDCP::JP2K::MXFSReader rd;
            ok = ASDCP_SUCCESS(rd.OpenRead(p)) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd)) && ASDCP_SUCCESS(rd.FillWriterInfo(wi));
        } else {
            ASDCP::JP2K::MXFReader rd;
            ok = ASDCP_SUCCESS(rd.OpenRead(p)) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd)) && ASDCP_SUCCESS(rd.FillWriterInfo(wi));
        }
        if (!ok) { err = tr("no se puede leer el MXF de imagen", "cannot read the picture MXF"); return false; }
        out.kind = "picture";
        out.stereo = type == ASDCP::ESS_JPEG_2000_S;
        out.frames = pd.ContainerDuration;
        out.rate = (int)pd.EditRate.Numerator;
        out.width = (int)pd.StoredWidth;
        out.height = (int)pd.StoredHeight;
        snprintf(b, sizeof(b), tr("imagen %dx%d, %d fps, %lld fotogramas%s", "picture %dx%d, %d fps, %lld frames%s"), out.width, out.height, out.rate, (long long)out.frames, out.stereo ? tr(", 3D estereoscópico (ojo izquierdo + derecho)", ", stereoscopic 3D (left + right eye)") : "");
    } else if (type == ASDCP::ESS_MPEG2_VES) {
        ASDCP::MPEG2::MXFReader rd;
        ASDCP::MPEG2::VideoDescriptor vd{};
        if (ASDCP_FAILURE(rd.OpenRead(p)) || ASDCP_FAILURE(rd.FillVideoDescriptor(vd)) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) { err = tr("no se puede leer el MXF de imagen", "cannot read the picture MXF"); return false; }
        out.kind = "picture";
        out.frames = vd.ContainerDuration;
        out.rate = (int)vd.EditRate.Numerator;
        out.width = (int)vd.StoredWidth;
        out.height = 1080;
        snprintf(b, sizeof(b), tr("imagen MPEG-2 %d px de ancho, %d fps, %lld fotogramas", "MPEG-2 picture %d px wide, %d fps, %lld frames"), out.width, out.rate, (long long)out.frames);
    } else if (type == ASDCP::ESS_PCM_24b_48k || type == ASDCP::ESS_PCM_24b_96k) {
        ASDCP::PCM::MXFReader rd;
        ASDCP::PCM::AudioDescriptor ad{};
        if (ASDCP_FAILURE(rd.OpenRead(p)) || ASDCP_FAILURE(rd.FillAudioDescriptor(ad)) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) { err = tr("no se puede leer el MXF de sonido", "cannot read the sound MXF"); return false; }
        out.kind = "sound";
        out.frames = ad.ContainerDuration;
        out.rate = (int)ad.EditRate.Numerator;
        out.channels = (int)ad.ChannelCount;
        snprintf(b, sizeof(b), tr("sonido %d canales, %d Hz, %lld fotogramas a %d fps", "sound %d channels, %d Hz, %lld frames at %d fps"), out.channels, (int)ad.AudioSamplingRate.Numerator, (long long)out.frames, out.rate);
    } else if (type == ASDCP::ESS_TIMED_TEXT) {
        ASDCP::TimedText::MXFReader rd;
        ASDCP::TimedText::TimedTextDescriptor td;
        if (ASDCP_FAILURE(rd.OpenRead(p)) || ASDCP_FAILURE(rd.FillTimedTextDescriptor(td)) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) { err = tr("no se puede leer el MXF de subtítulos", "cannot read the subtitle MXF"); return false; }
        out.kind = "subtitles";
        out.frames = td.ContainerDuration;
        out.rate = (int)td.EditRate.Numerator;
        snprintf(b, sizeof(b), tr("subtítulos, %lld fotogramas a %d fps, %d recurso(s) incrustado(s)", "subtitles, %lld frames at %d fps, %d embedded resource(s)"), (long long)out.frames, out.rate, (int)td.ResourceList.size());
    } else {
        err = tr("este MXF contiene un tipo de datos que las herramientas DCP no manejan", "this MXF holds a kind of data the DCP tools do not handle");
        return false;
    }
    out.assetId = UuidUrn(wi.AssetUUID);
    out.encrypted = wi.EncryptedEssence;
    out.smpte = wi.LabelSetType != ASDCP::LS_MXF_INTEROP;
    if (out.encrypted) out.keyId = UuidUrn(wi.CryptographicKeyID);
    out.text = std::string(b) + (out.smpte ? ", SMPTE" : ", Interop") + (out.encrypted ? ", encrypted" : "");
    return true;
}

bool ExtractPicture(const std::wstring& mxf, const std::wstring& outDir, const KeySource& key, const ToolContext& ctx, std::string& err) {
    {   // stereoscopic: one file per eye
        ASDCP::EssenceType_t et = ASDCP::ESS_UNKNOWN;
        ASDCP::EssenceType(WideToUtf8(mxf), et);
        if (et == ASDCP::ESS_JPEG_2000_S) {
            ASDCP::JP2K::MXFSReader srd;
            ASDCP::JP2K::PictureDescriptor pd{};
            ASDCP::WriterInfo wi;
            if (ASDCP_FAILURE(srd.OpenRead(WideToUtf8(mxf))) || ASDCP_FAILURE(srd.FillPictureDescriptor(pd)) || ASDCP_FAILURE(srd.FillWriterInfo(wi))) { err = tr("no es un MXF de imagen legible", "not a readable picture MXF"); return false; }
            Crypt c;
            if (!PrepareCrypt(wi, key, c, err)) return false;
            MakeDirs(outDir);
            ASDCP::JP2K::SFrameBuffer sfb(8u << 20);
            const uint32_t n = pd.ContainerDuration;
            ctx.Log(tr("Extrayendo ", "Extracting ") + std::to_string(n) + tr(" fotogramas estereoscópicos (ojo izquierdo y derecho) a ", " stereoscopic frames (left and right eye) to ") + WideToUtf8(outDir));
            for (uint32_t i = 0; i < n; ++i) {
                if (ctx.Cancelled()) { err = "cancelled"; return false; }
                if (ASDCP_FAILURE(srd.ReadFrame(i, sfb, c.dec.get(), c.mac.get()))) { err = tr("no se puede leer el fotograma ", "cannot read frame ") + std::to_string(i); return false; }
                char name[64];
                snprintf(name, sizeof(name), "frame_%06u_L.j2c", i + 1);
                if (!WriteBytes(outDir + L"\\" + Utf8ToWide(name), sfb.Left.RoData(), sfb.Left.Size())) { err = tr("no se puede escribir ", "cannot write ") + std::string(name); return false; }
                snprintf(name, sizeof(name), "frame_%06u_R.j2c", i + 1);
                if (!WriteBytes(outDir + L"\\" + Utf8ToWide(name), sfb.Right.RoData(), sfb.Right.Size())) { err = tr("no se puede escribir ", "cannot write ") + std::string(name); return false; }
                if (i % 24 == 0) ctx.Progress((double)i / n);
            }
            ctx.Progress(1.0);
            ctx.Log(tr("Hecho: ", "Done: ") + std::to_string(n * 2) + tr(" archivos", " files"));
            return true;
        }
    }
    ASDCP::JP2K::MXFReader rd;
    ASDCP::JP2K::PictureDescriptor pd{};
    ASDCP::WriterInfo wi;
    if (ASDCP_FAILURE(rd.OpenRead(WideToUtf8(mxf))) || ASDCP_FAILURE(rd.FillPictureDescriptor(pd)) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) {
        err = tr("no es un MXF de imagen legible", "not a readable picture MXF");
        return false;
    }
    Crypt c;
    if (!PrepareCrypt(wi, key, c, err)) return false;
    MakeDirs(outDir);
    ASDCP::JP2K::FrameBuffer fb(8u << 20);
    const uint32_t n = pd.ContainerDuration;
    ctx.Log(tr("Extrayendo ", "Extracting ") + std::to_string(n) + tr(" codestreams a ", " codestreams to ") + WideToUtf8(outDir));
    for (uint32_t i = 0; i < n; ++i) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        if (ASDCP_FAILURE(rd.ReadFrame(i, fb, c.dec.get(), c.mac.get()))) { err = tr("no se puede leer el fotograma ", "cannot read frame ") + std::to_string(i); return false; }
        char name[64];
        snprintf(name, sizeof(name), "frame_%06u.j2c", i + 1);
        if (!WriteBytes(outDir + L"\\" + Utf8ToWide(name), fb.RoData(), fb.Size())) { err = tr("no se puede escribir ", "cannot write ") + std::string(name); return false; }
        if (i % 24 == 0) ctx.Progress((double)i / n);
    }
    ctx.Progress(1.0);
    ctx.Log(tr("Hecho: ", "Done: ") + std::to_string(n) + tr(" archivos", " files"));
    return true;
}

bool ExtractSound(const std::wstring& mxf, const std::wstring& outWav, const KeySource& key, const ToolContext& ctx, std::string& err) {
    ASDCP::PCM::MXFReader rd;
    ASDCP::PCM::AudioDescriptor ad{};
    ASDCP::WriterInfo wi;
    if (ASDCP_FAILURE(rd.OpenRead(WideToUtf8(mxf))) || ASDCP_FAILURE(rd.FillAudioDescriptor(ad)) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) {
        err = tr("no es un MXF de sonido legible", "not a readable sound MXF");
        return false;
    }
    Crypt c;
    if (!PrepareCrypt(wi, key, c, err)) return false;
    std::ofstream f(outWav, std::ios::binary | std::ios::trunc);
    if (!f) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(outWav); return false; }
    const uint32_t ch = ad.ChannelCount, bits = ad.QuantizationBits, rate = ad.AudioSamplingRate.Numerator;
    const uint32_t n = ad.ContainerDuration;
    ASDCP::PCM::FrameBuffer fb(ASDCP::PCM::CalcFrameBufferSize(ad));
    // WAVE_FORMAT_EXTENSIBLE header; the sizes are patched when every frame is written.
    const uint32_t mask = ch == 6 ? 0x3F : (ch == 8 ? 0x63F : 0);
    std::string h;
    h += "RIFF"; Le32(h, 0); h += "WAVE";
    h += "fmt "; Le32(h, 40);
    Le16(h, 0xFFFE); Le16(h, (uint16_t)ch); Le32(h, rate); Le32(h, rate * ch * (bits / 8)); Le16(h, (uint16_t)(ch * (bits / 8))); Le16(h, (uint16_t)bits);
    Le16(h, 22); Le16(h, (uint16_t)bits); Le32(h, mask);
    static const uint8_t pcmGuid[16] = {1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
    h.append((const char*)pcmGuid, 16);
    h += "data"; Le32(h, 0);
    f.write(h.data(), (std::streamsize)h.size());
    uint64_t dataBytes = 0;
    ctx.Log(tr("Extrayendo ", "Extracting ") + std::to_string(ch) + tr(" canales, ", " channels, ") + std::to_string(n) + tr(" fotogramas a ", " frames to ") + WideToUtf8(outWav));
    for (uint32_t i = 0; i < n; ++i) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        if (ASDCP_FAILURE(rd.ReadFrame(i, fb, c.dec.get(), c.mac.get()))) { err = tr("no se puede leer el fotograma de sonido ", "cannot read sound frame ") + std::to_string(i); return false; }
        f.write((const char*)fb.RoData(), fb.Size());
        dataBytes += fb.Size();
        if (i % 48 == 0) ctx.Progress((double)i / n);
    }
    if (dataBytes > 0xFFFFFF00ull) { err = tr("el sonido es más largo de lo que admite un archivo WAV (4 GB)", "the sound is longer than a WAV file can hold (4 GB)"); return false; }
    std::string a, b;
    Le32(a, (uint32_t)(h.size() - 8 + dataBytes));
    Le32(b, (uint32_t)dataBytes);
    f.seekp(4); f.write(a.data(), 4);
    f.seekp((std::streamoff)h.size() - 4); f.write(b.data(), 4);
    f.flush();
    if (!f.good()) { err = tr("error de escritura", "write error"); return false; }
    ctx.Progress(1.0);
    ctx.Log(tr("Hecho", "Done"));
    return true;
}

bool ExtractSubtitles(const std::wstring& mxf, const std::wstring& outDir, const KeySource& key, const ToolContext& ctx, std::string& err) {
    ASDCP::TimedText::MXFReader rd;
    ASDCP::TimedText::TimedTextDescriptor td;
    ASDCP::WriterInfo wi;
    if (ASDCP_FAILURE(rd.OpenRead(WideToUtf8(mxf))) || ASDCP_FAILURE(rd.FillTimedTextDescriptor(td)) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) {
        err = tr("no es un MXF de subtítulos legible", "not a readable subtitle MXF");
        return false;
    }
    Crypt c;
    if (!PrepareCrypt(wi, key, c, err)) return false;
    MakeDirs(outDir);
    std::string xml;
    if (ASDCP_FAILURE(rd.ReadTimedTextResource(xml, c.dec.get(), c.mac.get()))) { err = tr("no se puede leer el XML de subtítulos", "cannot read the subtitle XML"); return false; }
    if (!WriteBytes(outDir + L"\\subtitles.xml", xml.data(), xml.size())) { err = tr("no se puede escribir subtitles.xml", "cannot write subtitles.xml"); return false; }
    ctx.Log(tr("subtitles.xml (", "subtitles.xml (") + std::to_string(xml.size()) + " bytes)");
    int k = 1;
    for (const auto& res : td.ResourceList) {
        ASDCP::TimedText::FrameBuffer fb(8u << 20);
        if (ASDCP_FAILURE(rd.ReadAncillaryResource(res.ResourceID, fb, c.dec.get(), c.mac.get()))) { err = tr("no se puede leer el recurso ", "cannot read resource ") + UuidUrn(res.ResourceID); return false; }
        const char* ext = res.Type == ASDCP::TimedText::MT_OPENTYPE ? ".ttf" : (res.Type == ASDCP::TimedText::MT_PNG ? ".png" : ".bin");
        const std::string name = std::string(res.Type == ASDCP::TimedText::MT_OPENTYPE ? "font_" : "resource_") + std::to_string(k++) + ext;
        if (!WriteBytes(outDir + L"\\" + Utf8ToWide(name), fb.RoData(), fb.Size())) { err = tr("no se puede escribir ", "cannot write ") + name; return false; }
        ctx.Log(name + " (" + std::to_string(fb.Size()) + " bytes)");
    }
    ctx.Progress(1.0);
    return true;
}

static bool AssembleDcpImpl(AssembleOptions o, const ToolContext& ctx, std::string& err) {
    if (o.reels.empty()) { err = tr("añada al menos una bobina", "add at least one reel"); return false; }
    for (const AssembleReel& r : o.reels) if (r.picture.empty()) { err = tr("cada bobina necesita un MXF de imagen", "every reel needs a picture MXF"); return false; }
    MakeDirs(o.settings.folder);
    DcpSettings& s = o.settings;
    s.totalFrames = 0;
    s.frameRate = 0;
    s.canvasWidth = 0;
    // Encrypted essence needs a signed CPL: look at the files first.
    bool anyEncrypted = false;
    for (const AssembleReel& r : o.reels) {
        for (const std::wstring* p : {&r.picture, &r.sound, &r.subtitle}) {
            if (p->empty()) continue;
            MxfSummary m;
            std::string e;
            if (!DescribeMxf(*p, m, e)) { err = e; return false; }
            ctx.Log(WideToUtf8(*p) + ": " + m.text);
            anyEncrypted |= m.encrypted;
        }
    }
    if ((anyEncrypted || s.sign) && !s.signer) {
        auto signer = std::make_shared<Signer>();
        if (!LoadOrCreateSigner(*signer, false, err)) { err = tr("certificados: ", "certificates: ") + err; return false; }
        s.signer = signer;
        s.sign = true;
    }
    DcpPackage pkg;
    if (!pkg.Begin(s, err)) return false;
    size_t i = 0;
    for (const AssembleReel& r : o.reels) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        ctx.Log(tr("Bobina ", "Reel ") + std::to_string(++i) + tr(": copiando los archivos MXF", ": copying the MXF files"));
        if (!pkg.AddExistingReel(r.picture, r.sound, r.subtitle, err)) return false;
        ctx.Progress(0.8 * (double)i / o.reels.size());
    }
    ctx.Log(tr("Escribiendo CPL, PKL, ASSETMAP (calculando los hash de los assets)", "Writing CPL, PKL, ASSETMAP (hashing the assets)"));
    if (!pkg.Finish(err)) return false;
    ctx.Progress(1.0);
    ctx.Log(tr("DCP escrito en ", "DCP written to ") + WideToUtf8(pkg.Folder()));
    return true;
}

bool AssembleDcp(AssembleOptions o, const ToolContext& ctx, std::string& err) {
    PartialOutput partial(o.settings.folder);
    partial.keep = AssembleDcpImpl(o, ctx, err);
    return partial.keep;
}

namespace {

struct WavInfo {
    uint16_t channels = 0, bits = 0, format = 0;
    uint32_t rate = 0;
    uint64_t dataStart = 0, dataBytes = 0;
};

bool ReadWavHeader(std::ifstream& f, WavInfo& w, std::string& err) {
    char hdr[12];
    f.read(hdr, 12);
    if (f.gcount() != 12 || std::memcmp(hdr, "RIFF", 4) != 0 || std::memcmp(hdr + 8, "WAVE", 4) != 0) { err = tr("no es un archivo WAV", "not a WAV file"); return false; }
    bool haveFmt = false;
    while (true) {
        char id[4];
        uint32_t len = 0;
        f.read(id, 4);
        f.read((char*)&len, 4);
        if (!f) { err = tr("el archivo WAV no tiene bloque de datos", "the WAV file has no data chunk"); return false; }
        if (std::memcmp(id, "fmt ", 4) == 0) {
            std::vector<uint8_t> b(len);
            f.read((char*)b.data(), len);
            if (len < 16) { err = tr("bloque fmt del WAV defectuoso", "bad WAV fmt chunk"); return false; }
            w.format = (uint16_t)(b[0] | (b[1] << 8));
            w.channels = (uint16_t)(b[2] | (b[3] << 8));
            w.rate = b[4] | (b[5] << 8) | (b[6] << 16) | ((uint32_t)b[7] << 24);
            w.bits = (uint16_t)(b[14] | (b[15] << 8));
            if (w.format == 0xFFFE && len >= 26) w.format = (uint16_t)(b[24] | (b[25] << 8));
            haveFmt = true;
            if (len & 1) f.ignore(1);
        } else if (std::memcmp(id, "data", 4) == 0) {
            if (!haveFmt) { err = tr("el bloque de datos del WAV aparece antes de fmt", "the WAV data chunk comes before fmt"); return false; }
            w.dataStart = (uint64_t)f.tellg();
            w.dataBytes = len;
            return true;
        } else {
            f.ignore((std::streamsize)len + (len & 1));
        }
    }
}

} // namespace

static bool DcpFromEssenceImpl(EssenceOptions o, const ToolContext& ctx, std::string& err) {
    // Codestream list
    std::vector<std::wstring> files;
    {
        WIN32_FIND_DATAW fd;
        for (const wchar_t* pat : {L"\\*.j2c", L"\\*.j2k", L"\\*.jp2"}) {
            HANDLE h = FindFirstFileW((o.j2kFolder + pat).c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(o.j2kFolder + L"\\" + fd.cFileName); } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    if (files.empty()) { err = tr("no hay archivos .j2c / .j2k / .jp2 en la carpeta ", "no .j2c / .j2k / .jp2 files in the folder ") + WideToUtf8(o.j2kFolder); return false; }
    std::sort(files.begin(), files.end());
    DcpSettings& s = o.settings;
    {   // picture size from the SIZ marker of the first codestream
        std::ifstream f(files[0], std::ios::binary);
        uint8_t b[24];
        f.read((char*)b, 24);
        if (f.gcount() != 24 || b[0] != 0xFF || b[1] != 0x4F || b[2] != 0xFF || b[3] != 0x51) { err = tr("el primer archivo no es un codestream JPEG 2000 sin contenedor", "the first file is not a raw JPEG 2000 codestream"); return false; }
        const uint32_t w = (b[8] << 24) | (b[9] << 16) | (b[10] << 8) | b[11], h = (b[12] << 24) | (b[13] << 16) | (b[14] << 8) | b[15];
        s.canvasWidth = (int)w;
        s.canvasHeight = (int)h;
        s.is4k = w > 2048;
        if (w != 2048 && w != 4096 && h != 1080 && h != 2160 && w != 1998 && w != 3996) ctx.Log(tr("Aviso: el tamaño de imagen ", "Warning: the picture size ") + std::to_string(w) + "x" + std::to_string(h) + tr(" no es un tamaño de contenedor DCI", " is not a DCI container size"));
    }
    s.totalFrames = (int64_t)files.size();
    s.reelFrames = 0;

    std::ifstream wav;
    WavInfo wi;
    int nch = 8;
    if (!o.wav.empty()) {
        wav.open(o.wav, std::ios::binary);
        if (!wav) { err = tr("no se puede abrir ", "cannot open ") + WideToUtf8(o.wav); return false; }
        if (!ReadWavHeader(wav, wi, err)) return false;
        if (wi.rate != 48000 && wi.rate != 96000) { err = tr("el WAV debe ser de 48 o 96 kHz (es de ", "the WAV must be 48 or 96 kHz (it is ") + std::to_string(wi.rate) + " Hz)"; return false; }
        if (wi.format != 1 || (wi.bits != 16 && wi.bits != 24 && wi.bits != 32)) { err = tr("el WAV debe ser PCM entero de 16, 24 o 32 bits", "the WAV must be 16, 24 or 32-bit integer PCM"); return false; }
        if (wi.channels < 1 || wi.channels > 16) { err = tr("el WAV debe tener de 1 a 16 canales", "the WAV must have 1 to 16 channels"); return false; }
        nch = wi.channels > 8 ? 16 : 8;   // ISDCF Doc 4: 8 or 16 channels   // channels are taken as DCP positions
    }
    s.soundChannels = nch;
    s.soundRate = !o.wav.empty() ? (int)wi.rate : 48000;
    MakeDirs(s.folder);
    DcpPackage pkg;
    if (!pkg.Begin(s, err)) return false;
    const size_t spf = (size_t)s.soundRate / (size_t)s.frameRate;
    std::vector<uint8_t> raw;
    std::vector<int32_t> pcm;
    uint64_t audioLeft = o.wav.empty() ? 0 : wi.dataBytes;
    const size_t bytesPerSample = wi.bits / 8;
    ctx.Log(tr("Escribiendo ", "Writing ") + std::to_string(files.size()) + tr(" fotogramas", " frames") + (o.wav.empty() ? "" : tr(" y ", " and ") + std::to_string(wi.channels) + tr(" canal(es) de sonido", " channel(s) of sound")));
    for (size_t i = 0; i < files.size(); ++i) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        std::ifstream f(files[i], std::ios::binary);
        std::vector<uint8_t> cs((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (cs.size() < 100) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(files[i]); return false; }
        if (!pkg.WritePicture(cs, err)) return false;
        pcm.assign(spf * (size_t)nch, 0);
        if (!o.wav.empty() && audioLeft > 0) {
            const size_t want = std::min<uint64_t>(audioLeft, spf * wi.channels * bytesPerSample);
            raw.resize(want);
            wav.read((char*)raw.data(), (std::streamsize)want);
            audioLeft -= want;
            const size_t samples = want / (wi.channels * bytesPerSample);
            for (size_t k = 0; k < samples; ++k)
                for (size_t c = 0; c < wi.channels; ++c) {
                    const uint8_t* p = raw.data() + (k * wi.channels + c) * bytesPerSample;
                    int32_t v;
                    if (bytesPerSample == 2) v = (int32_t)((int16_t)(p[0] | (p[1] << 8))) << 16;
                    else if (bytesPerSample == 3) v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24);
                    else v = (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
                    // a mono or stereo WAV fills L, R; 5.1 / 7.1 WAV files keep their channel order
                    pcm[k * (size_t)nch + c] = v;
                }
        }
        if (!pkg.WriteSound(pcm.data(), 1, err)) return false;
        if (i % 24 == 0) ctx.Progress(0.9 * (double)i / files.size());
    }
    ctx.Log(tr("Escribiendo CPL, PKL, ASSETMAP", "Writing CPL, PKL, ASSETMAP"));
    if (!pkg.Finish(err)) return false;
    ctx.Progress(1.0);
    ctx.Log(tr("DCP escrito en ", "DCP written to ") + WideToUtf8(pkg.Folder()));
    return true;
}

bool DcpFromEssence(EssenceOptions o, const ToolContext& ctx, std::string& err) {
    PartialOutput partial(o.settings.folder);
    partial.keep = DcpFromEssenceImpl(o, ctx, err);
    return partial.keep;
}

bool ConvertSubtitles(const SubtitleToolOptions& o, const ToolContext& ctx, std::string& err) {
    std::vector<SrtCue> srt;
    if (!ParseSubtitleFile(o.input, srt, err)) return false;
    const int fps = o.frameRate;
    if (fps < 12 || fps > 120) { err = tr("cadencia de fotogramas no válida", "frame rate not valid"); return false; }
    std::vector<SubtitleCue> cues;
    int64_t last = 0;
    for (const SrtCue& c : srt) {
        const int64_t a = std::max<int64_t>(0, (int64_t)std::llround((c.start + o.offsetSec) * fps));
        const int64_t b = (int64_t)std::llround((c.end + o.offsetSec) * fps);
        if (b > a) { cues.push_back({a, b, c.text}); last = std::max(last, b); }
    }
    if (cues.empty()) { err = tr("el archivo no tiene ningún subtítulo utilizable", "the file has no usable subtitle"); return false; }
    ctx.Log(std::to_string(cues.size()) + tr(" líneas", " cues"));
    MakeDirs(o.outFolder);
    std::vector<uint8_t> font;
    SubtitleStyle style = o.style;
    if (style.fontPath.empty()) {
        style.fontPath = DefaultSubtitleFont();
        if (!style.fontPath.empty()) ctx.Log(tr("No se eligió fuente: se incrusta ", "No font chosen: embedding ") + WideToUtf8(style.fontPath) + tr(" (compruebe que su licencia permite distribuirla)", " (check that its licence lets you distribute it)"));
    }
    if (!style.fontPath.empty()) {
        std::ifstream f(style.fontPath, std::ios::binary);
        font.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (font.empty()) { err = tr("no se puede leer la fuente ", "cannot read the font ") + WideToUtf8(style.fontPath); return false; }
        static const char* magics[] = {"\0\1\0\0", "OTTO", "true", "ttcf"};
        bool isFont = false;
        for (const char* m : magics) isFont |= font.size() > 4 && std::memcmp(font.data(), m, 4) == 0;
        if (!isFont) { err = tr("el archivo de fuente no es TrueType ni OpenType: ", "the font file is not TrueType or OpenType: ") + WideToUtf8(style.fontPath); return false; }
    } else {
        ctx.Log(tr("Aviso: no se incrusta ninguna fuente; los reproductores usarán la suya", "Warning: no font is embedded; players will use their own"));
    }
    uint8_t subId[16], res[16], fontId[16];
    NewUuid(subId); NewUuid(res); NewUuid(fontId);
    const std::wstring base = o.outFolder + L"\\" + Utf8ToWide(SafeFileName(o.title));
    if (o.interop) {
        std::string fontFile;
        if (!font.empty()) {
            std::wstring ext = style.fontPath.size() >= 4 ? style.fontPath.substr(style.fontPath.size() - 4) : L".ttf";
            fontFile = SafeFileName(o.title) + "_font" + WideToUtf8(ext);
            if (!WriteBytes(o.outFolder + L"\\" + Utf8ToWide(fontFile), font.data(), font.size())) { err = tr("no se puede escribir la fuente", "cannot write the font"); return false; }
        }
        const std::string xml = InteropSubtitleXml(cues, fps, UuidUrn(subId), o.title, 1, last, style, fontFile);
        if (!WriteBytes(base + L".xml", xml.data(), xml.size())) { err = tr("no se puede escribir el XML", "cannot write the XML"); return false; }
        ctx.Log(tr("DCSubtitle Interop: ", "Interop DCSubtitle: ") + WideToUtf8(base) + ".xml");
        ctx.Progress(1.0);
        return true;
    }
    const std::string now = IsoNow();
    const std::string xml = SmpteSubtitleXml(cues, fps, UuidUrn(res), o.title, 1, last, style, font.empty() ? std::string() : UuidUrn(fontId), now.substr(0, 19));
    if (!WriteBytes(base + L".xml", xml.data(), xml.size())) { err = tr("no se puede escribir el XML", "cannot write the XML"); return false; }
    ASDCP::TimedText::MXFWriter tw;
    ASDCP::TimedText::TimedTextDescriptor td;
    td.EditRate = ASDCP::Rational(fps, 1);
    td.ContainerDuration = (uint32_t)last;
    std::memcpy(td.AssetID, res, 16);
    td.NamespaceName = "http://www.smpte-ra.org/schemas/428-7/2010/DCST";
    if (!font.empty()) {
        ASDCP::TimedText::TimedTextResourceDescriptor rd;
        std::memcpy(rd.ResourceID, fontId, 16);
        rd.Type = ASDCP::TimedText::MT_OPENTYPE;
        td.ResourceList.push_back(rd);
    }
    ASDCP::WriterInfo wi;
    wi.LabelSetType = ASDCP::LS_MXF_SMPTE;
    wi.ProductVersion = "1.0.0";
    wi.CompanyName = "WinDCP";
    wi.ProductName = "WinDCP";
    std::memcpy(wi.AssetUUID, subId, 16);
    NewUuid(reinterpret_cast<uint8_t*>(wi.ContextID));
    if (ASDCP_FAILURE(tw.OpenWrite(WideToUtf8(base) + ".mxf", wi, td))) { err = tr("no se puede abrir el MXF de subtítulos", "cannot open the subtitle MXF"); return false; }
    if (ASDCP_FAILURE(tw.WriteTimedTextResource(xml))) { err = tr("no se pueden escribir los subtítulos", "cannot write the subtitles"); return false; }
    if (!font.empty()) {
        ASDCP::TimedText::FrameBuffer fb((uint32_t)font.size());
        std::memcpy(fb.Data(), font.data(), font.size());
        fb.Size((uint32_t)font.size());
        fb.AssetID(fontId);
        fb.MIMEType("application/x-font-opentype");
        if (ASDCP_FAILURE(tw.WriteAncillaryResource(fb))) { err = tr("no se puede incrustar la fuente", "cannot embed the font"); return false; }
    }
    if (ASDCP_FAILURE(tw.Finalize())) { err = tr("no se puede finalizar el MXF de subtítulos", "cannot finalize the subtitle MXF"); return false; }
    ctx.Log("SMPTE 428-7: " + WideToUtf8(base) + ".mxf (+ .xml)");
    ctx.Progress(1.0);
    return true;
}


// ---------------------------------------------------------------------------------------------------
// Existing DCPs as a source
// ---------------------------------------------------------------------------------------------------
namespace {

bool ReadTextFile(const std::wstring& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::string StripUrn(std::string id) {
    const size_t p = id.rfind(':');
    if (p != std::string::npos) id = id.substr(p + 1);
    for (char& c : id) c = (char)tolower((unsigned char)c);
    return id;
}

// CPL files of a folder (root element CompositionPlaylist), sorted by name.
std::vector<std::wstring> ListCpls(const std::wstring& folder) {
    std::vector<std::wstring> v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((folder + L"\\*.xml").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::string text;
        if (!ReadTextFile(folder + L"\\" + fd.cFileName, text)) continue;
        if (text.find("<CompositionPlaylist") != std::string::npos) v.push_back(folder + L"\\" + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(v.begin(), v.end());
    return v;
}

} // namespace

int CountCpls(const std::wstring& folder) { return (int)ListCpls(folder).size(); }

namespace {
// Assets of another package (the OV of a version file) that are not in `paths` yet.
void MergeAssetMap(const std::wstring& folder, std::map<std::string, std::wstring>& paths) {
    std::string text, e;
    XNode root;
    if (!ReadTextFile(folder + L"\\ASSETMAP.xml", text) && !ReadTextFile(folder + L"\\ASSETMAP", text)) return;
    if (!ParseXml(text, root, e)) return;
    if (const XNode* list = root.Find("AssetList"))
        for (const XNode& a : list->kids) {
            const XNode* cl = a.Find("ChunkList");
            const XNode* ch = cl ? cl->Find("Chunk") : nullptr;
            if (ch) paths.emplace(StripUrn(a.Text("Id")), folder + L"\\" + Utf8ToWide(ch->Text("Path")));
        }
}
} // namespace

void AddOvAssets(const std::wstring& folder, const std::wstring& ovFolder, std::map<std::string, std::wstring>& paths) {
    if (!ovFolder.empty()) MergeAssetMap(ovFolder, paths);
    // the usual place of an OV is next to its version file (or around it): look there for what is still missing
    const size_t cut = folder.find_last_of(L"\\/");
    if (cut == std::wstring::npos) return;
    const std::wstring parent = folder.substr(0, cut);
    MergeAssetMap(parent, paths);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((parent + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.') MergeAssetMap(parent + L"\\" + fd.cFileName, paths);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

bool ReadDcp(const std::wstring& folder, int cplIndex, DcpInfo& out, std::string& err, const std::wstring& ovFolder) {
    out = DcpInfo();
    out.folder = folder;
    std::wstring am = folder + L"\\ASSETMAP.xml";
    out.interop = false;
    if (GetFileAttributesW(am.c_str()) == INVALID_FILE_ATTRIBUTES) { am = folder + L"\\ASSETMAP"; out.interop = true; }
    std::string text, e;
    if (!ReadTextFile(am, text)) { err = tr("no hay ASSETMAP en ", "no ASSETMAP in ") + WideToUtf8(folder); return false; }
    XNode root;
    if (!ParseXml(text, root, e)) { err = "ASSETMAP: " + e; return false; }
    std::map<std::string, std::wstring> paths;
    if (const XNode* list = root.Find("AssetList"))
        for (const XNode& a : list->kids) {
            const XNode* cl = a.Find("ChunkList");
            const XNode* ch = cl ? cl->Find("Chunk") : nullptr;
            if (ch) paths[StripUrn(a.Text("Id"))] = folder + L"\\" + Utf8ToWide(ch->Text("Path"));
        }
    const std::vector<std::wstring> cpls = ListCpls(folder);
    if (cpls.empty()) { err = tr("la carpeta no tiene ninguna lista de composición", "the folder has no composition playlist"); return false; }
    if (cplIndex < 0 || cplIndex >= (int)cpls.size()) { err = tr("no existe esa lista de composición", "no such composition playlist"); return false; }
    out.cplFile = cpls[(size_t)cplIndex];
    if (!ReadTextFile(out.cplFile, text) || !ParseXml(text, root, e)) { err = "CPL: " + e; return false; }
    out.title = root.Text("ContentTitleText");
    const XNode* reels = root.Find("ReelList");
    if (!reels) { err = tr("la CPL no tiene bobinas", "the CPL has no reels"); return false; }
    bool ovAdded = false;
    for (const XNode& reel : reels->kids) {
        const XNode* assets = reel.Find("AssetList");
        if (!assets) continue;
        DcpReelInfo ri;
        for (const XNode& a : assets->kids) {
            auto resolve = [&](std::wstring& dst) {
                const std::string id = StripUrn(a.Text("Id"));
                if (!paths.count(id) && !ovAdded && a.name != "MainMarkers") { AddOvAssets(folder, ovFolder, paths); ovAdded = true; }
                auto it = paths.find(id);
                if (it != paths.end()) dst = it->second;
            };
            const int64_t entry = std::atoll(a.Text("EntryPoint").c_str());
            const int64_t dur = std::atoll(a.Text("Duration").c_str());
            if (a.name == "MainPicture" || a.name == "MainStereoscopicPicture") { resolve(ri.picture); ri.pictureEntry = entry; ri.duration = dur; }
            else if (a.name == "MainSound") { resolve(ri.sound); ri.soundEntry = entry; }
            else if (a.name == "MainSubtitle") resolve(ri.subtitle);
            else if (a.name == "ClosedCaption" || a.name == "MainClosedCaption") resolve(ri.caption);
        }
        ri.interop = out.interop;
        if (ri.picture.empty()) { err = tr("este es un archivo de versión: elija la carpeta de su original (OV)", "this is a version file: choose the folder of its original (OV)"); return false; }
        out.reels.push_back(ri);
    }
    if (out.reels.empty()) { err = tr("la CPL no tiene ninguna bobina utilizable", "the CPL has no usable reel"); return false; }
    return true;
}

bool IsDcpFolder(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return false;
    return GetFileAttributesW((path + L"\\ASSETMAP.xml").c_str()) != INVALID_FILE_ATTRIBUTES ||
           GetFileAttributesW((path + L"\\ASSETMAP").c_str()) != INVALID_FILE_ATTRIBUTES;
}

struct DcpClip::Impl {
    DcpInfo dcp;
    KeySource key;
    std::vector<int64_t> starts;   // first frame of every reel
    size_t reel = (size_t)-1;      // the reel whose files are open
    std::unique_ptr<ASDCP::JP2K::MXFReader> pic;
    std::unique_ptr<ASDCP::JP2K::MXFSReader> spic;
    std::unique_ptr<ASDCP::PCM::MXFReader> snd;
    ASDCP::PCM::AudioDescriptor ad{};
    Crypt pc, sc;
    ASDCP::JP2K::FrameBuffer fb{8u << 20};
    ASDCP::PCM::FrameBuffer sb;
    size_t ReelOf(int64_t frame) const {
        size_t r = 0;
        while (r + 1 < starts.size() && frame >= starts[r + 1]) ++r;
        return r;
    }
};

DcpClip::DcpClip() : m(new Impl) {}
DcpClip::~DcpClip() = default;

bool DcpClip::Open(const std::wstring& folder, const KeySource& key, std::string& err, const std::wstring& ovFolder) {
    if (!ReadDcp(folder, 0, m->dcp, err, ovFolder)) return false;
    m->key = key;
    m_info = DcpClipInfo();
    m_info.title = m->dcp.title;
    for (size_t i = 0; i < m->dcp.reels.size(); ++i) {
        const DcpReelInfo& r = m->dcp.reels[i];
        m->starts.push_back(m_info.frames);
        m_info.frames += r.duration;
        m_info.subtitles |= !r.subtitle.empty();
        m_info.captions |= !r.caption.empty();
        const std::string path = WideToUtf8(r.picture);
        ASDCP::EssenceType_t et = ASDCP::ESS_UNKNOWN;
        ASDCP::EssenceType(path, et);
        const bool stereo = et == ASDCP::ESS_JPEG_2000_S;
        ASDCP::JP2K::PictureDescriptor pd{};
        ASDCP::WriterInfo wi;
        bool ok;
        if (stereo) {
            ASDCP::JP2K::MXFSReader rd;
            ok = ASDCP_SUCCESS(rd.OpenRead(path)) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd)) && ASDCP_SUCCESS(rd.FillWriterInfo(wi));
        } else {
            ASDCP::JP2K::MXFReader rd;
            ok = ASDCP_SUCCESS(rd.OpenRead(path)) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd)) && ASDCP_SUCCESS(rd.FillWriterInfo(wi));
        }
        if (!ok) { err = tr("no se puede leer el MXF de imagen ", "cannot read the picture MXF ") + path; return false; }
        m_info.encrypted |= wi.EncryptedEssence;
        const int rate = (int)pd.EditRate.Numerator, w = (int)pd.StoredWidth, h = (int)pd.StoredHeight;
        if (i == 0) { m_info.frameRate = rate; m_info.width = w; m_info.height = h; m_info.stereo = stereo; }
        else if (rate != m_info.frameRate || w != m_info.width || h != m_info.height || stereo != m_info.stereo) { err = tr("las bobinas del DCP no comparten un mismo formato de imagen", "the reels of the DCP do not share one picture format"); return false; }
        if (!r.sound.empty()) {
            ASDCP::PCM::MXFReader rd;
            ASDCP::PCM::AudioDescriptor ad{};
            ASDCP::WriterInfo swi;
            if (ASDCP_FAILURE(rd.OpenRead(WideToUtf8(r.sound))) || ASDCP_FAILURE(rd.FillAudioDescriptor(ad)) || ASDCP_FAILURE(rd.FillWriterInfo(swi))) { err = tr("no se puede leer el MXF de sonido", "cannot read the sound MXF"); return false; }
            const int hz = (int)ad.AudioSamplingRate.Numerator;
            if ((hz != 48000 && hz != 96000) || ad.QuantizationBits != 24) { err = tr("solo se puede usar como contenido sonido DCP de 24 bits a 48 o 96 kHz", "only 24-bit 48 or 96 kHz DCP sound can be used as content"); return false; }
            if (m_info.channels > 0 && hz != m_info.soundRate) { err = tr("las bobinas tienen distintas frecuencias de muestreo", "the reels have different sample rates"); return false; }
            m_info.soundRate = hz;
            m_info.encrypted |= swi.EncryptedEssence;
            m_info.channels = std::max(m_info.channels, (int)ad.ChannelCount);
        }
    }
    if (m_info.channels >= 8) {   // which of channels 7 and 8 are used: the CPL says it (SMPTE)
        std::string cpl;
        ReadTextFile(m->dcp.cplFile, cpl);
        const size_t a = cpl.find("MainSoundConfiguration>");
        const std::string cfg = a == std::string::npos ? std::string() : cpl.substr(a, cpl.find('<', a) - a);
        m_info.seven = cfg.find("Lrs") != std::string::npos;   // 16-channel files are common with 5.1 too
        m_info.hi = cfg.empty() || cfg.find(",HI") != std::string::npos;
        m_info.vi = cfg.empty() || cfg.find("VIN") != std::string::npos;
    }
    return true;
}

bool DcpClip::OpenReel(size_t reel, std::string& err) {
    if (m->reel == reel) return true;
    m->reel = (size_t)-1;
    m->pic.reset(); m->spic.reset(); m->snd.reset();
    m->pc = Crypt(); m->sc = Crypt();
    const DcpReelInfo& r = m->dcp.reels[reel];
    ASDCP::WriterInfo wi;
    bool ok;
    if (m_info.stereo) {
        m->spic.reset(new ASDCP::JP2K::MXFSReader);
        ok = ASDCP_SUCCESS(m->spic->OpenRead(WideToUtf8(r.picture))) && ASDCP_SUCCESS(m->spic->FillWriterInfo(wi));
    } else {
        m->pic.reset(new ASDCP::JP2K::MXFReader);
        ok = ASDCP_SUCCESS(m->pic->OpenRead(WideToUtf8(r.picture))) && ASDCP_SUCCESS(m->pic->FillWriterInfo(wi));
    }
    if (!ok) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(r.picture); return false; }
    if (!PrepareCrypt(wi, m->key, m->pc, err)) return false;
    if (!r.sound.empty()) {
        m->snd.reset(new ASDCP::PCM::MXFReader);
        ASDCP::WriterInfo swi;
        if (ASDCP_FAILURE(m->snd->OpenRead(WideToUtf8(r.sound))) || ASDCP_FAILURE(m->snd->FillAudioDescriptor(m->ad)) || ASDCP_FAILURE(m->snd->FillWriterInfo(swi))) { err = tr("no se puede leer el MXF de sonido", "cannot read the sound MXF"); return false; }
        if (!PrepareCrypt(swi, m->key, m->sc, err)) return false;
        m->sb.Capacity(ASDCP::PCM::CalcFrameBufferSize(m->ad));
    }
    m->reel = reel;
    return true;
}

bool DcpClip::CheckKeys(std::string& err) {
    for (size_t i = 0; i < m->dcp.reels.size(); ++i)
        if (!OpenReel(i, err)) return false;
    return true;
}

bool DcpClip::ReadPicture(int64_t frame, int eye, std::vector<uint8_t>& out, std::string& err) {
    const size_t ri = m->ReelOf(frame);
    if (!OpenReel(ri, err)) return false;
    const uint32_t at = (uint32_t)(m->dcp.reels[ri].pictureEntry + frame - m->starts[ri]);
    if (m_info.stereo) {
        if (ASDCP_FAILURE(m->spic->ReadFrame(at, eye ? ASDCP::JP2K::SP_RIGHT : ASDCP::JP2K::SP_LEFT, m->fb, m->pc.dec.get(), m->pc.mac.get()))) { err = tr("no se puede leer el fotograma de imagen ", "cannot read picture frame ") + std::to_string(frame); return false; }
    } else if (ASDCP_FAILURE(m->pic->ReadFrame(at, m->fb, m->pc.dec.get(), m->pc.mac.get()))) { err = tr("no se puede leer el fotograma de imagen ", "cannot read picture frame ") + std::to_string(frame) + tr(" (¿clave incorrecta?)", " (wrong key?)"); return false; }
    out.assign(m->fb.RoData(), m->fb.RoData() + m->fb.Size());
    return true;
}

bool DcpClip::ReadSound(int64_t frame, int outChannels, std::vector<int32_t>& out, std::string& err) {
    const size_t ri = m->ReelOf(frame);
    if (!OpenReel(ri, err)) return false;
    const size_t spf = (size_t)m_info.soundRate / (size_t)m_info.frameRate, nch = (size_t)outChannels;
    out.assign(spf * nch, 0);
    if (!m->snd) return true;
    const uint32_t at = (uint32_t)(m->dcp.reels[ri].soundEntry + frame - m->starts[ri]);
    if (ASDCP_FAILURE(m->snd->ReadFrame(at, m->sb, m->sc.dec.get(), m->sc.mac.get()))) { err = tr("no se puede leer el fotograma de sonido ", "cannot read sound frame ") + std::to_string(frame); return false; }
    const size_t inCh = m->ad.ChannelCount;
    const size_t samples = std::min<size_t>(spf, m->sb.Size() / (inCh * 3));
    const uint8_t* d = m->sb.RoData();
    for (size_t k = 0; k < samples; ++k)
        for (size_t c = 0; c < std::min(inCh, nch); ++c) {
            const uint8_t* q = d + (k * inCh + c) * 3;
            out[k * nch + c] = (int32_t)((uint32_t)q[0] << 8 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 24);
        }
    return true;
}

bool DcpClip::TimedText(bool captions, std::vector<SubtitleCue>& out, std::string& err) {
    for (size_t ri = 0; ri < m->dcp.reels.size(); ++ri) {
        const DcpReelInfo& r = m->dcp.reels[ri];
        const std::wstring& path = captions ? r.caption : r.subtitle;
        if (path.empty()) continue;
        std::string xml;
        if (r.interop) {
            if (!ReadTextFile(path, xml)) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(path); return false; }
        } else {
            ASDCP::TimedText::MXFReader rd;
            ASDCP::WriterInfo wi;
            Crypt c;
            if (ASDCP_FAILURE(rd.OpenRead(WideToUtf8(path))) || ASDCP_FAILURE(rd.FillWriterInfo(wi))) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(path); return false; }
            if (!PrepareCrypt(wi, m->key, c, err)) return false;
            if (ASDCP_FAILURE(rd.ReadTimedTextResource(xml, c.dec.get(), c.mac.get()))) { err = tr("no se puede leer el texto temporizado de ", "cannot read the timed text of ") + WideToUtf8(path); return false; }
        }
        std::vector<SubtitleCue> cues;
        SubtitleStyle st;
        std::string font, e;
        if (!ParseDcpSubtitleXml(xml, m_info.frameRate, cues, st, font, e)) continue;   // a reel may hold an empty document
        for (SubtitleCue& c : cues) {
            c.startFrame += m->starts[ri];
            c.endFrame = std::min(c.endFrame + m->starts[ri], m->starts[ri] + r.duration);
            if (c.endFrame > c.startFrame) out.push_back(c);
        }
    }
    return true;
}

static bool RewrapDcpImpl(RewrapOptions o, const ToolContext& ctx, std::string& err) {
    if (OutputTouchesSource(o.settings.folder, o.inFolder, err)) return false;
    for (const std::wstring& more : o.moreFolders) if (OutputTouchesSource(o.settings.folder, more, err)) return false;
    DcpInfo in;
    if (!ReadDcp(o.inFolder, o.cplIndex, in, err)) return false;
    for (const std::wstring& more : o.moreFolders) {   // combine: the reels of the other DCPs follow
        DcpInfo extra;
        if (!ReadDcp(more, 0, extra, err)) { err = WideToUtf8(more) + ": " + err; return false; }
        in.reels.insert(in.reels.end(), extra.reels.begin(), extra.reels.end());
    }
    DcpSettings& s = o.settings;
    int64_t total = 0;
    s.reelStarts.clear();
    for (size_t i = 0; i < in.reels.size(); ++i) {
        if (i) s.reelStarts.push_back(total);
        total += in.reels[i].duration;
    }
    s.totalFrames = total;
    // picture and sound properties of the first reel
    {
        ASDCP::JP2K::PictureDescriptor pd{};
        ASDCP::EssenceType_t et = ASDCP::ESS_UNKNOWN;
        ASDCP::EssenceType(WideToUtf8(in.reels[0].picture), et);
        bool ok;
        if (et == ASDCP::ESS_JPEG_2000_S) {
            ASDCP::JP2K::MXFSReader rd;
            ok = ASDCP_SUCCESS(rd.OpenRead(WideToUtf8(in.reels[0].picture))) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd));
            s.stereo = true;
        } else {
            ASDCP::JP2K::MXFReader rd;
            ok = ASDCP_SUCCESS(rd.OpenRead(WideToUtf8(in.reels[0].picture))) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd));
        }
        if (!ok) { err = tr("no se puede leer el MXF de imagen", "cannot read the picture MXF"); return false; }
        s.frameRate = (int)pd.EditRate.Numerator;
        s.canvasWidth = (int)pd.StoredWidth;
        s.canvasHeight = (int)pd.StoredHeight;
        s.is4k = pd.StoredWidth > 2048;
    }
    for (size_t ri = 1; ri < in.reels.size(); ++ri) {
        ASDCP::JP2K::PictureDescriptor pd{};
        ASDCP::EssenceType_t et = ASDCP::ESS_UNKNOWN;
        ASDCP::EssenceType(WideToUtf8(in.reels[ri].picture), et);
        bool ok;
        if (et == ASDCP::ESS_JPEG_2000_S) { ASDCP::JP2K::MXFSReader rd; ok = ASDCP_SUCCESS(rd.OpenRead(WideToUtf8(in.reels[ri].picture))) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd)); if (!s.stereo) { err = tr("no se pueden combinar bobinas 2D y 3D", "cannot combine 2D and 3D reels"); return false; } }
        else { ASDCP::JP2K::MXFReader rd; ok = ASDCP_SUCCESS(rd.OpenRead(WideToUtf8(in.reels[ri].picture))) && ASDCP_SUCCESS(rd.FillPictureDescriptor(pd)); if (s.stereo) { err = tr("no se pueden combinar bobinas 2D y 3D", "cannot combine 2D and 3D reels"); return false; } }
        if (!ok) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(in.reels[ri].picture); return false; }
        if ((int)pd.EditRate.Numerator != s.frameRate || (int)pd.StoredWidth != s.canvasWidth || (int)pd.StoredHeight != s.canvasHeight) {
            err = tr("bobina ", "reel ") + std::to_string(ri + 1) + tr(" tiene una cadencia o un tamaño de imagen distinto del primero; no se pueden combinar sin recodificar", " has a different frame rate or picture size than the first one; they cannot be combined without re-encoding");
            return false;
        }
    }
    s.soundChannels = 6;
    if (!in.reels[0].sound.empty()) {
        ASDCP::PCM::MXFReader rd;
        ASDCP::PCM::AudioDescriptor ad{};
        if (ASDCP_SUCCESS(rd.OpenRead(WideToUtf8(in.reels[0].sound))) && ASDCP_SUCCESS(rd.FillAudioDescriptor(ad))) { s.soundChannels = std::clamp((int)ad.ChannelCount, 2, 16); s.soundRate = (int)ad.AudioSamplingRate.Numerator; }
    }
    if ((s.encrypt || s.sign) && !s.signer) {
        auto signer = std::make_shared<Signer>();
        if (!LoadOrCreateSigner(*signer, false, err)) { err = tr("certificados: ", "certificates: ") + err; return false; }
        s.signer = signer;
        s.sign = true;
    }
    // Subtitles and closed captions: same standard -> the subtitle MXF travels as it is (re-encrypted when needed); otherwise, and for
    // closed captions, the text is read back and written again in the new standard.
    s.subtitles.clear();
    s.captions.clear();
    std::vector<bool> subViaCues(in.reels.size(), false);
    std::vector<std::wstring> tempFonts;
    {
        int64_t start = 0;
        bool styled = false;
        for (size_t ri = 0; ri < in.reels.size(); ++ri) {
            const DcpReelInfo& r = in.reels[ri];
            for (int kind = 0; kind < 2; ++kind) {
                const std::wstring& path = kind == 0 ? r.subtitle : r.caption;
                if (path.empty()) continue;
                if (kind == 0 && r.interop == s.interop) continue;   // same standard: carried over below
                std::string xml, e2;
                std::wstring fontPath;
                if (r.interop) {
                    std::ifstream f(path, std::ios::binary);
                    xml.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                } else {
                    ASDCP::TimedText::MXFReader trd;
                    ASDCP::TimedText::TimedTextDescriptor td;
                    ASDCP::WriterInfo twi;
                    Crypt tc;
                    if (ASDCP_FAILURE(trd.OpenRead(WideToUtf8(path))) || ASDCP_FAILURE(trd.FillTimedTextDescriptor(td)) || ASDCP_FAILURE(trd.FillWriterInfo(twi)) ||
                        !PrepareCrypt(twi, o.key, tc, e2) || ASDCP_FAILURE(trd.ReadTimedTextResource(xml, tc.dec.get(), tc.mac.get()))) {
                        ctx.Log(tr("Aviso: los ", "Warning: the ") + std::string(kind ? tr("closed captions", "closed captions") : tr("subtítulos", "subtitles")) + tr(" de la bobina ", " of reel ") + std::to_string(ri + 1) + tr(" no se pudo leer", " could not be read") + (e2.empty() ? "" : ": " + e2));
                        continue;
                    }
                    for (const auto& rd : td.ResourceList) {   // the embedded font becomes the font of the new package
                        if (rd.Type != ASDCP::TimedText::MT_OPENTYPE || !fontPath.empty() || !s.subStyle.fontPath.empty()) continue;
                        ASDCP::TimedText::FrameBuffer fb(8u << 20);
                        if (ASDCP_FAILURE(trd.ReadAncillaryResource(rd.ResourceID, fb, tc.dec.get(), tc.mac.get()))) continue;
                        wchar_t tmp[MAX_PATH];
                        GetTempPathW(MAX_PATH, tmp);
                        fontPath = std::wstring(tmp) + L"windcp_font_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(tempFonts.size()) + L".ttf";
                        if (WriteBytes(fontPath, fb.RoData(), fb.Size())) tempFonts.push_back(fontPath); else fontPath.clear();
                    }
                }
                std::vector<SubtitleCue> cues;
                SubtitleStyle st = s.subStyle;
                std::string fontUri;
                if (!ParseDcpSubtitleXml(xml, s.frameRate, cues, st, fontUri, e2)) {
                    ctx.Log(tr("Aviso: los ", "Warning: the ") + std::string(kind ? tr("closed captions", "closed captions") : tr("subtítulos", "subtitles")) + tr(" de la bobina ", " of reel ") + std::to_string(ri + 1) + tr(" no se trasladaron: ", " were not carried over: ") + e2);
                    continue;
                }
                if (!styled) {
                    const std::wstring keepFont = s.subStyle.fontPath;
                    s.subStyle = st;
                    s.subStyle.fontPath = keepFont;
                    styled = true;
                }
                if (s.subStyle.fontPath.empty()) {
                    if (!fontPath.empty()) s.subStyle.fontPath = fontPath;
                    else if (!fontUri.empty()) {
                        const std::wstring cand = path.substr(0, path.find_last_of(L"\/") + 1) + Utf8ToWide(fontUri);
                        if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) s.subStyle.fontPath = cand;
                    }
                }
                for (SubtitleCue& c : cues) { c.startFrame += start; c.endFrame += start; (kind ? s.captions : s.subtitles).push_back(c); }
                if (kind == 0) subViaCues[ri] = true;
            }
            start += r.duration;
        }
        if ((!s.subtitles.empty() || !s.captions.empty()) && s.subStyle.fontPath.empty()) s.subStyle.fontPath = DefaultSubtitleFont();
    }
    MakeDirs(s.folder);
    DcpPackage pkg;
    if (!pkg.Begin(s, err)) return false;
    ctx.Log(std::string(tr("Reempaquetando ", "Rewrapping ")) + std::to_string(in.reels.size()) + tr(" bobina(s), ", " reel(s), ") + std::to_string(total) + tr(" fotogramas, ", " frames, ") + (in.interop ? "Interop" : "SMPTE") + " -> " + (s.interop ? "Interop" : "SMPTE") +
            (s.encrypt ? ", encrypted" : ""));
    int64_t done = 0;
    for (size_t ri = 0; ri < in.reels.size(); ++ri) {
        const DcpReelInfo& r = in.reels[ri];
        ASDCP::JP2K::MXFReader prd;
        ASDCP::JP2K::MXFSReader psrd;
        ASDCP::JP2K::PictureDescriptor pd{};
        ASDCP::WriterInfo pwi;
        if (s.stereo) {
            if (ASDCP_FAILURE(psrd.OpenRead(WideToUtf8(r.picture))) || ASDCP_FAILURE(psrd.FillPictureDescriptor(pd)) || ASDCP_FAILURE(psrd.FillWriterInfo(pwi))) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(r.picture); return false; }
        } else if (ASDCP_FAILURE(prd.OpenRead(WideToUtf8(r.picture))) || ASDCP_FAILURE(prd.FillPictureDescriptor(pd)) || ASDCP_FAILURE(prd.FillWriterInfo(pwi))) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(r.picture); return false; }
        Crypt pc;
        if (!PrepareCrypt(pwi, o.key, pc, err)) return false;
        ASDCP::PCM::MXFReader srd;
        ASDCP::PCM::AudioDescriptor ad{};
        ASDCP::WriterInfo swi;
        Crypt sc;
        const bool haveSound = !r.sound.empty() && ASDCP_SUCCESS(srd.OpenRead(WideToUtf8(r.sound))) && ASDCP_SUCCESS(srd.FillAudioDescriptor(ad)) && ASDCP_SUCCESS(srd.FillWriterInfo(swi));
        if (haveSound && !PrepareCrypt(swi, o.key, sc, err)) return false;
        if (haveSound && (int)ad.AudioSamplingRate.Numerator != s.soundRate) { err = tr("las bobinas tienen distintas frecuencias de muestreo", "the reels have different sample rates"); return false; }
        const size_t spf = (size_t)s.soundRate / (size_t)s.frameRate;
        const size_t nch = (size_t)s.soundChannels;
        ASDCP::JP2K::FrameBuffer fb(8u << 20);
        ASDCP::PCM::FrameBuffer sb(haveSound ? ASDCP::PCM::CalcFrameBufferSize(ad) : 1);
        std::vector<int32_t> pcm(spf * nch);
        std::vector<uint8_t> cs;
        for (int64_t i = 0; i < r.duration; ++i) {
            if (ctx.Cancelled()) { err = "cancelled"; return false; }
            if (s.stereo) {
                ASDCP::JP2K::SFrameBuffer sfb(8u << 20);
                if (ASDCP_FAILURE(psrd.ReadFrame((uint32_t)(r.pictureEntry + i), sfb, pc.dec.get(), pc.mac.get()))) { err = tr("no se puede leer el fotograma de imagen ", "cannot read picture frame ") + std::to_string(i); return false; }
                cs.assign(sfb.Left.RoData(), sfb.Left.RoData() + sfb.Left.Size());
                if (!pkg.WritePicture(cs, err)) return false;
                cs.assign(sfb.Right.RoData(), sfb.Right.RoData() + sfb.Right.Size());
                if (!pkg.WritePicture(cs, err)) return false;
            } else {
                if (ASDCP_FAILURE(prd.ReadFrame((uint32_t)(r.pictureEntry + i), fb, pc.dec.get(), pc.mac.get()))) { err = tr("no se puede leer el fotograma de imagen ", "cannot read picture frame ") + std::to_string(i); return false; }
                cs.assign(fb.RoData(), fb.RoData() + fb.Size());
                if (!pkg.WritePicture(cs, err)) return false;
            }
            std::fill(pcm.begin(), pcm.end(), 0);
            if (haveSound && ASDCP_SUCCESS(srd.ReadFrame((uint32_t)(r.soundEntry + i), sb, sc.dec.get(), sc.mac.get()))) {
                const size_t inCh = ad.ChannelCount;
                const uint8_t* d = sb.RoData();
                const size_t samples = std::min<size_t>(spf, sb.Size() / (inCh * 3));
                for (size_t k = 0; k < samples; ++k)
                    for (size_t c = 0; c < std::min(inCh, nch); ++c) {
                        const uint8_t* q = d + (k * inCh + c) * 3;
                        pcm[k * nch + c] = (int32_t)((uint32_t)q[0] << 8 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 24);
                    }
            }
            if (!pkg.WriteSound(pcm.data(), 1, err)) return false;
            if (++done % 24 == 0) ctx.Progress(0.95 * (double)done / (double)total);
        }
    }
    // subtitles travel with their reel: SMPTE ones are read (decrypted when needed) and written again, encrypted if the new package is
    for (size_t ri = 0; ri < in.reels.size(); ++ri) {
        if (in.reels[ri].subtitle.empty()) continue;
        if (subViaCues[ri]) continue;   // regenerated by the package writer
        if (s.interop) {
            if (!pkg.AttachSubtitle((int)ri, in.reels[ri].subtitle, err)) { ctx.Log(tr("Aviso: los subtítulos de la bobina ", "Warning: subtitles of reel ") + std::to_string(ri + 1) + ": " + err); err.clear(); }
            continue;
        }
        ASDCP::TimedText::MXFReader trd;
        ASDCP::TimedText::TimedTextDescriptor td;
        ASDCP::WriterInfo twi;
        std::string xml;
        Crypt tc;
        std::vector<DcpPackage::SubResource> res;
        bool ok = ASDCP_SUCCESS(trd.OpenRead(WideToUtf8(in.reels[ri].subtitle))) && ASDCP_SUCCESS(trd.FillTimedTextDescriptor(td)) && ASDCP_SUCCESS(trd.FillWriterInfo(twi));
        std::string e2;
        if (ok && !PrepareCrypt(twi, o.key, tc, e2)) ok = false;
        if (ok) ok = ASDCP_SUCCESS(trd.ReadTimedTextResource(xml, tc.dec.get(), tc.mac.get()));
        if (ok)
            for (const auto& rd : td.ResourceList) {
                ASDCP::TimedText::FrameBuffer fb(8u << 20);
                if (ASDCP_FAILURE(trd.ReadAncillaryResource(rd.ResourceID, fb, tc.dec.get(), tc.mac.get()))) { ok = false; break; }
                DcpPackage::SubResource sr;
                std::memcpy(sr.id, rd.ResourceID, 16);
                sr.type = (int)rd.Type;
                sr.data.assign(fb.RoData(), fb.RoData() + fb.Size());
                res.push_back(std::move(sr));
            }
        if (!ok || !pkg.AttachSubtitleXml((int)ri, xml, td.AssetID, res, e2)) { ctx.Log(tr("Aviso: los subtítulos de la bobina ", "Warning: subtitles of reel ") + std::to_string(ri + 1) + tr(" no se trasladaron", " were not carried over") + (e2.empty() ? "" : ": " + e2)); continue; }
    }
    ctx.Log(tr("Escribiendo CPL, PKL, ASSETMAP", "Writing CPL, PKL, ASSETMAP"));
    const bool finished = pkg.Finish(err);
    for (const std::wstring& f : tempFonts) DeleteFileW(f.c_str());
    if (!finished) return false;
    if (s.encrypt) {
        const std::wstring keyFile = KeyFilePathFor(s.folder);
        if (!WriteKeyFile(keyFile, pkg.CplId(), s.title, pkg.Keys(), err)) return false;
        ctx.Log(tr("Claves de contenido guardadas en ", "Content keys saved to ") + WideToUtf8(keyFile) + tr(" (secreto; necesario para hacer KDM)", " (secret; needed to make KDMs)"));
    }
    ctx.Progress(1.0);
    ctx.Log(tr("DCP escrito en ", "DCP written to ") + WideToUtf8(pkg.Folder()));
    return true;
}

bool RewrapDcp(RewrapOptions o, const ToolContext& ctx, std::string& err) {
    PartialOutput partial(o.settings.folder);
    partial.keep = RewrapDcpImpl(o, ctx, err);
    return partial.keep;
}

static bool MakeVersionFileImpl(VersionOptions o, const ToolContext& ctx, std::string& err) {
    if (OutputTouchesSource(o.settings.folder, o.ovFolder, err)) return false;
    DcpInfo in;
    if (!ReadDcp(o.ovFolder, o.cplIndex, in, err)) return false;
    DcpSettings& s = o.settings;
    s.interop = in.interop;
    for (const std::wstring& f : o.subtitles) {   // Interop takes XML, SMPTE takes MXF: the other kind would be written as garbage
        if (f.empty()) continue;
        std::wstring ext = f.size() > 4 ? f.substr(f.size() - 4) : L"";
        for (wchar_t& c : ext) c = (wchar_t)towlower(c);
        if (in.interop != (ext == L".xml")) {
            err = in.interop ? tr("el original es Interop: sus subtítulos nuevos deben ser XML Interop", "the original is Interop: new subtitles must be Interop XML")
                             : tr("el original es SMPTE: sus subtítulos nuevos deben ser MXF SMPTE", "the original is SMPTE: new subtitles must be SMPTE MXF");
            return false;
        }
    }
    s.totalFrames = 0;
    s.frameRate = 0;
    s.canvasWidth = 0;
    s.encrypt = s.contentKey.size() == 16;   // without the key of the original, the referenced assets keep their encryption and new ones stay as they are
    // an encrypted original needs a signed CPL
    bool enc = false;
    for (const DcpReelInfo& r : in.reels) {
        MxfSummary m;
        std::string e;
        if (DescribeMxf(r.picture, m, e) && m.encrypted) enc = true;
    }
    if (enc || s.sign) {
        auto signer = std::make_shared<Signer>();
        if (!LoadOrCreateSigner(*signer, false, err)) { err = tr("certificados: ", "certificates: ") + err; return false; }
        s.signer = signer;
        s.sign = true;
    }
    if (!o.cues.empty()) {   // the reels of the new package follow those of the original
        s.subtitles = o.cues;
        s.frameRate = 0;
        s.totalFrames = 0;
        s.reelStarts.clear();
        for (const DcpReelInfo& r : in.reels) {
            if (s.totalFrames) s.reelStarts.push_back(s.totalFrames);
            s.totalFrames += r.duration;
        }
        MxfSummary m;
        std::string e;
        if (!in.reels.empty() && DescribeMxf(in.reels[0].picture, m, e)) s.frameRate = m.rate;
    }
    MakeDirs(s.folder);
    DcpPackage pkg;
    if (!pkg.Begin(s, err)) return false;
    ctx.Log(tr("Archivo de versión de '", "Version file of '") + in.title + "': " + std::to_string(in.reels.size()) + tr(" bobina(s); imagen", " reel(s); picture") + (o.sound.empty() ? tr(" y sonido", " and sound") : "") + tr(" se referencian, no se copian", " are referenced, not copied"));
    for (size_t i = 0; i < in.reels.size(); ++i) {
        const DcpReelInfo& r = in.reels[i];
        const std::wstring newSnd = i < o.sound.size() ? o.sound[i] : L"";
        const std::wstring newSub = i < o.subtitles.size() ? o.subtitles[i] : L"";
        const std::wstring snd = !newSnd.empty() ? newSnd : r.sound;
        int mask = 1;
        if (!snd.empty() && newSnd.empty()) mask |= 2;
        // the subtitle MXF of the original is referenced when no new one is given; a new one is copied
        std::wstring sub = !newSub.empty() ? newSub : (o.cues.empty() ? r.subtitle : std::wstring());
        if (!sub.empty() && newSub.empty()) mask |= 4;
        if (!newSub.empty() && !in.interop) {
            MxfSummary ms;
            std::string e2;
            if (DescribeMxf(newSub, ms, e2) && ms.frames > r.duration)
                ctx.Log(tr("Aviso: los subtítulos de la bobina ", "Warning: the subtitles of reel ") + std::to_string(i + 1) + tr(" llegan hasta el fotograma ", " run to frame ") + std::to_string(ms.frames) + tr(" pero la bobina tiene ", " but the reel is ") + std::to_string(r.duration) + tr(" fotogramas; los reproductores rechazan subtítulos que sobresalen de su bobina", " frames long; players reject subtitles that extend outside their reel"));
        }
        if (in.interop && !sub.empty()) {   // Interop subtitles are XML: attach them after the picture
            if (!pkg.AddExistingReel(r.picture, snd, L"", err, mask)) return false;
            if (!pkg.AttachSubtitle((int)i, sub, err)) return false;
        } else {
            if (!pkg.AddExistingReel(r.picture, snd, sub, err, mask)) return false;
        }
        ctx.Progress(0.8 * (double)(i + 1) / (double)in.reels.size());
    }
    if (!pkg.Finish(err)) return false;
    if (s.contentKey.size() == 16) {   // the keys of this composition, referenced tracks included, for its KDM
        const std::wstring keyFile = KeyFilePathFor(pkg.Folder());
        if (!WriteKeyFile(keyFile, pkg.CplId(), s.title, pkg.Keys(), err)) return false;
        ctx.Log(tr("Claves de contenido guardadas en ", "Content keys saved to ") + WideToUtf8(keyFile));
    }
    ctx.Progress(1.0);
    ctx.Log(tr("Archivo de versión escrito en ", "Version file written to ") + WideToUtf8(pkg.Folder()) + tr(". Entréguelo junto con el paquete original.", ". Deliver it together with the original package."));
    return true;
}

bool MakeVersionFile(VersionOptions o, const ToolContext& ctx, std::string& err) {
    PartialOutput partial(o.settings.folder);
    partial.keep = MakeVersionFileImpl(o, ctx, err);
    return partial.keep;
}


bool CopyDcpVerified(const std::wstring& src, const std::wstring& destRoot, const ToolContext& ctx, std::string& err) {
    std::wstring from = src;
    while (!from.empty() && (from.back() == L'\\' || from.back() == L'/')) from.pop_back();
    const std::wstring name = from.substr(from.find_last_of(L"\\/") + 1);
    const std::wstring dest = destRoot + L"\\" + name;
    if (OutputTouchesSource(dest, from, err)) return false;
    MakeDirs(dest);
    std::vector<std::wstring> files;
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((from + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(from); return false; }
        do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(fd.cFileName); } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // hashes from every packing list
    std::map<std::wstring, std::string> hashOf;
    {
        std::map<std::string, std::wstring> pathOfId;
        for (const std::wstring& f : files) {
            std::string text;
            if (f.size() < 8 || (_wcsicmp(f.c_str(), L"ASSETMAP") != 0 && _wcsicmp(f.c_str(), L"ASSETMAP.xml") != 0)) continue;
            XNode am;
            std::string e;
            if (!ReadTextFile(from + L"\\" + f, text) || !ParseXml(text, am, e)) continue;
            if (const XNode* list = am.Find("AssetList"))
                for (const XNode& a : list->kids) {
                    const XNode* cl = a.Find("ChunkList");
                    const XNode* ch = cl ? cl->Find("Chunk") : nullptr;
                    if (ch) pathOfId[StripUrn(a.Text("Id"))] = Utf8ToWide(ch->Text("Path"));
                }
        }
        for (const std::wstring& f : files) {
            std::string text, e;
            XNode pk;
            if (f.size() < 4 || _wcsicmp(f.substr(f.size() - 4).c_str(), L".xml") != 0) continue;
            if (!ReadTextFile(from + L"\\" + f, text) || text.find("<PackingList") == std::string::npos || !ParseXml(text, pk, e)) continue;
            if (const XNode* list = pk.Find("AssetList"))
                for (const XNode& a : list->kids) {
                    auto it = pathOfId.find(StripUrn(a.Text("Id")));
                    if (it != pathOfId.end()) hashOf[it->second] = a.Text("Hash");
                }
        }
    }
    ctx.Log(tr("Copiando ", "Copying ") + std::to_string(files.size()) + tr(" archivos a ", " files to ") + WideToUtf8(dest));
    size_t i = 0;
    for (const std::wstring& f : files) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        if (!CopyFileW((from + L"\\" + f).c_str(), (dest + L"\\" + f).c_str(), FALSE)) { err = tr("no se puede copiar ", "cannot copy ") + WideToUtf8(f) + " (error " + std::to_string(GetLastError()) + ")"; return false; }
        ctx.Progress(0.5 * (double)(++i) / (double)files.size());
    }
    // read the copies back and compare with the PKL
    int checked = 0;
    i = 0;
    for (const std::wstring& f : files) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        auto it = hashOf.find(f);
        if (it != hashOf.end() && !it->second.empty()) {
            uint64_t size = 0;
            const std::string h = Sha1Base64File(dest + L"\\" + f, size);
            if (h != it->second) { err = tr("la copia de ", "the copy of ") + WideToUtf8(f) + tr(" no coincide con el hash de la PKL (unidad defectuosa o copia interrumpida)", " does not match the hash in the PKL (bad drive or interrupted copy)"); return false; }
            ++checked;
        }
        ctx.Progress(0.5 + 0.5 * (double)(++i) / (double)files.size());
    }
    ctx.Log(tr("Copiado y verificado: ", "Copied and verified: ") + std::to_string(checked) + tr(" assets coinciden con la PKL", " assets match the PKL"));
    ctx.Progress(1.0);
    return true;
}

namespace {
// Text of the first <tag ...>…</tag> at or after `from`; false when there is none.
bool SetFirstTag(std::string& xml, const std::string& tag, const std::string& value, size_t from = 0) {
    size_t a = xml.find("<" + tag, from);
    while (a != std::string::npos && a + tag.size() + 1 < xml.size() && !strchr("> \t\r\n", xml[a + tag.size() + 1])) a = xml.find("<" + tag, a + 1);
    if (a == std::string::npos) return false;
    const size_t open = xml.find('>', a), close = xml.find("</" + tag + ">", a);
    if (open == std::string::npos || close == std::string::npos || close < open) return false;
    xml.replace(open + 1, close - open - 1, value);
    return true;
}
std::string XmlEscape(const std::string& s) {
    std::string o;
    for (char c : s) { if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else o += c; }
    return o;
}
bool WriteText(const std::wstring& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(text.data(), (std::streamsize)text.size());
    return (bool)f;
}
void ReplaceAll(std::string& s, const std::string& a, const std::string& b) {
    for (size_t p = 0; !a.empty() && (p = s.find(a, p)) != std::string::npos; p += b.size()) s.replace(p, a.size(), b);
}
} // namespace

bool EditDcpMetadata(const std::wstring& folder, const std::wstring& outFolder, const DcpEdit& e, const ToolContext& ctx, std::string& err) {
    if (OutputTouchesSource(outFolder, folder, err)) return false;
    const std::vector<std::wstring> cpls = ListCpls(folder);
    if (cpls.size() != 1) { err = tr("la carpeta debe contener exactamente una lista de composición", "the folder must hold exactly one composition playlist"); return false; }
    std::wstring am = folder + L"\\ASSETMAP.xml";
    if (GetFileAttributesW(am.c_str()) == INVALID_FILE_ATTRIBUTES) am = folder + L"\\ASSETMAP";
    std::string cpl, amText;
    if (!ReadTextFile(cpls[0], cpl) || !ReadTextFile(am, amText)) { err = tr("no se puede leer el DCP", "cannot read the DCP"); return false; }
    if (cpl.find("Signature") != std::string::npos || cpl.find("KeyId") != std::string::npos) { err = tr("los DCP firmados o cifrados no se pueden editar", "signed or encrypted DCPs cannot be edited"); return false; }
    // the packing list: the one the ASSETMAP marks
    XNode root;
    std::string perr;
    if (!ParseXml(amText, root, perr)) { err = "ASSETMAP: " + perr; return false; }
    std::wstring pklName;
    if (const XNode* list = root.Find("AssetList"))
        for (const XNode& a : list->kids)
            if (a.Find("PackingList") && a.Find("ChunkList") && a.Find("ChunkList")->Find("Chunk")) pklName = Utf8ToWide(a.Find("ChunkList")->Find("Chunk")->Text("Path"));
    std::string pkl;
    if (pklName.empty() || !ReadTextFile(folder + L"\\" + pklName, pkl)) { err = tr("no hay lista de empaquetado", "no packing list"); return false; }
    if (pkl.find("Signature") != std::string::npos) { err = tr("los DCP firmados no se pueden editar", "signed DCPs cannot be edited"); return false; }
    if (GetFileAttributesW(outFolder.c_str()) != INVALID_FILE_ATTRIBUTES) { err = tr("la carpeta de salida ya existe", "the output folder already exists"); return false; }
    if (!CreateDirectoryW(outFolder.c_str(), nullptr)) { err = tr("no se puede crear la carpeta de salida", "cannot create the output folder"); return false; }

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((folder + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) { err = tr("no se puede listar el DCP", "cannot list the DCP"); return false; }
    bool ok = true;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (ctx.Cancelled() || !CopyFileW((folder + L"\\" + fd.cFileName).c_str(), (outFolder + L"\\" + fd.cFileName).c_str(), TRUE)) { ok = false; break; }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (!ok) { err = tr("la copia falló o se canceló", "copy failed or cancelled"); return false; }

    auto idOf = [](const std::string& xml) {   // the first <Id> of a document is its own
        const size_t a = xml.find("<Id>"), b = xml.find("</Id>");
        return a == std::string::npos || b == std::string::npos ? std::string() : xml.substr(a + 4, b - a - 4);
    };
    const std::string cplId = idOf(cpl), pklId = idOf(pkl);
    uint8_t raw[16];
    NewUuid(raw);
    const std::string newCpl = UuidUrn(raw);
    NewUuid(raw);
    const std::string newPkl = UuidUrn(raw);
    if (cplId.empty() || pklId.empty()) { err = tr("el DCP no tiene ids", "the DCP has no ids"); return false; }

    if (!e.title.empty()) {   // annotations that only repeated the old title follow the new one (Bv2.1 wants them equal)
        std::string old;
        XNode c;
        std::string pe;
        if (ParseXml(cpl, c, pe)) old = c.Text("ContentTitleText");
        for (std::string* t : {&cpl, &pkl}) {
            const std::string tag = "<AnnotationText>" + XmlEscape(old) + "</AnnotationText>";
            ReplaceAll(*t, tag, "<AnnotationText>" + XmlEscape(e.title) + "</AnnotationText>");
        }
        SetFirstTag(cpl, "ContentTitleText", XmlEscape(e.title));
    }
    if (!e.annotation.empty()) SetFirstTag(cpl, "AnnotationText", XmlEscape(e.annotation));
    if (!e.issuer.empty()) SetFirstTag(cpl, "Issuer", XmlEscape(e.issuer));
    if (!e.creator.empty()) SetFirstTag(cpl, "Creator", XmlEscape(e.creator));
    if (!e.kind.empty()) {
        int n = 0;
        const ContentKindInfo* kinds = ContentKinds(n);
        bool known = false;
        std::string names;
        for (int i = 0; i < n; ++i) { known |= e.kind == kinds[i].name; names += (i ? ", " : "") + std::string(kinds[i].name); }
        if (!known) { err = tr("tipo de contenido no permitido; use uno de: ", "content kind not allowed; use one of: ") + names; return false; }
        SetFirstTag(cpl, "ContentKind", XmlEscape(e.kind));
    }
    for (std::string* t : {&cpl, &pkl, &amText}) { ReplaceAll(*t, cplId, newCpl); ReplaceAll(*t, pklId, newPkl); }

    const std::wstring cplName = cpls[0].substr(cpls[0].find_last_of(L'\\') + 1);
    if (!WriteText(outFolder + L"\\" + cplName, cpl)) { err = tr("no se puede escribir la CPL", "cannot write the CPL"); return false; }
    uint64_t cplSize = 0;
    const std::string cplHash = Sha1Base64File(outFolder + L"\\" + cplName, cplSize);
    size_t at = pkl.find(newCpl);
    if (at == std::string::npos || !SetFirstTag(pkl, "Hash", cplHash, at) || !SetFirstTag(pkl, "Size", std::to_string(cplSize), at)) { err = tr("la lista de empaquetado no incluye la CPL", "the packing list does not list the CPL"); return false; }
    if (!WriteText(outFolder + L"\\" + pklName, pkl)) { err = tr("no se puede escribir la lista de empaquetado", "cannot write the packing list"); return false; }
    for (const auto& item : {std::make_pair(newCpl, cplSize), std::make_pair(newPkl, (uint64_t)pkl.size())}) {
        const size_t p = amText.find(item.first);
        if (p == std::string::npos) continue;
        const size_t len = amText.find("<Length>", p), end = amText.find("</Asset>", p);
        if (len != std::string::npos && len < end) SetFirstTag(amText, "Length", std::to_string(item.second), p);
    }
    if (!WriteText(outFolder + am.substr(am.find_last_of(L'\\')), amText)) { err = tr("no se puede escribir el ASSETMAP", "cannot write the ASSETMAP"); return false; }
    ctx.Log(tr("DCP editado: ", "Edited DCP: ") + WideToUtf8(outFolder));
    ctx.Progress(1.0);
    return true;
}


static bool BundleDcpsImpl(const std::vector<std::wstring>& folders, const std::wstring& outFolder, const std::string& title, const ToolContext& ctx, std::string& err) {
    if (folders.size() < 2) { err = tr("indique al menos dos DCP", "give at least two DCPs"); return false; }
    for (const std::wstring& f : folders) if (OutputTouchesSource(outFolder, f, err)) return false;
    struct Item { std::string id, annotation, hash, size, type, original, path; std::wstring from; };
    std::vector<Item> items;
    std::map<std::string, size_t> byId;
    std::map<std::wstring, bool> usedPath;
    std::string pklNs;
    bool interop = false, signedSource = false;
    int cpls = 0;
    for (size_t d = 0; d < folders.size(); ++d) {
        std::wstring from = folders[d];
        while (!from.empty() && (from.back() == L'\\' || from.back() == L'/')) from.pop_back();
        std::wstring am = from + L"\\ASSETMAP.xml";
        const bool io = GetFileAttributesW(am.c_str()) == INVALID_FILE_ATTRIBUTES;
        if (io) am = from + L"\\ASSETMAP";
        std::string text, perr;
        XNode root;
        if (!ReadTextFile(am, text) || !ParseXml(text, root, perr)) { err = tr("no es un DCP: ", "not a DCP: ") + WideToUtf8(from); return false; }
        if (d == 0) interop = io;
        else if (io != interop) { err = tr("no se pueden juntar DCP Interop y SMPTE en un paquete", "Interop and SMPTE DCPs cannot share a package"); return false; }
        std::map<std::string, std::string> pathOf;
        std::vector<std::string> pklPaths;
        if (const XNode* list = root.Find("AssetList"))
            for (const XNode& a : list->kids) {
                const XNode* cl = a.Find("ChunkList");
                const XNode* ch = cl ? cl->Find("Chunk") : nullptr;
                if (!ch) continue;
                if (a.Find("PackingList")) pklPaths.push_back(ch->Text("Path"));
                else pathOf[StripUrn(a.Text("Id"))] = ch->Text("Path");
            }
        if (pklPaths.empty()) { err = tr("no hay lista de empaquetado: ", "no packing list: ") + WideToUtf8(from); return false; }
        // a DCP whose file names collide with another one's goes into its own subfolder
        bool clash = false;
        for (const auto& a : pathOf)
            if (!byId.count(a.first) && usedPath.count(Utf8ToWide(a.second))) clash = true;
        const std::string sub = clash ? "dcp" + std::to_string(d + 1) + "/" : std::string();
        for (const std::string& pklPath : pklPaths) {
            XNode pk;
            if (!ReadTextFile(from + L"\\" + Utf8ToWide(pklPath), text) || !ParseXml(text, pk, perr)) { err = tr("lista de empaquetado ilegible: ", "unreadable packing list: ") + pklPath; return false; }
            if (pklNs.empty()) pklNs = pk.ns;
            signedSource = signedSource || pk.Find("Signature") != nullptr;
            if (const XNode* list = pk.Find("AssetList"))
                for (const XNode& a : list->kids) {
                    const std::string id = StripUrn(a.Text("Id"));
                    if (byId.count(id)) continue;
                    auto it = pathOf.find(id);
                    if (it == pathOf.end()) { err = tr("un asset de la PKL no está en el ASSETMAP: ", "an asset of the packing list is not in the ASSETMAP: ") + id; return false; }
                    Item x{a.Text("Id"), a.Text("AnnotationText"), a.Text("Hash"), a.Text("Size"), a.Text("Type"), a.Text("OriginalFileName"), sub + it->second, from + L"\\" + Utf8ToWide(it->second)};
                    std::string doc;
                    if (x.type.find("asdcpKind=CPL") != std::string::npos ||
                        (x.type.compare(0, 8, "text/xml") == 0 && ReadTextFile(x.from, doc) && doc.find("<CompositionPlaylist") != std::string::npos)) ++cpls;
                    byId[id] = items.size();
                    usedPath[Utf8ToWide(it->second)] = true;
                    items.push_back(std::move(x));
                }
        }
    }
    if (GetFileAttributesW(outFolder.c_str()) != INVALID_FILE_ATTRIBUTES) { err = tr("la carpeta de salida ya existe", "the output folder already exists"); return false; }
    MakeDirs(outFolder);

    for (size_t i = 0; i < items.size(); ++i) {
        if (ctx.Cancelled()) { err = "cancelled"; return false; }
        std::wstring to = outFolder + L"\\" + Utf8ToWide(items[i].path);
        for (wchar_t& c : to) if (c == L'/') c = L'\\';
        MakeDirs(to.substr(0, to.find_last_of(L'\\')));
        if (!CopyFileW(items[i].from.c_str(), to.c_str(), TRUE)) { err = tr("no se puede copiar ", "cannot copy ") + items[i].path; return false; }
        ctx.Progress((double)(i + 1) / (double)items.size());
    }

    uint8_t raw[16];
    NewUuid(raw);
    const std::string pklId = UuidUrn(raw);
    NewUuid(raw);
    const std::string amId = UuidUrn(raw);
    SYSTEMTIME t;
    GetSystemTime(&t);
    char now[40];
    snprintf(now, sizeof(now), "%04d-%02d-%02dT%02d:%02d:%02d+00:00", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    const std::string name = XmlEscape(title);
    const bool signedDoc = signedSource;
    const std::string dsigNs = " xmlns:dsig=\"http://www.w3.org/2000/09/xmldsig#\"";
    const std::string nsAttr = " xmlns=\"" + pklNs + "\"";

    std::ostringstream pkl;
    pkl << "<PackingList" << nsAttr << (signedDoc ? dsigNs : std::string()) << ">\n  <Id>" << pklId << "</Id>\n  <AnnotationText>" << name << "</AnnotationText>\n  <IssueDate>" << now
        << "</IssueDate>\n  <Issuer>WinDCP</Issuer>\n  <Creator>WinDCP</Creator>\n  <AssetList>\n";
    for (const Item& x : items) {
        pkl << "    <Asset>\n      <Id>" << x.id << "</Id>\n";
        if (!x.annotation.empty()) pkl << "      <AnnotationText>" << XmlEscape(x.annotation) << "</AnnotationText>\n";
        pkl << "      <Hash>" << x.hash << "</Hash>\n      <Size>" << x.size << "</Size>\n      <Type>" << XmlEscape(x.type) << "</Type>\n";
        if (!x.original.empty()) pkl << "      <OriginalFileName>" << XmlEscape(x.original) << "</OriginalFileName>\n";
        pkl << "    </Asset>\n";
    }
    pkl << "  </AssetList>\n";
    std::string pklText;
    if (signedDoc) {
        Signer signer;
        if (!LoadOrCreateSigner(signer, false, err)) return false;
        const std::string head = pkl.str() + SignerElement(signer) + "  ";
        const std::string tail = "\n</PackingList>\n";
        pklText = head + SignEnveloped(head, tail, nsAttr + dsigNs, signer, interop) + tail;
    } else pklText = pkl.str() + "</PackingList>\n";
    const std::string pklName = "PKL_" + pklId.substr(9, 13) + ".xml";
    if (!WriteText(outFolder + L"\\" + Utf8ToWide(pklName), pklText)) { err = tr("no se puede escribir la lista de empaquetado", "cannot write the packing list"); return false; }

    auto chunk = [](const std::string& path, const std::string& len) {
        return "      <ChunkList>\n        <Chunk>\n          <Path>" + XmlEscape(path) + "</Path>\n          <VolumeIndex>1</VolumeIndex>\n          <Offset>0</Offset>\n          <Length>" + len +
               "</Length>\n        </Chunk>\n      </ChunkList>\n";
    };
    const std::string amNs = interop ? "http://www.digicine.com/PROTO-ASDCP-AM-20040311#" : "http://www.smpte-ra.org/schemas/429-9/2007/AM";
    std::ostringstream am;
    am << "<AssetMap xmlns=\"" << amNs << "\">\n  <Id>" << amId << "</Id>\n  <AnnotationText>" << name << "</AnnotationText>\n"
       << (interop ? "" : "  <Creator>WinDCP</Creator>\n") << "  <VolumeCount>1</VolumeCount>\n  <IssueDate>" << now << "</IssueDate>\n  <Issuer>WinDCP</Issuer>\n"
       << (interop ? "  <Creator>WinDCP</Creator>\n" : "") << "  <AssetList>\n    <Asset>\n      <Id>" << pklId << "</Id>\n      <PackingList>true</PackingList>\n"
       << chunk(pklName, std::to_string(pklText.size())) << "    </Asset>\n";
    for (const Item& x : items) am << "    <Asset>\n      <Id>" << x.id << "</Id>\n" << chunk(x.path, x.size) << "    </Asset>\n";
    am << "  </AssetList>\n</AssetMap>\n";
    const std::string volNs = interop ? "http://www.digicine.com/PROTO-ASDCP-AM-20040311#" : "http://www.smpte-ra.org/schemas/429-9/2007/AM";
    if (!WriteText(outFolder + (interop ? L"\\ASSETMAP" : L"\\ASSETMAP.xml"), am.str()) ||
        !WriteText(outFolder + (interop ? L"\\VOLINDEX" : L"\\VOLINDEX.xml"), "<VolumeIndex xmlns=\"" + volNs + "\">\n  <Index>1</Index>\n</VolumeIndex>\n")) { err = tr("no se puede escribir el ASSETMAP", "cannot write the ASSETMAP"); return false; }
    ctx.Log(tr("Paquete escrito con ", "Package written with ") + std::to_string(cpls) + tr(" composiciones y ", " compositions and ") + std::to_string(items.size()) + tr(" archivos", " files"));
    return true;
}

bool BundleDcps(const std::vector<std::wstring>& folders, const std::wstring& outFolder, const std::string& title, const ToolContext& ctx, std::string& err) {
    PartialOutput partial(outFolder);
    partial.keep = BundleDcpsImpl(folders, outFolder, title, ctx, err);
    return partial.keep;
}

bool PictureBitrates(const std::wstring& folder, std::vector<float>& mbit, std::string& err) {
    DcpInfo info;
    if (!ReadDcp(folder, 0, info, err)) return false;
    mbit.clear();
    for (const DcpReelInfo& r : info.reels) {
        ASDCP::JP2K::MXFReader mono;
        ASDCP::JP2K::MXFSReader stereo;
        const std::string path = WideToUtf8(r.picture);
        const bool isMono = ASDCP_SUCCESS(mono.OpenRead(path));
        if (!isMono && ASDCP_FAILURE(stereo.OpenRead(path))) { err = tr("no se puede leer ", "cannot read ") + path; return false; }
        ASDCP::JP2K::PictureDescriptor pd;
        if (ASDCP_FAILURE(isMono ? mono.FillPictureDescriptor(pd) : stereo.FillPictureDescriptor(pd))) { err = tr("no se puede leer ", "cannot read ") + path; return false; }
        const double fps = (double)pd.EditRate.Numerator / pd.EditRate.Denominator;
        auto offset = [&](int64_t i, Kumu::fpos_t& pos) {
            i8_t t = 0, k = 0;
            return ASDCP_SUCCESS(isMono ? mono.LocateFrame((ui32_t)i, pos, t, k) : stereo.LocateFrame((ui32_t)i, pos, t, k));
        };
        for (int64_t f = r.pictureEntry; f < r.pictureEntry + r.duration; ++f) {
            Kumu::fpos_t a = 0, b = 0;
            if (offset(f, a) && offset(f + 1, b) && b > a) mbit.push_back((float)((double)(b - a) * 8.0 * fps / 1e6));
            else mbit.push_back(mbit.empty() ? 0.0f : mbit.back());   // the last frame of a file has no next one
        }
    }
    if (mbit.empty()) { err = tr("no hay fotogramas", "no frames"); return false; }
    return true;
}
