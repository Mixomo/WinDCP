# FreeSurround decoder

Stereo (Lt/Rt) to surround upmixer that steers the sound frequency by frequency.

- Decoder (`freesurround_decoder.*`, `channelmaps.*`): Copyright (C) 2007-2010 Christian Kothe, GPL-2.0-or-later.
- KISS FFT (`kiss_fft*`, `_kiss_fft_guts.h`): Copyright (c) 2003-2010 Mark Borgerding, BSD-3-Clause (`LICENSE-kissfft.txt`).

Source files taken unchanged from the `Source` folder of [RetroSurround](https://github.com/codanric/RetroSurround)
(Daniel Ricardo), branch `main`, commit `42055ae`, on 2026-12-23. The rest of RetroSurround (the JUCE plug-in) is not used.
They are built with `kiss_fft_scalar=double`. The GPL version 2 "or later" terms let WinDCP ship them under GPL-3.0-or-later;
the text of the GPL is in the `LICENSE` file at the root of WinDCP.
