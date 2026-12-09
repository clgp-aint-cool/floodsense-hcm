#pragma once
#include <map>
#include "Arduino.h"
namespace mock { extern std::map<std::string, std::map<std::string, std::string>> nvs; }
class Preferences {
public:
    bool begin(const char* ns, bool ro) {
        if (ro && !mock::nvs.count(ns)) return false;
        ns_ = ns; mock::nvs[ns_];
        return true;
    }
    bool isKey(const char* k) { return mock::nvs[ns_].count(k) > 0; }
    String getString(const char* k, const char* def) {
        auto& m = mock::nvs[ns_]; auto it = m.find(k);
        return it == m.end() ? String(def) : String(it->second);
    }
    size_t putString(const char* k, const String& v) { mock::nvs[ns_][k] = v.str(); return v.length(); }
    void end() {}
private:
    std::string ns_;
};
