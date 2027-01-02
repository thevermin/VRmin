#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <set>
inline std::string folded(std::string s) {
    for(auto &c:s) c=char(std::tolower((unsigned char)c));
    return s;
}
// A user launching two games outside VRmin is ambiguous. Never close either by guessing.
inline std::string chooseGame(const std::set<std::string> &running,const std::string &requested) {
    if (!requested.empty()) return running.count(folded(requested))?folded(requested):"";
    return running.size()==1?*running.begin():"";
}
