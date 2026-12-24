#include "i18n.h"
#include "dcp_info.h"
#include "j2k_compat.h"
#include "crypto_dcp.h"
#include "util.h"
#include "xml_tree.h"

#include "AS_DCP.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

namespace {

bool Read(const std::wstring& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

// an id without its "urn:uuid:", in lower case
std::string Bare(std::string id) {
    const size_t c = id.rfind(':');
    if (c != std::string::npos) id = id.substr(c + 1);
    for (char& ch : id) ch = (char)tolower((unsigned char)ch);
    return id;
}

uint64_t SizeOf(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

std::string Fixed(double v, int decimals) {
    char b[32];
    snprintf(b, sizeof(b), "%.*f", decimals, v);
    return b;
}

std::string Time(int64_t frames, int fps) {
    fps = std::max(1, fps);
    char b[32];
    snprintf(b, sizeof(b), "%02d:%02d:%02d:%02d", (int)(frames / fps / 3600), (int)(frames / fps / 60 % 60), (int)(frames / fps % 60), (int)(frames % fps));
    return b;
}

std::string SizeText(uint64_t n) { return n >= 1000000000ull ? Fixed((double)n / 1e9, 2) + " GB" : Fixed((double)n / 1e6, 1) + " MB"; }

int CountNamed(const XNode& n, const char* name) {
    int c = n.name == name ? 1 : 0;
    for (const XNode& k : n.kids) c += CountNamed(k, name);
    return c;
}

// The language written inside a subtitle document and how many texts it has. False when it cannot be read
// (damaged, or encrypted and its key is not among `keys`).
bool ReadTimedText(const std::wstring& path, const std::map<std::string, Bytes>& keys, std::string& language, int& cues) {
    std::string xml, err;
    ASDCP::TimedText::MXFReader rd;
    if (!ASDCP_FAILURE(rd.OpenRead(WideToUtf8(path)))) {
        ASDCP::WriterInfo wi;
        rd.FillWriterInfo(wi);
        ASDCP::AESDecContext dec;
        ASDCP::HMACContext mac;
        const bool locked = wi.EncryptedEssence;
        if (locked) {
            const auto k = keys.find(HexString(Bytes(wi.CryptographicKeyID, wi.CryptographicKeyID + 16)));
            if (k == keys.end() || ASDCP_FAILURE(dec.InitKey(k->second.data()))) return false;
            if (wi.UsesHMAC && ASDCP_FAILURE(mac.InitKey(k->second.data(), wi.LabelSetType))) return false;
        }
        if (ASDCP_FAILURE(rd.ReadTimedTextResource(xml, locked ? &dec : nullptr, locked && wi.UsesHMAC ? &mac : nullptr))) return false;
    } else if (!Read(path, xml)) return false;   // Interop: a plain XML file
    XNode root;
    if (!ParseXml(xml, root, err)) return false;
    language = root.Text("Language");
    cues = CountNamed(root, "Subtitle");
    return true;
}

}  // namespace

std::vector<DcpInfoGroup> ReadDcpInfo(const std::wstring& folder, const std::wstring& keyPath) {
    std::vector<DcpInfoGroup> out;
    std::wstring dir = folder;
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
    std::string text, err;
    XNode am;
    if (!(Read(dir + L"ASSETMAP.xml", text) || Read(dir + L"ASSETMAP", text)) || !ParseXml(text, am, err)) return out;
    const std::string standard = am.ns.find("digicine") != std::string::npos ? "Interop" : "SMPTE";

    std::map<std::string, std::wstring> paths;
    XNode cpl;
    int compositions = 0;
    bool haveCpl = false;
    if (const XNode* list = am.Find("AssetList"))
        for (const XNode& a : list->kids) {
            const XNode* ch = a.Find("ChunkList") ? a.Find("ChunkList")->Find("Chunk") : nullptr;
            if (ch) paths[Bare(a.Text("Id"))] = dir + Utf8ToWide(ch->Text("Path"));
        }
    for (const auto& p : paths) {
        const std::wstring& f = p.second;
        if (f.size() < 4 || _wcsicmp(f.c_str() + f.size() - 4, L".xml") != 0 || SizeOf(f) > 4000000) continue;
        XNode doc;
        if (!Read(f, text) || !ParseXml(text, doc, err) || doc.name != "CompositionPlaylist") continue;
        ++compositions;
        if (!haveCpl) { cpl = doc; haveCpl = true; }
    }
    const XNode* reels = haveCpl ? cpl.Find("ReelList") : nullptr;
    if (!reels || reels->kids.empty()) return out;

    std::map<std::string, Bytes> keys;   // by key id
    {
        Bytes cplId;
        std::string title, e;
        std::vector<ContentKey> list;
        if (ReadKeyFile(KeyFilePathFor(folder), cplId, title, list, e))
            for (const ContentKey& k : list) keys[HexString(k.keyId)] = k.key;
        list.clear();
        if (!keyPath.empty() && ReadContentKeys(keyPath, cplId, title, list, e))
            for (const ContentKey& k : list) keys[HexString(k.keyId)] = k.key;
    }

    const std::string missing = tr("no está en esta carpeta (versión: está en el original)", "not in this folder (version file: it is in the original)");
    const std::string unread = tr("ilegible", "unreadable");

    int fps = 24, width = 0, height = 0, channels = 0, rate = 0, bits = 0;
    int64_t frames = 0;
    double pictureBits = 0.0, pictureSeconds = 0.0;
    bool stereo = false, encrypted = false, sound = false, pictureFound = false;
    std::vector<std::string> markers, soundLanguages;
    struct Text { std::string kind, language; int cues = 0; bool readable = false, present = false; };
    std::vector<Text> texts;

    for (const XNode& reel : reels->kids) {
        const XNode* al = reel.Find("AssetList");
        if (!al) continue;
        std::map<std::string, int> seen;   // the n-th track of each kind carries on from reel to reel
        for (const XNode& a : al->kids) {
            const auto it = paths.find(Bare(a.Text("Id")));
            const std::wstring file = it == paths.end() ? std::wstring() : it->second;
            if (!a.Text("KeyId").empty()) encrypted = true;
            if (a.name == "MainPicture" || a.name == "MainStereoscopicPicture") {
                stereo = a.name != "MainPicture";
                int n = 0, d = 0;
                if (std::sscanf(a.Text("EditRate").c_str(), "%d %d", &n, &d) == 2 && n > 0 && d > 0) fps = n / d;
                frames += std::strtoll(a.Text("Duration").c_str(), nullptr, 10);
                if (file.empty()) continue;
                ASDCP::JP2K::PictureDescriptor pd;
                bool ok = false;
                ASDCP::EssenceType_t et = ASDCP::ESS_UNKNOWN;
                ASDCP::EssenceType(WideToUtf8(file), et);
                if (et == ASDCP::ESS_JPEG_2000_S) {
                    ASDCP::JP2K::MXFSReader rd;
                    ok = !ASDCP_FAILURE(rd.OpenRead(WideToUtf8(file))) && !ASDCP_FAILURE(rd.FillPictureDescriptor(pd));
                } else {
                    ASDCP::JP2K::MXFReader rd;
                    ok = !ASDCP_FAILURE(rd.OpenRead(WideToUtf8(file))) && !ASDCP_FAILURE(rd.FillPictureDescriptor(pd));
                }
                if (!ok) continue;
                pictureFound = true;
                width = (int)pd.StoredWidth;
                height = (int)pd.StoredHeight;
                const int64_t whole = std::strtoll(a.Text("IntrinsicDuration").c_str(), nullptr, 10);
                if (whole > 0) { pictureBits += (double)SizeOf(file) * 8.0; pictureSeconds += (double)whole / std::max(1, fps); }
            } else if (a.name == "MainSound") {
                sound = true;
                ASDCP::PCM::MXFReader rd;
                ASDCP::PCM::AudioDescriptor ad;
                if (file.empty() || ASDCP_FAILURE(rd.OpenRead(WideToUtf8(file))) || ASDCP_FAILURE(rd.FillAudioDescriptor(ad))) continue;
                channels = (int)ad.ChannelCount;
                bits = (int)ad.QuantizationBits;
                rate = ad.AudioSamplingRate.Denominator ? ad.AudioSamplingRate.Numerator / ad.AudioSamplingRate.Denominator : 0;
            } else if (a.name == "MainSubtitle" || a.name == "ClosedCaption" || a.name == "MainClosedCaption") {
                const std::string kind = a.name == "MainSubtitle" ? "sub" : "cc";
                const int nth = seen[kind]++;
                Text* t = nullptr;
                int found = 0;
                for (Text& x : texts)
                    if (x.kind == kind && found++ == nth) t = &x;
                if (!t) { texts.push_back({kind, a.Text("Language")}); t = &texts.back(); }
                if (file.empty()) continue;
                t->present = true;
                std::string inside;
                int cues = 0;
                if (ReadTimedText(file, keys, inside, cues)) { t->readable = true; t->cues += cues; if (t->language.empty()) t->language = inside; }
            } else if (a.name == "MainMarkers") {
                if (const XNode* list = a.Find("MarkerList"))
                    for (const XNode& k : list->kids) markers.push_back(k.Text("Label"));
            }
        }
    }

    std::string area, soundConfig;
    for (const XNode& reel : reels->kids)
        if (const XNode* al = reel.Find("AssetList"))
            if (const XNode* meta = al->Find("CompositionMetadataAsset")) {
                if (const XNode* act = meta->Find("MainPictureActiveArea"))
                    area = act->Text("Width") + " x " + act->Text("Height");
                soundConfig = meta->Text("MainSoundConfiguration");
                if (const XNode* mca = meta->Find("MCASubDescriptors"))
                    for (const XNode& d : mca->kids) {
                        const std::string lang = d.Text("RFC5646SpokenLanguage");
                        if (!lang.empty() && std::find(soundLanguages.begin(), soundLanguages.end(), lang) == soundLanguages.end()) soundLanguages.push_back(lang);
                    }
                break;
            }

    auto join = [](const std::vector<std::string>& v) {
        std::string s;
        for (const std::string& x : v) s += (s.empty() ? "" : ", ") + x;
        return s;
    };
    const std::string yes = tr("Sí", "Yes"), no = tr("No", "No");

    DcpInfoGroup g{tr("Composición", "Composition"), {}};
    g.rows.push_back({tr("Título", "Title"), cpl.Text("ContentTitleText")});
    std::string kind = cpl.Text("ContentKind");
    g.rows.push_back({tr("Estándar", "Standard"), standard + (kind.empty() ? std::string() : " · " + kind)});
    g.rows.push_back({tr("Duración", "Duration"), Time(frames, fps) + " · " + std::to_string(frames) + tr(" fotogramas · ", " frames · ") + std::to_string(reels->kids.size()) + tr(" bobina(s)", " reel(s)")});
    uint64_t total = 0;
    for (const auto& p : paths) total += SizeOf(p.second);
    g.rows.push_back({tr("Tamaño", "Size"), SizeText(total)});
    g.rows.push_back({tr("Cifrado", "Encrypted"), encrypted ? yes : no});
    g.rows.push_back({tr("Firmado", "Signed"), cpl.Find("Signature") ? yes : no});
    if (!cpl.Text("Creator").empty()) g.rows.push_back({tr("Creado con", "Made with"), cpl.Text("Creator")});
    if (!cpl.Text("IssueDate").empty()) g.rows.push_back({tr("Fecha", "Date"), cpl.Text("IssueDate").substr(0, 10)});
    if (compositions > 1) g.rows.push_back({tr("Composiciones", "Compositions"), std::to_string(compositions) + tr(" (se muestra la primera)", " (the first one is shown)")});
    out.push_back(g);

    g = {tr("Imagen", "Picture"), {}};
    if (pictureFound && height > 0) {
        const double ratio = (double)width / height;
        const bool flat = (width == 1998 && height == 1080) || (width == 3996 && height == 2160);
        const bool scope = (width == 2048 && height == 858) || (width == 4096 && height == 1716);
        const bool full = (width == 2048 && height == 1080) || (width == 4096 && height == 2160);
        g.rows.push_back({tr("Resolución", "Resolution"), std::to_string(width) + " x " + std::to_string(height) + " · " + (width > 2048 ? "4K" : "2K")});
        g.rows.push_back({tr("Relación de aspecto", "Aspect ratio"), Fixed(ratio, 2) + ":1" + (flat ? " · Flat" : scope ? " · Scope" : full ? " · Full container" : "")});
        if (!area.empty()) g.rows.push_back({tr("Área activa", "Active area"), area});
    } else g.rows.push_back({tr("Archivo", "File"), missing});
    g.rows.push_back({tr("Fotogramas por segundo", "Frames per second"), std::to_string(fps)});
    if (pictureSeconds > 0) g.rows.push_back({tr("Bitrate medio", "Average bit rate"), Fixed(pictureBits / pictureSeconds / 1e6, 1) + " Mbit/s"});
    g.rows.push_back({tr("Códec", "Codec"), std::string("JPEG 2000") + (stereo ? " · 3D" : " · 2D")});
    out.push_back(g);

    g = {tr("Sonido", "Sound"), {}};
    if (!sound) g.rows.push_back({tr("Pista", "Track"), tr("sin sonido", "no sound")});
    else if (!channels) g.rows.push_back({tr("Pista", "Track"), missing});
    else {
        g.rows.push_back({tr("Canales en el MXF", "Channels in the MXF"), std::to_string(channels)});
        if (!soundConfig.empty()) g.rows.push_back({tr("Configuración", "Configuration"), soundConfig});
        g.rows.push_back({tr("Formato", "Format"), "PCM " + std::to_string(bits) + " bit · " + Fixed(rate / 1000.0, 0) + " kHz"});
        if (!soundLanguages.empty()) g.rows.push_back({tr("Idioma hablado", "Spoken language"), join(soundLanguages)});
    }
    out.push_back(g);

    g = {tr("Subtítulos y closed captions", "Subtitles and closed captions"), {}};
    int subs = 0, ccs = 0;
    for (const Text& t : texts) {
        const bool cc = t.kind == "cc";
        const std::string label = (cc ? "CC " + std::to_string(++ccs) : tr("Subtítulos ", "Subtitles ") + std::to_string(++subs));
        std::string value = t.language.empty() ? tr("idioma sin declarar", "language not declared") : t.language;
        value += " · " + (!t.present ? missing : !t.readable ? (encrypted ? tr("cifrado: falta una clave válida", "encrypted: a valid key is missing") : unread) : std::to_string(t.cues) + (t.cues == 1 ? tr(" texto", " text") : tr(" textos", " texts")));
        g.rows.push_back({label, value});
    }
    if (texts.empty()) g.rows.push_back({tr("Pistas", "Tracks"), tr("ninguna (puede haber subtítulos quemados en la imagen)", "none (subtitles may be burnt into the picture)")});
    out.push_back(g);

    if (!markers.empty()) out.push_back({tr("Marcadores", "Markers"), {{"CPL", join(markers)}}});
    return out;
}
