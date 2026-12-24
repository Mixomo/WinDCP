// Minimal XML tree on top of expat (namespaces resolved, attributes kept, text trimmed).
#pragma once

#include <map>
#include <string>
#include <vector>

struct XNode {
    std::string name, ns, text;
    std::vector<XNode> kids;
    std::map<std::string, std::string> attrs;
    const XNode* Find(const char* n) const {
        for (const XNode& k : kids) if (k.name == n) return &k;
        return nullptr;
    }
    std::string Text(const char* n) const {
        const XNode* k = Find(n);
        return k ? k->text : std::string();
    }
    std::string Attr(const char* n) const {
        auto it = attrs.find(n);
        return it == attrs.end() ? std::string() : it->second;
    }
};

bool ParseXml(const std::string& xml, XNode& root, std::string& err);
