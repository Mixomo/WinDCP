// SPDX-License-Identifier: GPL-3.0-or-later
// Logic-steered LtRt (matrix surround) decoder, ported from "LtRt Matrix Decoder" v0.4 (GPLv3; see
// reference_projects/LtRtMatrixDecoder). This file and ltrt_decoder.cpp are GPLv3: distributing a build that includes them
// puts the whole program under the terms of the GPL. To leave them out, remove both files and upmix mode 5.
#pragma once

#include <cstddef>
#include <memory>

class LtRtDecoder {
public:
    explicit LtRtDecoder(double sampleRate);
    ~LtRtDecoder();
    // One sample of the stereo pair -> left, right, centre, surround (mono). Scale: full scale = 1.
    void Process(double lt, double rt, double& left, double& right, double& centre, double& surround);

private:
    struct State;
    std::unique_ptr<State> m;
};
