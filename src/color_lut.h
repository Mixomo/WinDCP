// 3D colour LUT in the Adobe/Resolve ".cube" text format.
#pragma once

#include <string>
#include <vector>

// RGB triples, red varies fastest; `size` is the number of points per axis. 1D LUTs and domains other than 0..1 are refused.
bool LoadCubeLut(const std::wstring& path, std::vector<float>& rgb, int& size, std::string& err);
