#include "i18n.h"
#include "xml_tree.h"

#include "expat.h"

#include <cstring>

namespace {

struct XmlBuild {
    XNode root;
    std::vector<XNode*> stack;
    bool started = false;
    XML_Parser parser = nullptr;
};

void XMLCALL OnStart(void* ud, const XML_Char* name, const XML_Char** atts) {
    XmlBuild* b = (XmlBuild*)ud;
    // no DCP document nests this far; a hostile one would exhaust the stack of whatever walks the tree
    if (b->stack.size() >= 200) { XML_StopParser(b->parser, XML_FALSE); return; }
    XNode n;
    const char* bar = std::strchr(name, '|');
    if (bar) { n.ns.assign(name, bar); n.name = bar + 1; } else n.name = name;
    for (int i = 0; atts[i]; i += 2) {
        const char* an = std::strchr(atts[i], '|');
        n.attrs[an ? an + 1 : atts[i]] = atts[i + 1];
    }
    XNode* node;
    if (!b->started) { b->root = n; node = &b->root; b->started = true; }
    else { b->stack.back()->kids.push_back(n); node = &b->stack.back()->kids.back(); }
    b->stack.push_back(node);
}
void XMLCALL OnEnd(void* ud, const XML_Char*) { XmlBuild* b = (XmlBuild*)ud; if (!b->stack.empty()) b->stack.pop_back(); }
void XMLCALL OnText(void* ud, const XML_Char* s, int len) {
    XmlBuild* b = (XmlBuild*)ud;
    if (!b->stack.empty()) b->stack.back()->text.append(s, (size_t)len);
}

std::string Trim(const std::string& s) {
    auto ws = [](char c) { return c == ' ' || c == 9 || c == 13 || c == 10; };
    size_t a = 0, b = s.size();
    while (a < b && ws(s[a])) ++a;
    while (b > a && ws(s[b - 1])) --b;
    return s.substr(a, b - a);
}

void TrimAll(XNode& n) {
    n.text = Trim(n.text);
    for (XNode& k : n.kids) TrimAll(k);
}

} // namespace

bool ParseXml(const std::string& xml, XNode& root, std::string& err) {
    XmlBuild b;
    XML_Parser p = XML_ParserCreateNS("UTF-8", '|');
    b.parser = p;
    XML_SetUserData(p, &b);
    XML_SetElementHandler(p, OnStart, OnEnd);
    XML_SetCharacterDataHandler(p, OnText);
    const bool ok = XML_Parse(p, xml.data(), (int)xml.size(), 1) != XML_STATUS_ERROR;
    if (!ok) err = std::string(XML_ErrorString(XML_GetErrorCode(p))) + tr(" en la línea ", " at line ") + std::to_string(XML_GetCurrentLineNumber(p));
    XML_ParserFree(p);
    if (ok) { root = b.root; TrimAll(root); }
    return ok;
}
