# WinDCP licence

Copyright (C) 2026 Ezequiel Casas (Mixomo).

WinDCP is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.
It is distributed WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. The full text is in [LICENSE](LICENSE).

## Additional permission under GNU GPL version 3 section 7

If you modify this Program, or any covered work, by linking or combining it with the NVIDIA CUDA runtime, the NVIDIA
nvJPEG2000 library or the NVIDIA video decoding libraries (or a modified version of those libraries), containing parts
covered by the terms of NVIDIA's licence agreements, Ezequiel Casas (Mixomo) grants you additional permission to
convey the resulting work. Corresponding Source for a non-source form of such a combination does not include the source
code of those NVIDIA libraries. They stay under NVIDIA's own terms and are not licensed to you under the GPL.

This permission is given for the code whose copyright belongs to Ezequiel Casas (Mixomo). The other components keep their
own licences. `src/ltrt_decoder.cpp` and `src/ltrt_decoder.h` are a port of "LtRt Matrix Decoder" v0.4, free software under
GPL-3.0-or-later that anyone may use, modify and redistribute under that licence. `third_party/freesurround` holds the
FreeSurround decoder by Christian Kothe (GPL-2.0-or-later, used here under version 3 or later) and KISS FFT (BSD-3-Clause).

## Third-party components

| Component | Use | Licence | Licence text |
|---|---|---|---|
| FFmpeg 8.1 (LGPL shared build) | demuxing, decoding, filters; separate DLLs | LGPL-3.0 | `FFMPEG-LICENSE.txt` |
| asdcplib | MXF, AES essence encryption (with changes for WinDCP) | BSD-3-Clause | `licenses/asdcplib.txt` |
| OpenJPEG 2.5.3 | JPEG 2000 on the CPU (`t1.c` changed for WinDCP) | BSD-2-Clause | `licenses/openjpeg.txt` |
| expat 2.6.4 | XML | MIT | `licenses/expat.txt` |
| Dear ImGui 1.91.9 | interface | MIT | `licenses/dear-imgui.txt` |
| Liberation Sans 2.00.1 | subtitle font used when none is chosen; embedded in the programs | SIL OFL 1.1 | `licenses/liberation-fonts.txt` |
| LtRt Matrix Decoder v0.4 | optional upmix | GPL-3.0-or-later | [LICENSE](LICENSE) |
| FreeSurround (Christian Kothe), from [RetroSurround](https://github.com/codanric/RetroSurround) | optional upmix | GPL-2.0-or-later | `licenses/freesurround.txt`, [LICENSE](LICENSE) |
| KISS FFT | FFT for FreeSurround | BSD-3-Clause | `licenses/kissfft.txt` |
| NVIDIA nvJPEG2000 | JPEG 2000 on the GPU; `nvjpeg2k_0.dll` | proprietary, redistributable | `NVJPEG2K-LICENSE.txt` |
| NVIDIA CUDA runtime | GPU processing; linked statically | proprietary, redistributable (CUDA Toolkit EULA) | `CUDA-EULA.txt` |

The NVIDIA components are free of charge but not open source. They may only be used by WinDCP, under NVIDIA's licence
agreements included with the package.

The FFmpeg DLLs are the unchanged LGPL shared build published by [FFmpeg-Builds](https://github.com/FFmpeg-Builds/FFmpeg-Builds)
(release `autobuild-2026-12-18-12-47`).
