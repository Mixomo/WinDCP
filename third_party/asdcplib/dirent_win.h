// Minimal POSIX dirent API over FindFirstFile, for asdcplib on Windows (WinDCP build).
#ifndef WINDCP_DIRENT_WIN_H
#define WINDCP_DIRENT_WIN_H

#include <windows.h>
#include <string.h>
#include <stdlib.h>
#include <string>

#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#define DT_LNK 10
struct dirent { char d_name[MAX_PATH]; unsigned char d_type; };

struct DIR_WIN {
    HANDLE h;
    WIN32_FIND_DATAA fd;
    bool first;
    dirent ent;
};
typedef DIR_WIN DIR;

inline DIR* opendir(const char* name) {
    std::string pattern = std::string(name) + "\*";
    DIR* d = (DIR*)calloc(1, sizeof(DIR));
    if (!d) return 0;
    d->h = FindFirstFileA(pattern.c_str(), &d->fd);
    if (d->h == INVALID_HANDLE_VALUE) { free(d); return 0; }
    d->first = true;
    return d;
}

inline dirent* readdir(DIR* d) {
    if (!d) return 0;
    if (d->first) d->first = false;
    else if (!FindNextFileA(d->h, &d->fd)) return 0;
    strncpy(d->ent.d_name, d->fd.cFileName, MAX_PATH - 1);
    d->ent.d_type = (d->fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? DT_DIR : DT_REG;
    d->ent.d_name[MAX_PATH - 1] = 0;
    return &d->ent;
}

inline int closedir(DIR* d) {
    if (!d) return -1;
    FindClose(d->h);
    free(d);
    return 0;
}

#endif
