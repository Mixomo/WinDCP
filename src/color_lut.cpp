#include "i18n.h"
#include "color_lut.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

bool LoadCubeLut(const std::wstring& path, std::vector<float>& rgb, int& size, std::string& err) {
    std::ifstream f(path);
    if (!f) { err = tr("no se puede abrir el archivo LUT", "cannot open the LUT file"); return false; }
    size = 0;
    rgb.clear();
    std::string line;
    if (path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".3dl") == 0) {
        // Lustre / Flame .3dl: a line with the input mesh, then integer triples with BLUE varying fastest. The output depth
        // (10, 12 or 16 bit) follows from the largest value.
        std::vector<float> v;
        float top = 0;
        while (std::getline(f, line)) {
            std::istringstream in(line);
            std::vector<float> n;
            for (float x; in >> x;) n.push_back(x);
            if (!size && n.size() > 3) size = (int)n.size();
            else if (size && n.size() == 3)
                for (float x : n) { v.push_back(x); if (x > top) top = x; }
        }
        if (size < 2 || size > 129 || v.size() != (size_t)size * size * size * 3 || top <= 0) { err = tr("el archivo .3dl no es un LUT 3D completo", "the .3dl file is not a complete 3D LUT"); return false; }
        const float scale = top <= 1023 ? 1023.0f : top <= 4095 ? 4095.0f : 65535.0f;
        rgb.resize(v.size());
        const size_t N = (size_t)size;
        for (size_t r = 0; r < N; ++r)
            for (size_t g = 0; g < N; ++g)
                for (size_t b = 0; b < N; ++b)
                    for (int c = 0; c < 3; ++c) rgb[((b * N + g) * N + r) * 3 + c] = v[((r * N + g) * N + b) * 3 + c] / scale;
        return true;
    }
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (line.compare(0, 11, "LUT_3D_SIZE") == 0) { size = std::atoi(line.c_str() + 11); rgb.reserve((size_t)size * size * size * 3); continue; }
        if (line.compare(0, 11, "LUT_1D_SIZE") == 0) { err = tr("las LUT 1D no se admiten; use un archivo .cube 3D", "1D LUTs are not supported; use a 3D .cube file"); return false; }
        if (line.compare(0, 10, "DOMAIN_MIN") == 0 || line.compare(0, 10, "DOMAIN_MAX") == 0) {
            float a = 0, b = 0, c = 0;
            if (std::sscanf(line.c_str() + 10, "%f %f %f", &a, &b, &c) == 3) {
                const bool isMax = line[8] == 'A';
                if (isMax ? (a != 1.0f || b != 1.0f || c != 1.0f) : (a != 0.0f || b != 0.0f || c != 0.0f)) { err = tr("no se admiten dominios de LUT distintos de 0..1", "LUT domains other than 0..1 are not supported"); return false; }
            }
            continue;
        }
        if (!(line[0] == '-' || line[0] == '.' || (line[0] >= '0' && line[0] <= '9'))) continue;   // TITLE and other keywords
        float r, g, b;
        if (std::sscanf(line.c_str(), "%f %f %f", &r, &g, &b) == 3) { rgb.push_back(r); rgb.push_back(g); rgb.push_back(b); }
    }
    if (size < 2 || size > 129) { err = tr("el archivo .cube no tiene un LUT_3D_SIZE válido", "the .cube file has no valid LUT_3D_SIZE"); return false; }
    if (rgb.size() != (size_t)size * size * size * 3) { err = tr("el archivo .cube contiene ", "the .cube file holds ") + std::to_string(rgb.size() / 3) + tr(" entradas, se esperaban ", " entries, expected ") + std::to_string((size_t)size * size * size); return false; }
    return true;
}
