// Project files (.wdcp): every conversion setting as UTF-8 "key=value" lines, so a job can be saved,
// reloaded in the window, queued, or run from the command line (--project / --batch).
#pragma once

#include "conversion_job.h"

#include <string>
#include <vector>

// The project as text (what SaveProject writes); also the fingerprint of a conversion for resuming it.
std::string ProjectText(const JobSettings& s);
bool SaveProject(const std::wstring& path, const JobSettings& s, std::string& err);
bool LoadProject(const std::wstring& path, JobSettings& s, std::string& err);
// A batch list: one project path per line (blank lines and lines starting with # are ignored).
bool LoadBatchList(const std::wstring& path, std::vector<std::wstring>& projects, std::string& err);
