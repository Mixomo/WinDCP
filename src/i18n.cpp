#include "i18n.h"

#include <windows.h>

#include <atomic>

namespace {
std::atomic<Lang> g_lang{Lang::Es};
}

Lang CurrentLang() { return g_lang.load(); }
void SetLang(Lang l) { g_lang.store(l); }

// The display language of Windows, not the regional format: an English Windows set to a Spanish region stays English.
Lang SystemLang() {
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_SPANISH ? Lang::Es : Lang::En;
}
