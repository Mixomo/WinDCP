<div align="center">

<img src="res/windcp-logo.png" alt="WinDCP" width="420">

<p><b>Offline DCP creation, playback and verification for Windows, with NVIDIA GPU acceleration.</b></p>

<p>
  <img alt="Windows x64" src="https://img.shields.io/badge/Windows-x64-2C2D31?style=flat-square&logo=windows&logoColor=white">
  <img alt="CUDA and nvJPEG2000" src="https://img.shields.io/badge/GPU-CUDA%20%7C%20nvJPEG2000-76B900?style=flat-square&logo=nvidia&logoColor=white">
  <img alt="English | Español" src="https://img.shields.io/badge/UI-English%20%7C%20Espa%C3%B1ol-60CDFF?style=flat-square">
  <img alt="GPL-3.0-or-later" src="https://img.shields.io/badge/license-GPL--3.0--or--later-2C2D31?style=flat-square">
</p>

<p><b>English</b> &nbsp;·&nbsp; <a href="README.es.md">Español</a></p>

<img src="res/screenshots/en/main.png" alt="WinDCP converter" width="860">

</div>

## Overview

A **DCP** (*Digital Cinema Package*) is the set of files played by a cinema projector. WinDCP turns a video file, an image
sequence or an edited programme into an SMPTE or Interop DCP, plays it back and checks it. All processing happens on the
local computer; the application has no network features.

Colour conversion and scaling run on **CUDA**, and JPEG 2000 is encoded and decoded on the GPU with **nvJPEG2000**. Without
a compatible GPU the CPU is used instead (OpenJPEG and FFmpeg). WinDCP is aimed at personal, student and independent
productions.

> [!IMPORTANT]
> WinDCP is not certified, and its DCPs and KDMs have not been validated on a cinema server. Test every DCP at the venue
> before a screening or delivery.

## Highlights

| | |
|---|---|
| **Three programs** | A full converter, a standalone player and a standalone verifier. |
| **GPU acceleration** | NVDEC video decoding, CUDA colour processing and nvJPEG2000 for JPEG 2000. |
| **Timeline** | Trim, cut and arrange clips, sound, subtitles, markers and reels. |
| **Sound** | 5.1 and 7.1, channel matrix, loudness analysis, upmix, HI and VI-N tracks. |
| **Text** | Subtitles, closed captions, burned-in subtitles and sign language video. |
| **Security** | AES-128 encryption, signatures, KDM and DKDM. |
| **Interface** | Dark theme, English and Spanish: follows the Windows display language, or the one chosen in each program. |

## Programs

| Program | Purpose |
|---|---|
| `WinDCP.exe` | Converter with monitor, timeline, player, DCP tools and verification. |
| `WinDCPPlayer.exe` | DCP player: picture, sound, subtitles, closed captions, KDM / OV, playlist and full screen. |
| `WinDCPVerifier.exe` | DCP verifier: verdict, list of errors and warnings, and HTML report. |

The three programs share their settings, including the interface language.

## Requirements

| | |
|---|---|
| **OS** | 64-bit Windows |
| **GPU** (optional) | NVIDIA GPU, GeForce RTX 20 / GTX 16 series or later, with a current driver |
| **Disk space** | Up to about 110 GB per hour of film at 250 Mbit/s. A fast disk is recommended |

WinDCP was developed, compiled and tested on a PC with Windows 11 x64, an Intel Core i7-12700K and an NVIDIA GeForce RTX
3090.

## Getting started

1. Extract `WinDCP-1.0.0-win-x64.zip` to any folder. The package is portable: there is no installer and nothing else to
   install. Settings are stored in `%APPDATA%\WinDCP`.
2. Run the program required.

**Create a DCP**

1. In `WinDCP.exe`, choose the source file on the **Source** tab, or drag it onto the window, and enter a title. Video,
   subtitle and project files and DCP folders can be dropped.
2. On **Picture**, review the container (Flat, Scope or Full), the resolution and the frame rate.
3. On **Sound** and **Subtitles**, choose the tracks.
4. On **Create DCP**, read the delivery check and start the conversion.

The finished package is verified automatically, and a cover sheet (`<DCP folder>_SHEET.txt`) is written next to it. The result of the verification is added at the end of the sheet; packages without one (sheet switched off, version files) get `<DCP folder>_VERIFICATION.txt`. See [Delivered folder](#delivered-folder) for every file written.

**Play or verify a DCP:** drop its folder on `WinDCPPlayer.exe` or `WinDCPVerifier.exe`.

## Features

### Converter

- **Sources:** any video or audio readable by FFmpeg, still images and image sequences (PNG, JPEG, TIFF, BMP, DPX, EXR,
  WebP), or another DCP, which is copied without re-encoding. It can be cut, reordered and
  faded on the timeline; only black and faded pictures are encoded again, and volume and mutes apply to it.
- **Picture:** Cinema 2K / 4K JPEG 2000, 12-bit DCI XYZ; Flat, Scope and Full containers; scaling, cropping (manual or
  automatic), deinterlacing, rotation and non-square pixels; 2D and 3D; `.cube` / `.3dl` LUTs, gamma, gamut, colour
  adjustments, fades and FFmpeg filters.
- **Sound:** 48 or 96 kHz, 24-bit PCM, 5.1 and 7.1 DS with MCA labels; channel matrix, gain, delay, normalisation,
  loudness analysis (LUFS, Leq(m), true peak), upmix, HI and VI-N tracks.
- **Loudness levelling:** evens out large differences in dynamic range in two passes (gentle, medium or strong), on the
  sum of the channels or channel by channel, with a target loudness, a peak ceiling and a before / after preview. ISDCF
  sets no loudness target for features: use the one the venue or festival asks for.
- **Text:** SRT, WebVTT, ASS, XML or MXF subtitles with style, font and language; any number of further languages, each as a version
  file (VF) that keeps the closed caption tracks; bilingual tracks; closed captions; burned-in subtitles (including PGS and DVD); sign language video. Overlapping blocks are marked on
  the timeline and can be fixed one by one or all at once, into a new .srt that leaves the original untouched.
- **Package:** SMPTE or Interop, metadata, ratings, ISDCF naming, reels and markers (FFOC, FFMC, FFEC and others).
- **Encryption:** AES-128 with signed CPL and PKL, KDM, DKDM and a database of venues with their time zones.

### Monitor and timeline

- A monitor that stays visible on every page, in **Programme** mode (the source with the current settings) or **DCP** mode
  (the finished package), with video scope and safe-area guides. The Programme monitor plays picture and sound.
- **Multichannel monitoring:** on an output that Windows has set up as 5.1 or 7.1, both monitor modes and the player send
  each DCP channel to its own speaker; on a stereo output the channels are folded down. HI and VI-N are not played.
- A stereo source needs no 2.0 setting: it goes to L and R of a 5.1 DCP and the other channels stay silent.
- **Solo and mute:** every sound track on the timeline and every mixer channel has S and M. Mute (M) silences the channel
  in the DCP; solo (S) is for listening only and leaves the DCP untouched.
- **Log:** one card per problem, in plain words, with the technical detail ready to copy and a link to
  [GitHub issues](https://github.com/Mixomo/WinDCP/issues).
- **Notification sounds:** a different one for each kind of notice and for a conversion that ends, pauses, is aborted or
  fails. They can be auditioned and switched off in Settings.
- Opening a DCP in the monitor loads it on the timeline read-only. To edit it, import its folder from **Source**. A video
  file and a DCP cannot be loaded at the same time; WinDCP asks before replacing one with the other.
- Full screen shows playback controls, with a fade, when the pointer is near the bottom edge; the arrow keys step one
  frame.
- The timeline starts folded; the arrow beside its name unfolds it.
- Non-linear timeline: trim, cut, move and leave gaps; snapping; linked or unlinked sound; subtitle tracks, markers and
  reel cuts; undo; a padlock that locks it against changes. A DCP opened read-only can be browsed from it.
- Channel and master level meters in the monitor and, on demand, beside the tracks: green, yellow, orange and red by level;
  a clipped channel is named and its reading stays red until cleared.
- Audio mixer with a post-fader gain per channel and a master, applied to what is heard and to the DCP.
- Subtitle style preview with the font that goes into the DCP, as framed in the DCP or as large text, on several
  backgrounds.

### Guidance

- A step-by-step assistant lists errors and advice for the current project, takes you to each setting and counts what is
  done. Language, territory and rating fields offer the usual codes and also accept typed text.

### Projects and tools

- Projects (`.wdcp`), a built-in **Starting point (standard DCP)** preset (SMPTE, 2K, 24 fps, Flat or Scope according to the
  picture, 250 Mbit/s, 5.1 at 48 kHz, not encrypted, ISDCF name), user presets, batch queue and resumption of interrupted conversions.
- Built-in tools: J2K + WAV to DCP, MXF extraction, assembly, rewrap, version files (VF), combine, verified copy, metadata
  editing, export to MP4 / ProRes / WAV / PNG / TIFF / DPX, and certificates.

### Player

- SMPTE and Interop DCPs, encrypted DCPs (with a KDM or `_KEYS.txt`) and version files with their original (OV).
- Subtitles and closed captions, per-channel meters, scope (luma, RGB, vectorscope), go to timecode, selectable sound
  output, playlist and full screen on a chosen display.

| Key | Action |
|---|---|
| `Space` | Play / pause |
| `←` `→` | One frame (with `Shift`, one second) |
| `Home` | Go to the start |
| `F` | Full screen |
| `Esc` | Leave full screen |
| `Ctrl+O` | Choose a folder (WinDCP Player) |

### Verifier

Checks ASSETMAP, PKL and CPL; file sizes and SHA-1 hashes; MXF files; the JPEG 2000 profile and bit rate; sound (with a
warning for silent or clipping tracks); subtitles and closed captions; signatures; and SMPTE Bv2.1 and ISDCF rules.

- Verdict: **passed**, **passed with warnings** or **failed**.
- Filters for errors, warnings and details; copy of the result; HTML report with the bit rate of each reel.
- Progress bar with frames checked, time elapsed and left; pause and cancellation (`Esc`). Picture and hashes are checked in parallel.
- **DCP information** as soon as the folder is chosen: title, duration, size, encryption, resolution, aspect ratio, frame rate,
  average bit rate, sound channels and configuration, subtitle and caption tracks, and markers.
- Signatures written by WinDCP are checked; those of other programs are reported as present but not checked.

The verifier is not a certified validator and does not check KDMs. It cannot tell whether the source picture or sound was
interpreted correctly when the DCP was made; that requires watching and listening to it.

## Detailed guide

This guide follows the interface from top to bottom. Names are written as they appear on screen in English. Hovering a
control shows a short explanation of it.

<details>
<summary><b>The window</b></summary>

| Area | What it holds |
|---|---|
| **Side bar** (left) | The pages: **Project**, **Queue**, **Tools**, **Good practices**, **Settings**, **About** and **Log**, with the version below. A green dot on **Good practices** signals tips for the current project. |
| **Page** (centre) | The settings of the chosen page. **Project** is divided into eight tabs, meant to be gone through in order: Source, Picture, Sound, Subtitles, Package, Reels, Metadata and Create DCP. |
| **Monitor** (right) | Stays visible on every page. Drag its left edge to resize it. |
| **Timeline** (bottom) | Shown on **Project**. It starts folded; the arrow beside its name unfolds it, and its top edge changes its height. |

While a conversion runs, a small progress bar appears at the top; clicking it goes to **Create DCP**.

Number fields have **−** and **+** buttons: hold them to repeat, with `Ctrl` for big steps.

</details>

<details>
<summary><b>Project bar: projects and presets</b></summary>

| Control | Use |
|---|---|
| **Project** list | Recent projects (`.wdcp`). **Save as...** makes a copy under another name. |
| New project / Open project / Save project | The three buttons beside the list. `Ctrl+S` saves. |
| **Preset** list | Applies a saved set of settings. A preset holds settings only: files (input, subtitles, font, LUT), the timeline and titles stay as they are. |
| **Starting point (standard DCP)** | Built-in preset: SMPTE, 2K, 24 fps, Flat (Scope for wide pictures), 250 Mbit/s, 5.1 at 48 kHz, not encrypted, ISDCF name. Files, titles and subtitles are left alone. |
| New preset (+) | Saves the current settings under a new name. |
| Save preset | With one of your presets chosen, writes over it; otherwise asks for a name. |
| Delete preset | Deletes the chosen preset, after confirmation. |

Leaving a project with changes asks whether to **Save**, **Discard** or **Cancel**. Closing WinDCP with unsaved changes warns, with a sound, and offers **Quit**, **Save and quit** or **Cancel**.

</details>

<details>
<summary><b>Source tab</b></summary>

**Main file**

| Setting | Use |
|---|---|
| **Input file** | Video with audio, audio only, a still image or an image sequence. Type the path, **Browse**, or drag the file onto the window. Below it: size, frame rate, codec, duration and the number of audio tracks, subtitle tracks and chapters. |
| **Use a DCP folder...** | Takes a finished DCP as the source; its picture and sound are copied without re-encoding. Its CPL markers are imported into **Reels**, where they can be edited. |
| **Keys of the DCPs** | For an encrypted source DCP: a `_KEYS.txt` or a KDM addressed to WinDCP. |
| **Original (OV) of a version file** | Only for a VF. Neighbouring folders are searched on their own. |
| **Output folder** | A DCP folder with all the files is created here. |
| **Title** | Content name in the CPL and, unless another is written in **Metadata**, the full content title. |
| **Package name** | **Plain name**, **ISDCF convention** or **Own template** (`%t` title, `%K` kind, `%r` 2K/4K, `%c` container, `%a` F/S/C, `%f` fps, `%s` standard, `%d` date, `%l` language). |
| **Trim (seconds)** | Where the DCP starts and ends in the source file; an end of 0 means to the end. |

**This clip: repeat and own settings**

- **Repeat:** the main file plays this many times in a row.
- **Black before / after · fade in / out:** in seconds.
- **Ignore the video:** only sound and subtitles are used; the picture stays black.
- **Override the source frame rate:** for files with wrong metadata; 0 keeps the file's.
- **This clip's own settings:** crop in pixels, brightness, contrast, saturation, gamma, sound level and an FFmpeg filter chain for this clip only.

**Programme: more clips** — **Add clip** and **Add DCP** put further content after the main file. Each clip has its start and
end, repeat count, audio track, subtitle track, the timing and look options above, and buttons to move it up or remove it
(the file is not deleted). All clips are conformed to the DCP format.

**Using a DCP as content**

- The project must use the same container, resolution, frame rate, 2D / 3D mode and sound sample rate.
- The clip can be trimmed, and takes black, fades, volume and mutes; only black and faded pictures are encoded again.
- Picture settings, speed change, burned-in subtitles, independent sound or subtitle tracks and extra audio files do not apply.
- DCP clips cannot be mixed with a video file; WinDCP asks before replacing one with the other.
- Only the first composition is read. For a version file, the original (OV) must be indicated.

</details>

<details>
<summary><b>Picture tab</b></summary>

**DCP format**

| Setting | Choices |
|---|---|
| **Resolution** | **2K** (up to 2048×1080, the most compatible) or **4K** (up to 4096×2160). |
| **Container** | **Flat 1.85** (the usual one for 16:9 video), **Scope 2.39** or **Full 1.90** (rarely used). |
| **Frame rate** | 24, 25, 30, 48, 50, 60, 96, 100, 120, 16 or 20 fps. 24 plays everywhere; 4K is limited to 24, 25 and 30. |

- **Scale mode:** **Fit** (whole picture, with bars), **Fill** (covers the container, cropping), **Stretch** (distorts) or **Custom** (zoom and horizontal / vertical offset).
- **Picture crop (pixels):** left, right, top and bottom of the source.
- **Detect black bars automatically:** finds them and crops them when converting (not shown in the monitor).
- **Source aspect ratio:** 0 keeps the file's own; use it for anamorphic or non-square pixels.

**Picture**

- **Range and colour matrix:** automatic, limited 16–235 or full 0–255; BT.601 or BT.709.
- **Speed change:** shows every source frame once at the DCP rate (23.976 → 24, 25 → 24); the sound follows.

**Fades and bit rate**

- **Fades:** from black and to black, picture and sound, in seconds. The picture fades as it is seen: halfway through, it looks half as bright.
- **Maximum bit rate:** JPEG 2000 limit in Mbit/s, up to 250.

**Colour: gamma, gamut, grade and LUT**

- **Source gamma and gamut:** how the file's colours are read before becoming DCP XYZ. Gamma 2.2 is usual; 2.4 for material graded in a dark room; also Rec.709, sRGB, 2.6 and linear. Gamut: Rec.709, Rec.2020, P3, DCI-P3 or your own.
- **Primaries and white point:** CIE x, y of red, green, blue and white.
- **Adjustments:** brightness, contrast, saturation and gamma, with **Reset**.
- **3D LUT (.cube, .3dl):** applied after the adjustments. HDR video (PQ / HLG) **requires** an HDR to Rec.709 LUT; without one the conversion does not start.

**Stereoscopic 3D**

- **3D source:** **2D**, **Side by side**, **Top and bottom**, **Two files** (the input is the left eye; choose the right one, same length and frame rate) or **Alternate** frames.
- **Swap eyes (right first)**, and the output: **3D DCP**, **2D: left eye** or **2D: right eye**. 3D is written as SMPTE.

**Picture filters** — **Deinterlace**, **Denoise**, **Sharpen**, **Flip horizontal**, **Flip vertical** and a **Custom filter**
(any FFmpeg chain, for example `eq=gamma=1.1,hue=s=0.9`).

</details>

<details>
<summary><b>Sound tab</b></summary>

**Audio track and format**

| Setting | Use |
|---|---|
| **Audio track** | Track of the file used as the DCP sound; automatic picks the best one. |
| **Layout** | **5.1** (L R C LFE Ls Rs) or **7.1** DS (L R C LFE Lss Rss Lrs Rrs). A stereo video goes to L and R of a 5.1 DCP and the other channels stay silent, which is correct for cinema. |
| **Sample rate** | **48 kHz** (usual) or **96 kHz** (not every server plays it). |
| **Channels** | **As decoded**, **L R only**, **C only**, **Swap L / R**, **L R + copy to surrounds** or **Custom**, where each output takes a source channel (−1 = silence). |
| **Matrix with gains** | Each DCP channel (row) adds source channels (columns) with a gain in dB per cell; −99 = none. |
| **Upmix** | For mono or stereo: **Off**, **Matrix**, **Mid-side**, **By bands**, **Delayed surround**, **LtRt logic** or **FreeSurround** (5.1 or 7.1, stereo input, LFE below 120 Hz at −10 dB). Listen before delivering; these are not Dolby decoders. |

Any input codec (AAC, AC-3, E-AC-3, DTS, TrueHD, FLAC, Opus, PCM, MP3...) is written as 24-bit PCM. The MXF carries 8
channels for 5.1 and 16 for 7.1, with the rear surrounds on 11 and 12 (ISDCF Doc 4).

**Natural dynamic-range levelling** brings very quiet and very loud passages closer without distortion, in two passes.

- **Strength:** Off, Gentle, Medium or Strong.
- **How it is applied:** on the **Sum of all channels** (keeps the balance) or **Each channel**.
- **Target and ceiling:** average loudness in LUFS and highest peak.
- **Preview / Analyse:** loudness, spread between quiet and loud passages and peak, before and after, without writing anything. The figures and graphs also appear after playing the programme in the monitor.

**Audio files per channel (stems)** — **Add audio file** mixes separate files into chosen DCP channels, each with its gain.
This is also where **HI** (hearing impaired) and **VI-N** (audio description) are added.

**Sign language (channel 15)** — the interpreter video and its ISO 639-3 code (`ssp` Spanish, `aed` Argentine, `ase`
American, `bfi` British). Encoded as VP9 480×640 at 24 fps (ISDCF Doc 13); SMPTE and 48 kHz only.

**Level and sync**

- **Gain and delay:** gain in dB and delay in ms (negative = earlier).
- **Fader calculator (CP650 / CP750):** the gain for a mix that only sounds right at a fader position other than the intended one; **Apply** adds it.
- **Measure sound:** integrated loudness (LUFS) and peak, and the gain to reach the target.
- **Waveform:** **Compute waveform** draws the track; red marks samples near full scale and the dark parts are outside the trim.

</details>

<details>
<summary><b>Subtitles tab</b></summary>

**Subtitle source**

- **Subtitles:** **None**, **File** (SRT, VTT, ASS, SSA, DCP XML / MXF, SUP, IDX/SUB; timed to the source video) or **Video track**.
- **Burn into the picture:** draws them into the image; they cannot be turned off. It is the only option for picture subtitles (PGS / DVD).

**Further subtitle languages** — a composition carries one subtitle track. Each language added with **Add language** (file,
language code, offset) produces a version file (VF) next to the main DCP, reusing its picture and sound and keeping the
closed caption tracks. Deliver the main DCP and its versions.

**Closed captions** — a separate text track shown on a personal device. Source (none, file or video track), language, and
**Add track** for more languages with their offset.

**Subtitles already in the video** — the language painted into the picture, only noted in the ISDCF name.

**Subtitle style**

| Setting | Use |
|---|---|
| **Text** | Size in points (42 is usual), colour and italic. |
| **Effect** | None, border or shadow, and its colour. |
| **Position** | Bottom, top or middle; left, centre or right; distance from the edge (%) and sync offset (s). |
| **Fine tuning** | Horizontal offset, line spacing and letter width. |
| **Fades** | Fade in and out of every subtitle. |
| **Installed font** / **Your own font file** | The TrueType or OpenType font embedded in the DCP. By default, **Liberation Sans**, included with WinDCP (free, SIL OFL 1.1). If you choose another, check its licence. |
| **Language of the subtitles** | Tag written into the DCP and its name. |
| **More languages in the same track** | Only for bilingual subtitles that show several languages at once. |

**Style preview** shows the text with the chosen font, as a **DCP frame** or as **Large text**, on black, grey, light,
white, green or gradient backgrounds, with adjustable frame size.

</details>

<details>
<summary><b>Package tab</b></summary>

| Setting | Use |
|---|---|
| **Standard** | **SMPTE** (current) or **Interop** (older cinemas only). |
| **Content kind** | Feature, short, trailer, test, transitional, rating, teaser, policy, public service announcement, advertisement, clip, promo, stereo card, episode, highlights or event. |
| **Package name** | The same setting as in **Source**. |
| **Issuer and creator**, **Annotation and version** | CPL fields; an empty annotation takes the title. |
| **Encrypt** | AES-128 for picture, sound and subtitles, signed CPL and PKL; the keys are saved next to the DCP folder. |
| **Encrypted tracks** | Untick picture, sound or text to leave it clear (the DCP then does not meet Bv2.1). Interop subtitles are never encrypted. |
| **Sign** | Signs CPL and PKL without encrypting. |
| **Verify when done** | Checks hashes, MXF, JPEG 2000 profile and durations of the new DCP. |
| **Cover sheet** and template | A text file next to the DCP with title, format, languages, length, size and markers. Markers for your own template are listed on screen. |
| **Title in the file names** | CPL, PKL and MXF carry the title besides the id. |
| **No channel labels (MCA)** | Only for old servers that reject them. |

</details>

<details>
<summary><b>Reels tab</b></summary>

- **Split into reels:** **One reel**, **Every N s** (1200 s = 20 minutes) or **At cuts** (times in seconds or MM:SS, separated by commas; **Use the playhead position** adds one).
- **Automatic cuts:** **At every clip** (when the programme has more clips) or **At every chapter** (when the file has chapters).
- **CPL markers** (SMPTE): FFOC and LFOC are always added. **Add marker** or **Marker at the playhead** add FFTC / LFTC (title credits), FFOI / LFOI (intermission), FFEC / LFEC (end credits) and FFMC / LFMC (moving credits), each with a time and an optional note.

</details>

<details>
<summary><b>Metadata tab</b></summary>

**Identification and version:** full content title (or **Same as the title in Source**) and its language; audio language;
release territory; composition version number and status (final, temporary or pre-release).

**Distribution and exhibition:** chain and distributor; facility and studio; intended luminance (14 fL is standard) in
foot-lamberts or cd/m²; **Age ratings** (several allowed: pick the country or rating system from the list, taken from the ISDCF ratings registry, then its label; another address and label can be typed); **Alternate content versions** (SMPTE).

**ISDCF name:** **Use the ISDCF name** builds title, type and version, format, languages, territory and rating, audio,
resolution, studio, date, facility, standard and package. **Name flags:** **Red band**, **2D version of a 3D** and
**Burned-in captions (OCAP)**.

Language, territory and rating fields offer the usual codes and also accept typed text.

</details>

<details>
<summary><b>Create DCP tab</b></summary>

- **Progress:** state (idle, converting, paused, finished, aborted or failed), frames done, time elapsed and left, and the frames in the monitor. When it ends: **Open folder**, **Verify** and **Play**.
- **Create DCP** and **Add to queue.** While converting: **Pause** / **Resume** (while frames are converted or the DCP is verified) and **Abort**. The verification at the end shows the same panel as the Verify tool: progress, verdict, findings and HTML report.
- **Abort** asks: **Abort and keep the progress**, **Abort and delete the conversion** or **Keep converting**. Encrypted packages cannot be resumed. Opening the project again shows the frames already done, and **Resume DCP** carries on in the same folder, also on another day; changing the settings starts over.
- **For this project (not mandatory):** problems and advice for the current settings, with **Dismiss all**, **Show dismissed items again** and the **Step-by-step assistant** button below them.
- **Conversion:** **JPEG 2000 on the GPU (CUDA)** (off uses the CPU), **Visual weighting** (CPU only, much slower) and **Resume an interrupted run** (aborted keeping the progress, or split into reels; not encrypted).

The finished package is verified automatically (unless turned off) and a cover sheet is written next to it.

</details>

<details>
<summary><b>Monitor: Programme</b></summary>

A live view, with picture and sound, of what will be converted with the current settings.

- **Position bar** and buttons: back to the start, one frame back, play / pause, one frame forward and full screen.
- **Volume** (listening only), timecode and **go to HH:MM:SS:FF** (also SS:FF or a frame number).
- **Meters** for each channel and the master.
- **Subtitles** (view only), **Guides** (safe areas and 1.85 / 2.39 frames) and the **scope**: No scope, Waveform, RGB parade or Vectorscope.
- **Sound output:** Windows default or another device. An output set up as 5.1 or 7.1 in Windows gets each channel on its speaker; a stereo output gets a mix. HI and VI-N are not played.
- With several clips, a list chooses which one is shown. DCP clips offer **Show it in the DCP monitor**.

The Programme monitor does not show closed captions, 3D or speed changes.

**Full screen** shows the controls, with a fade, when the pointer is near the bottom; arrows step one frame; `Esc` or a
double click leaves.

</details>

<details>
<summary><b>Monitor: DCP</b></summary>

A player for finished DCPs.

| Control | Use |
|---|---|
| **DCP folder**, browse, **Open** | Opens a DCP; it is loaded on the timeline read-only. |
| **KDM and OV** | A KDM or `_KEYS.txt` for encrypted DCPs, and the original folder for a version file. |
| Position, restart, ±1 frame, play, go to, volume | Transport. `Space`, `←` `→` (with `Shift`, one second), `Home`. |
| **Picture quality** | Automatic, half or full resolution. |
| 3D view | Left eye, right eye, side by side, top / bottom or red / cyan anaglyph. |
| Closed caption track | Shown with the picture, or **No CC**. |
| **Subtitle list** | Every subtitle with its time; click to jump. |
| **Try this file over the DCP** | Tests a subtitle file without changing the DCP. |
| **Guides**, **GPU** | Safe areas; NVIDIA decoding on or off. |
| **Sound output**, **Sound delay** | Listening device and delay compensation. |
| **Picture bit rate** | Graph along the DCP, with peak and average against the 250 limit. |
| **Monitor profile** | Rec.709 signal, sRGB monitor or wide-gamut (P3) monitor. |
| **Full screen on** | The display used for full screen. |
| **Playlist (SPL)** | Several DCPs in a row: **Add DCP**, **Add the open one**, move up, remove, play from any, **Play list**, **Save** and **Open list**. |

To edit a DCP, import its folder from **Source** instead.

</details>

<details>
<summary><b>Timeline</b></summary>

**Toolbar**, from left to right:

| Button | Use |
|---|---|
| Arrow | Folds or unfolds the timeline. |
| Undo | `Ctrl+Z`, anywhere on the project page: one change at a time, made on the timeline or in any tab. |
| Marker | Puts a marker at the playhead (FFOC; change it with a right click). |
| Cut a reel | Cuts a reel at the playhead. |
| Padlock | Locks the timeline so nothing moves or is cut by accident. |
| Meters / Mixer | Meters beside the tracks; audio mixer. |
| Magnet | On: clips stay together. Off: gaps are allowed and become black and silence in the DCP. |
| **Linked / Unlinked** | Sound and subtitles follow the picture, or are cut and moved on their own. Linking again discards those cuts. |
| Timecode | Playhead and total duration. |
| Track height, zoom, fit all, help | Shorter / taller tracks, zoom out / in, the whole programme and a summary of gestures. |

**Tracks:** **Video** (filmstrip), one track per sound channel with waveform and peak in dBFS, **HI**, **VI-N**, **Sign**,
**Subtitles** (and further languages), **closed captions**, **Markers** and **Reels**. Empty tracks offer to add their
content. Each sound track has **S** (solo, listening only) and **M** (mute, silent in the DCP).

**Mouse**

- Drag the edges of a clip to trim it (`Ctrl`: black before or after) and the white dots to set fades. The monitor shows the black and the picture fades.
- Drag an added clip to reorder it; drag subtitles, markers and reel cuts to move them.
- While anything is dragged (trims, fades, clips, sound pieces, subtitles, markers, reel cuts) the monitor runs through the frames with it.
- When a conversion starts, the timeline unfolds, goes back to the start and the video track, and the playhead follows the frames written.
- Drag the bottom edge of a track name to change its height (double click: default).
- `Ctrl`+wheel zooms, `Alt`+wheel changes height, `Shift`+wheel or the middle button pans.

**Right click** offers, according to what is under the pointer: start and end, black before and after, fade in and out,
the gap before; cut at the playhead, trim start or end to here, close the gap, 2 s of black, 1 s fades, ignore the video,
copy and paste clip settings, remove black, fades and trim, remove the clip; delete a piece, a marker or a reel cut; add a
marker or a reel cut; fix an overlapping subtitle or all of them on the track.

**Keys:** `Space` play / pause, `S` cut, `←` `→` one frame (`Shift`: one second), `↑` `↓` previous / next cut, `Del` delete,
`Ctrl+Z` undo.

A DCP opened from the monitor is **read only**: it can be browsed but not edited. Its picture appears as thumbnails on the
video track, and its own subtitle, caption and sound tracks are shown (an encrypted one only with its key). STEM channels are drawn in another colour.

</details>

<details>
<summary><b>Meters and audio mixer</b></summary>

- Meters show peak per channel and master in dBFS, green, yellow, orange and red by level. A clipped channel is named and its number stays red until clicked.
- **Audio mixer:** a post-fader gain per channel and a master, applied to what is heard **and to the DCP**. Double click a fader for 0 dB; −60 is silence. **S** / **M** per channel, **All to 0 dB**, **Clear warnings** and **Clear solos**.

</details>

<details>
<summary><b>Assistant</b></summary>

Opened from **Good practices** or from the hints on **Create DCP**. It lists **errors** (missing input or output folder,
unreadable clips, missing subtitle, font, stem or sign language files, no title), **warnings** and **tips** for the current
project, with a count of those completed. **Take me there** opens the tab and points at the setting; **Dismiss** sets aside an
item that is not mandatory, which also leaves Good practices and its green light; **Show dismissed items again** restores them. Good practices has the same two actions under the suggestions: **Dismiss all** and **Show dismissed items again**.

Overlapping subtitle blocks, or blocks less than 2 frames apart, are listed with their time and text: **Show** goes to one,
**Fix** corrects it and **Fix all** corrects the track, into a new `.srt` that leaves the original untouched.

</details>

<details>
<summary><b>Queue</b></summary>

Jobs saved with **Add to queue** are converted one after another. Each shows its state: waiting, running, done, failed or
cancelled. **Run queue**, **Clear finished**, **Stop queue** (cancels the current job and does not go on) and a button to
remove each job.

</details>

<details>
<summary><b>Tools</b></summary>

Each tool shows its result below, with **Cancel** while it runs.

| Tab | What it does |
|---|---|
| **J2K + WAV to DCP** | Builds a DCP from a folder of `.j2c` / `.j2k` / `.jp2` frames and an optional 48 kHz WAV (16, 24 or 32 bit, up to 16 channels). Output folder, title, standard, kind and frame rate. |
| **Extract from MXF** | Picture to one `.j2c` per frame, sound to a 24-bit WAV, subtitles to XML and fonts. With a key or `_KEYS.txt` if encrypted. |
| **Assemble DCP** | Builds CPL, PKL, ASSETMAP and VOLINDEX from existing MXF files: picture (required), sound and subtitles, one or more reels. Encrypted MXF stay encrypted. |
| **Subtitles to DCP** | Converts SRT, VTT or ASS to DCP subtitles, SMPTE (XML + MXF with font) or Interop (XML + font), with the style of the **Subtitles** tab. |
| **KDM** | See below. |
| **Certificates** | **Create or load the chain** (root, intermediate, leaf and thumbprint), **Export** and **Import** chain and key, open folder, **Renew certificates** (with confirmation) and **Export my certificate**. |
| **Verify** | Shows the DCP information as soon as the folder is chosen; checks a DCP with a progress bar, verdict and filterable findings, saves an **HTML report**, and computes the **SHA-1 digest** of a file as a PKL writes it. |
| **DCP to DCP** | **Rewrap**, **Version file (VF)**, **Combine** and **MPEG-2**. |
| **Copy and export** | **Copy and verify**, **Export** and **Edit the metadata**. |

**KDM**

- **KDM type:** Modified Transitional 1 (usual), Multiple Modified Transitional 1, DCI Any or DCI Specific. **Trusted devices** can be added.
- **KDM file names** (template with `{title}`, `{cinema}`, `{screen}`, `{recipient}`, `{from}`, `{to}`) and **output folder**.
- **Encrypted DCP**, **Cinema certificate** (PEM or CER, RSA 2048), **Validity** in the cinema's local time with its offset from UTC, and **forensic marking** of picture and audio.
- **Make KDM**, or **Make DKDM**: a KDM addressed to WinDCP's own certificate (valid 2000–2099) that keeps the keys without the folder.
- **Saved cinemas:** each screen with certificate, time zone, place or note and trusted devices; **Add cinema** or **Add a folder** of certificates. **Make KDMs for the ticked ones**, for one or several DCPs or DKDMs, optionally one folder or one ZIP per cinema. The dates are read as the local time of each cinema; enter the offset in force on those dates.
- **KDM from the DKDM:** a KDM without needing the DCP.

**DCP to DCP**

- **Rewrap:** rewrites a DCP without re-encoding, to change between Interop and SMPTE, encrypt, sign or rename. Choose the composition (CPL) if there are several.
- **Version file (VF):** a new CPL that references the original picture and sound and adds new subtitles or sound. Deliver it with the original.
- **Combine:** joins the reels of several DCPs in the given order, or keeps each as its own composition. Frame rate, size and sound layout must match.
- **MPEG-2 DCP:** re-encodes a finished DCP as 1920×1080 MPEG-2 for pre-DCI equipment (sound, no subtitles, 24, 25 or 30 fps). **Wrap an .m2v** puts an existing stream into MXF. The WinDCP player does not open these.

**Copy and export**

- **Copy a DCP to a drive and verify it:** copies, reads back and compares with the PKL hashes.
- **Export:** `.mp4` (H.264 review copy), `.mov` (ProRes), `.wav` (every channel), `.png` / `.tif` / `.dpx` (one file per frame). Video width, AAC stereo or AC-3 5.1, frame range, burned timecode and keys. Subtitles are not drawn.
- **Edit the metadata:** title, annotation, issuer, creator and kind, saved to a new folder; not for encrypted or signed DCPs.

</details>

<details>
<summary><b>Good practices</b></summary>

The advice **For this project**, the **Step-by-step assistant** button (available once something is loaded), a card **Folders and delivery for this project** (which folders and files the current tracks and options produce, what to deliver, what to keep and how) and fixed recommendations in seven groups: **Picture**
(SDR input, containers, frame rate, bit rate, 2K and 5.1 as the baseline), **Sound** (channel order and count, 24-bit PCM,
peaks), **Subtitles** (timing, lines and font size), **Closed captions**, **Package and name** (SMPTE, naming, language,
markers, reels), **Disk and delivery** (fast disk, ext2 / ext3 delivery drive, do not rename files, encryption and KDM,
certificate expiry) and **Before delivering** (validate and keep the keys private).

</details>

<details>
<summary><b>Settings</b></summary>

- **Language:** Automatic (Windows), English or Spanish, shared by the three programs.
- **Notification sounds:** on or off, with buttons to hear each one: message, tip, warning, error, finished, pause, continue, aborted and DCP failed.
- **Interface scale**, **Font scale** and **Typography** (Segoe UI or an installed TrueType font).

</details>

<details>
<summary><b>About</b></summary>

Version, author, what a DCP is, the DCP specifications (ISDCF), the GPL v3 text, third-party notices, the NVIDIA CUDA
licence and the list of included libraries with their links and licences. Links open in the browser.

</details>

<details>
<summary><b>Log</b></summary>

**Everything** or **Problems** only. Each problem has a card in plain words with its **Technical detail** and **Copy**, plus
**Copy all**, **Clear** and **Report on GitHub**. Check that the copied text holds no private paths or names before
publishing it.

</details>

<details>
<summary><b>Notices, dialogs and drag and drop</b></summary>

- Floating notices (information, tip, warning, error) report the start, end and abort of conversions and point at new tips. Clicking one goes to the setting it is about, to Good practices or to the Log; the cross only dismisses it.
- Closing the window while a conversion runs asks what to do with its progress: **Keep and quit**, **Delete and quit** or **Keep converting**.
- Video, audio, image, subtitle and project files and DCP folders can be dropped onto the window. Nothing changes while a conversion runs.
- Loading a video while a DCP is mounted, or the reverse, asks for confirmation first.

</details>

<details>
<summary><b>WinDCP Player</b></summary>

The DCP player as a program of its own: open a folder (`Ctrl+O`) or drop it on the window, or pass it on the command line.
It has the controls described under **Monitor: DCP**, including KDM / OV, closed captions, playlist and full
screen, plus the language choice and **About**. `F` toggles full screen and `Esc` leaves it. Errors appear as floating
notices with their sound.

</details>

<details>
<summary><b>WinDCP Verifier</b></summary>

1. Drop a DCP folder on the window or use **Browse**: its **DCP information** appears on the right. Then press **Verify**
   (it never starts by itself; **Cancel** or `Esc` stops it).
2. Read the verdict: **PASSED**, **PASSED WITH WARNINGS** or **FAILED**, with the number of checks, errors and warnings.
3. Filter **Errors**, **Warnings** and **Details**; **Copy result** or **Save HTML report**.
4. **Pause** and **Resume** hold the check where it is; while it runs the monitor controls wait, except full screen.
5. The **Monitor** on the right runs through the frames while the DCP is checked; afterwards it can be played or scrubbed. Encrypted packages are shown only with their key.

**Encrypted DCPs.** Without their key the structure, sizes and hashes are still checked, and a warning says that what is inside (picture, sound, subtitles) was not. A KDM opens the content only between its validity dates. Give a KDM made for WinDCP or the `_KEYS.txt` file in the key field (the one next to the folder is found by itself). On the timeline a locked DCP says so on each track; a key of another composition is reported as such.

The end of a check, pause and continue have their own sound and a floating notice. They follow **Notification sounds** in
the WinDCP settings.

The results stay in the language they were made in; verify again after changing it.

</details>

## Delivered folder

WinDCP writes, inside the chosen output folder:

```
<output folder>\
├─ <name>\                  the DCP: deliver this whole folder
│  ├─ ASSETMAP.xml           index of the files in the folder
│  ├─ VOLINDEX.xml           volume index
│  ├─ PKL_<id>.xml           packing list: size and SHA-1 hash of each file
│  ├─ CPL_<id>.xml           composition: reels, order, markers and metadata
│  ├─ PIC_1_<id>.mxf         picture (JPEG 2000)
│  ├─ SND_1_<id>.mxf         sound (PCM)
│  └─ SUB_1_<id>.mxf         subtitles, font included (only with a subtitle track)
├─ <name>_SHEET.txt          cover sheet and verification result: not part of the DCP
└─ <name>_KEYS.txt           content keys, only if encrypted: SECRET, never deliver it
```

`<name>` is the ISDCF name when that option is on, the name template if one is set, and otherwise
`<title>_<2K|4K>_<container>_<fps>fps`.

| Case | What changes |
|---|---|
| **Several reels** | One `PIC_`, `SND_` and `SUB_` file per reel, numbered `_1_`, `_2_`… |
| **Interop** | `ASSETMAP` and `VOLINDEX` have no `.xml`; subtitles are `SUB_…xml` with a separate `FONT_…ttf` (or `.otf`). |
| **Closed captions** | `CC_1_<id>.mxf` (`.xml` in Interop) per reel; a second caption track is `CC_2_1_<id>`. |
| **Burned-in subtitles** | No subtitle file: they are part of the picture. |
| **No sound in the source** | The sound file is written anyway, silent. |
| **3D** | Same files; the picture MXF holds both eyes. |
| **5.1, 7.1, HI, VI-N, sign language video** | All inside the sound MXF. |
| **Encrypted or signed** | Same files; the signature is inside the CPL and PKL. |
| **Title in the file names** | `PIC_`, `SND_`, `SUB_`, `CPL_` and `PKL_` names carry the title besides the id. |
| **Cover sheet off** | `<name>_VERIFICATION.txt` instead of the sheet. |
| **Another subtitle language (version file)** | A second folder next to the first, ending in `_VF`, with its own `ASSETMAP`, `VOLINDEX`, `PKL`, `CPL` and the new `SUB_` (and `FONT_` in Interop). It has no picture or sound: **deliver it together with the original (OV)**. It gets `<VF name>_VERIFICATION.txt`, and `<VF name>_KEYS.txt` if encrypted. |

While a conversion is unfinished, the folder also holds `_windcp_resume.txt` and may hold `_windcp_partial_*.mxf`
files, used to resume it. A finished package has neither: do not deliver a folder that still contains them.

KDMs are not part of the DCP: they are made separately and sent to each venue.

## Encryption and KDM

`--encrypt` encrypts picture, sound and subtitles (AES-128 with HMAC) and signs the CPL and PKL. In Interop packages, XML
subtitles remain unencrypted. The content keys are written to `<DCP folder>_KEYS.txt`: **keep this file secret and never
deliver it**. `--kdm` turns those keys into a KDM for one venue, using the certificate of its server or projector.

The signing certificate chain is created in `%APPDATA%\WinDCP\certs` on first use and is not issued by a certificate
authority. **Back up that folder:** without it, existing DKDMs cannot be opened.

## Command line

```text
WinDCP.exe --convert <input> <folder> <title> <fps> <2k|4k> <flat|scope|full> [start end reel subtitles] [options]
WinDCP.exe --project <file.wdcp> [options]
WinDCP.exe --batch <list.txt>
WinDCP.exe --probe <file>

WinDCPPlayer.exe <dcp folder> [--autoplay] [--mute]

WinDCPVerifier.exe <dcp folder>
WinDCPVerifier.exe --verify <dcp folder> [--lang es|en]
WinDCPVerifier.exe --report <dcp folder> <report.html> [--lang es|en]
```

`--verify` returns `0` when there are no errors and `1` when there are.

<details>
<summary><b>More commands</b></summary>

```text
--verify <dcp>                    --report <dcp> <out.html>            --digest <file>
--audio-analyze <file> [LUFS]     --waveform <file> [stream]
--kdm <dcp> <cert> <from> <to> [--out file] [--no-picture-mark] [--no-audio-mark]
      [--formulation name] [--trusted-device cert]... [--tz +02:00] [--cinema name] [--screen name] [--name template]
--dkdm <dcp>                      --kdm-from-dkdm <dkdm.xml> <cert> <from> <to>
--make-certs [--renew]            --export-cert <out.pem>
--mxf-info <file.mxf>             --extract <file.mxf> <out> [--key HEX | --key-file KEYS.txt]
--assemble <root> <title> <pic.mxf> [snd.mxf|-] [sub.mxf|-] [--reel <pic> <snd|-> <sub|->]... [--interop]
--from-j2k <folder> <wav|-> <root> <title> <fps> [--interop]
--sub-convert <srt|vtt|ass> <folder> <fps> [--interop] [--font file] [--title name]
--rewrap <dcp> <root> <title> [--standard smpte|interop] [--encrypt] [--sign] [--cpl N]
--version-file <ov> <root> <title> [--sound a.mxf] [--sub a.mxf] [--cpl N]
--combine <root> <title> <dcp1> <dcp2> [...] [--standard smpte|interop] [--encrypt]
--copy-dcp <dcp> <destination>    --edit-dcp <dcp> <new folder> [--title T] [--kind NAME]
--export <dcp> <out.mp4|mov|wav|png|tif|dpx> [--width px] [--from frame] [--to frame] [--timecode]
         [--ac3] [--keys KEYS.txt] [--ov <folder>]
--export-mp4 <dcp> <out.mp4> [width] [--ac3]
--mpeg2 <dcp> <folder> [title]    --wrap-m2v <in.m2v> <out.mxf> <24|25|30>
```

</details>

<details>
<summary><b>Options of <code>--convert</code> and <code>--project</code></b></summary>

```text
Package    --interop --kind NAME --issuer --creator --annotation --version-label --name <template> --dcnc --isdcf
           --full-title --title-lang --audio-lang --territory --version-number --version-status final|temp|pre
           --chain --distributor --facility --studio --luminance V[,fl|cd] --rating-agency <uri> --rating <label>
           --add-rating AGENCY|LABEL --alt-version --red-band --2d-of-3d --ocap --bundle --no-mca
           --smpte --files-by-title --cover-template <file> --repeat N --output <folder>
Picture    --range limited|full --colour 709|601 --crop l,r,t,b --autocrop --scale fit|fill|stretch|zoom:PCT[:X:Y]
           --ratio R --in-gamma 2.2|709|srgb|2.4|2.6|linear --gamut 709|2020|p3|dcip3 --grade b,c,s,g --lut file
           --filter "<FFmpeg chain>" --fade-in s --fade-out s --video-bit-rate Mbit --visual-weighting
3D         --3d sbs|tb|alt --swap-eyes --right-eye <file> --eye left|right
Sound      --channels 6|8 --map a,b,c,d,e,f --matrix "OUT:SOURCE:DB;..." --gain dB --delay ms --audio-track N
           --source-channels a,b,c,d,e,f --audio-rate 96000 --stem CHANNEL|FILE[|dB] --upmix --mid-side --upmix-bands --upmix-delay --upmix-ltrt --upmix-freesurround
           --level gentle|medium|strong --level-per-channel --level-target LUFS --level-ceiling dBFS
Text       --sub-track N --sub-offset s --sub-size pt --sub-colour RRGGBB --sub-pos % --sub-top --sub-middle
           --sub-italic --sub-align --sub-hpos --sub-spacing --sub-stretch --sub-effect --sub-effect-colour
           --sub-fade in,out --sub-lang tag --sub-font ttf --sub-extra LANG|FILE --burn-subtitles --burned-lang
           --cc <file> --cc-track N --cc-lang tag --extra-cc "LANG|<file>"
Editing    --clip <path[|start|end]> --clip-timing N:before,after,fadein,fadeout --ignore-video N
           --clip-look N:crop=l,r,t,b;grade=b,c,s,g;gain=dB;filter=CHAIN
           --reel-at s,s --reel-at-clips --reel-at-chapters --marker NAME=s --marker-note NAME=text
           --match-speed --source-fps N:RATE
Other      --sign-video <file> --sign-language <tag> --encrypt --clear-tracks picture,sound,text --sign
           --dcp-key --dcp-ov <folder>
           --cpu-j2k --cpu-decode --gpu-workers <n> --no-resume --no-verify --no-cover-sheet --save-project <file.wdcp>
```

</details>

## Building from source

Requires Visual Studio 2022 (*Desktop development with C++* workload), CMake and the CUDA Toolkit (`CUDA_PATH`). The
first build downloads FFmpeg, Dear ImGui, OpenJPEG, expat and nvJPEG2000.

```bat
build.bat              :: compile to build\Release
build.bat release      :: clean build and portable ZIP in dist\
```

Tests: `tools\selftest.ps1 -Clip <video>` (long running; also uses the DCP-o-matic verifier when installed) and
`tools\gui_smoke_test.ps1`. `tools\verify_xml_signature.ps1` checks CPL, PKL and KDM signatures independently.

## Known limitations

- No network features: KDMs are not sent and there is no TMS connection.
- No Dolby Atmos or other immersive sound.
- HDR video (PQ / HLG) requires a LUT that converts it to SDR; without one the conversion stops. It is recommended to use a video exported directly in SDR.

## License

WinDCP is free software under
[GPL-3.0-or-later](LICENSE), with an additional permission (section 7) to combine it with NVIDIA's CUDA and nvJPEG2000
libraries, which are free of charge but not open source. It is distributed **without any warranty**.

Third-party software: FFmpeg (LGPL-3.0), asdcplib (BSD-3-Clause), OpenJPEG (BSD-2-Clause), expat (MIT), Dear ImGui (MIT),
LtRt Matrix Decoder (GPL-3.0-or-later), FreeSurround by Christian Kothe (GPL-2.0-or-later, taken from
[RetroSurround](https://github.com/codanric/RetroSurround)), KISS FFT (BSD-3-Clause) and NVIDIA components. See [NOTICE.md](NOTICE.md).
