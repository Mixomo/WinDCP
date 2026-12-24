// Writes a DCI Digital Cinema Package: JPEG 2000 picture and 24-bit PCM sound in SMPTE MXF
// (through asdcplib), plus CPL, PKL, ASSETMAP and VOLINDEX XML files. Long programmes are split
// into reels of `reelFrames` frames each; every reel has its own picture and sound MXF.
#pragma once

#include "crypto_dcp.h"

#include <cstddef>
#include <functional>
#include <cstdint>
#include <memory>
#include <map>
#include <string>
#include <vector>

// One subtitle cue on the DCP timeline (absolute frames of the programme).
struct SubtitleCue {
    int64_t startFrame = 0;
    int64_t endFrame = 0;     // exclusive
    std::string text;         // may contain newlines
};

// A further closed caption track (another language) next to the main one.
struct CaptionTrack { std::string language = "es"; std::vector<SubtitleCue> cues; };

// Look of the subtitles (SMPTE 428-7 / Interop DCSubtitle).
struct SubtitleStyle {
    int size = 42;                // points (1/72 in of an 11 in tall screen)
    uint32_t rgb = 0xFFFFFF;      // text colour
    bool italic = false;
    int effect = 1;               // 0 none, 1 border, 2 shadow
    int valign = 0;               // 0 bottom, 1 top, 2 centre
    int halign = 1;               // 0 left, 1 centre, 2 right
    double vPosition = 8.0;       // percent of the picture height from the reference edge
    std::string language = "en";  // RFC 5646 tag
    uint32_t effectRgb = 0x000000;   // colour of the border or shadow
    double hPosition = 0.0;       // percent of the picture width from the aligned edge (centre: offset to the right)
    double lineSpacing = 100.0;   // percent of the normal distance between lines
    double stretch = 1.0;         // horizontal scale of the text (AspectAdjust)
    double fadeIn = 0.0;          // seconds
    double fadeOut = 0.0;         // seconds
    std::wstring fontPath;        // optional TrueType/OpenType file: embedded (SMPTE) or copied next to the XML (Interop)
};

// Allowed <ContentKind> values (SMPTE 429-7 / Interop CPL) and their DCNC abbreviations.
struct ContentKindInfo { const char* name; const char* dcnc; const char* scope; };   // scope: ContentKind attribute, null for SMPTE 429-7
const ContentKindInfo* ContentKinds(int& count);

// Descriptive metadata of the composition (SMPTE 429-16 CompositionMetadataAsset, CPL ratings and languages) and the data of the ISDCF name.
struct DcpMetadata {
    std::string fullTitle;                    // FullContentTitleText (empty = the title)
    std::string titleLanguage = "en";         // language of the title
    std::string audioLanguage;                // language of the sound (CPL <Language> of MainSound, SMPTE); empty = not stated
    std::string releaseTerritory;             // region of release: ISO 3166 alpha-2 ("US") or UN M.49 ("826"); empty = not stated
    int versionNumber = 1;                    // version of the composition
    int versionStatus = 0;                    // 0 final, 1 temp, 2 pre-release
    std::string chain, distributor, facility, studio;   // chain / distributor / facility of the CPL; the studio only goes into the ISDCF name
    double luminance = 0.0;                   // intended screen luminance; 0 = not stated
    int luminanceUnit = 0;                    // 0 foot-lambert, 1 candela per square metre
    std::vector<std::pair<std::string, std::string>> ratings;   // (agency URI, label); more than one is allowed
    std::vector<std::string> altVersions;     // extra ContentVersion labels (AlternateContentVersionList)
    bool redBand = false;                     // ISDCF flags
    bool twoDOfThreeD = false;
    bool openCaptions = false;                // the burned-in text is captions for the hearing impaired (OCAP)
};

struct DcpSettings {
    std::wstring folder;          // output folder (created)
    bool interop = false;         // false = SMPTE, true = Interop (MXF labels, XML namespaces, file names)
    std::string contentKind = "feature";
    std::string issuer = "WinDCP";
    std::string creator = "WinDCP";
    std::string annotation;       // CPL AnnotationText (default: title)
    std::string contentVersion;   // ContentVersion LabelText (default: title)
    std::string ratingAgency;     // e.g. http://www.mpaa.org/2003-ratings  (empty = no rating)
    std::string ratingLabel;      // e.g. PG-13
    SubtitleStyle subStyle;
    std::string fullTitle;        // CompositionMetadataAsset FullContentTitleText (default: title)
    std::vector<std::pair<std::string, int64_t>> markers;   // extra markers (FFEC, FFMC, ...) as frames on the DCP timeline
    std::map<std::string, std::string> markerNotes;         // optional AnnotationText of a marker, by its label
    bool encrypt = false;         // AES-128 essence encryption + HMAC (SMPTE only); implies signing
    bool filesByTitle = false;    // CPL, PKL and MXF file names carry the title
    bool noMca = false;           // no MCA channel labels, for old servers that reject them (not Bv2.1)
    int clearTracks = 0;          // with encrypt: tracks left unencrypted (1 picture, 2 sound, 4 timed text)
    Bytes contentKey;             // version files of an encrypted original: its key, reused for the new tracks
    bool sign = false;            // signed CPL and PKL (SMPTE only)
    std::shared_ptr<Signer> signer;   // certificate chain and key used to sign
    std::string title;            // content title (CPL, folder name)
    int frameRate = 24;           // edit rate, frames per second
    int canvasWidth = 2048;       // stored picture size
    int canvasHeight = 1080;
    int activeWidth = 0, activeHeight = 0;   // MainPictureActiveArea; 0 = the whole stored picture
    bool is4k = false;
    DcpMetadata meta;
    bool stereo = false;          // stereoscopic 3D: WritePicture is called twice per frame, left eye first
    int64_t totalFrames = 0;      // expected length, written to the headers
    int64_t reelFrames = 0;       // frames per reel; 0 = one reel for the whole programme
    std::vector<int64_t> reelStarts;   // when not empty: the programme frame at which reels 2, 3, ... start (overrides reelFrames)
    int soundRate = 48000;        // 48000 or 96000 Hz
    int soundChannels = 6;        // channels of the sound MXF: 6 (5.1), 8 (5.1 + HI / VI-N) or 16 (7.1); see audio_tools.h
    bool soundHi = false, soundVi = false;   // channel 7 / 8 carry hearing impaired / audio description sound
    std::vector<SubtitleCue> subtitles;   // timed text, split per reel when written
    std::vector<SubtitleCue> captions;    // closed captions (timed text on their own track), split per reel when written
    std::string captionLanguage = "en";   // RFC 5646 tag of the closed captions
    std::vector<CaptionTrack> extraCaptions;
    bool sevenOne = false;      // the programme is 7.1 (needed once the file has 16 channels for another reason)
    std::string signLanguage;   // RFC 5646 tag of the sign language video in channel 15; empty = none
};

class DcpPackage {
public:
    DcpPackage();
    ~DcpPackage();

    bool Begin(const DcpSettings& settings, std::string& err);
    // One JPEG 2000 codestream per frame, in order (stereoscopic: left, right, left, right ...). Starts a new reel when the reel is full.
    std::string SoundConfiguration() const;
    // Size of the picture inside the container, for MainPictureActiveArea (0 = the whole container).
    void SetActiveArea(int width, int height) { m_settings.activeWidth = width; m_settings.activeHeight = height; }
    std::string SoundLabelString() const;
    bool WritePicture(const std::vector<uint8_t>& codestream, std::string& err);
    // `frames` frames of interleaved S32 samples (settings.soundChannels channels) at settings.soundRate.
    bool WriteSound(const int32_t* samples, size_t frames, std::string& err);
    // Closes the MXF files and writes the XML. Call once, after the last frame.
    bool Finish(std::string& err);

    // Adds a reel made of MXF files that already exist (copied into the folder). The frame rate, canvas size and sound channels of
    // the package are taken from the files; `snd` and `sub` may be empty. Used by the assemble tool; call between Begin and Finish.
    // `refMask` (1 picture, 2 sound, 4 subtitles): those files are NOT copied; 8 = keep the package settings (resuming an interrupted package): the CPL points to them (a version file / supplemental package); they stay out of the
    // PKL and ASSETMAP of the new folder and must be delivered with the original package.
    bool AddExistingReel(const std::wstring& pic, const std::wstring& snd, const std::wstring& sub, std::string& err, int refMask = 0);
    // Subtitle asset for reel `index` (0-based, after its picture exists): an SMPTE subtitle MXF, or an Interop XML (its font is copied too).
    bool AttachSubtitle(int index, const std::wstring& path, std::string& err);
    // SMPTE subtitle for reel `index` written as a new MXF from its XML and resources (fonts, images). It is encrypted with the key of
    // the package when the package is encrypted. `resourceId` of each resource is the id the XML refers to; `type` is the asdcplib MIME type.
    struct SubResource { uint8_t id[16]; int type; std::vector<uint8_t> data; };
    bool AttachSubtitleXml(int index, const std::string& xml, const uint8_t xmlResourceId[16], const std::vector<SubResource>& resources, std::string& err);
    // For an aborted conversion that will be continued: closes the MXF files of the unfinished reel so that they can be read.
    // `frames` is 0 when that reel holds nothing. The package cannot be written to afterwards.
    bool Suspend(std::string& picFile, std::string& sndFile, int64_t& frames, std::string& err);
    // Carries on the unfinished reel in the files of an earlier run (full paths): keeps their first `frames` frames where
    // they are, drops what follows, and writes behind them. Call it where that reel would start. Unencrypted packages only.
    // `go` is only asked (with the frame reached) when the file has no index and has to be walked; false stops (err empty).
    bool Resume(const std::wstring& pic, const std::wstring& snd, int64_t frames, std::string& err,
                const std::function<bool(int64_t)>& go = {});
    // Called when a reel's MXF files are complete (index, picture file, sound file, frames), before the next reel starts.
    void SetReelClosedCallback(std::function<void(int, const std::string&, const std::string&, int64_t)> cb);
    // First programme frame of reel k, and its length (the last reel runs to totalFrames).
    int64_t ReelStart(int64_t k) const;
    int64_t ReelLength(int64_t k) const;
    const std::wstring& Folder() const { return m_settings.folder; }
    int64_t FramesWritten() const { return m_framesWritten; }
    int ReelCount() const;
    // Content keys and CPL id of an encrypted package (valid after Finish).
    std::vector<ContentKey> Keys() const;
    Bytes CplId() const;
    Bytes ContentKeyValue() const;   // the AES key shared by the encrypted assets (empty when nothing is encrypted)
    struct Impl;   // implementation type, visible to the file-local helpers in dcp_package.cpp

private:
    bool StartReelIfFull(std::string& err);
    bool DescribePicture(std::string& err);
    bool OpenPicture(std::string& err, bool keep);
    bool OpenSound(std::string& err, bool keep);
    std::unique_ptr<Impl> m_impl;
    DcpSettings m_settings;
    int64_t m_framesWritten = 0;
};
