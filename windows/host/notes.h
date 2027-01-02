#pragma once
#include "json.h"
#include <algorithm>

// A retried creation or update returns its original acknowledgement. Never overwrite a newer revision.
inline Json updateNote(Json &notes, const Json &m, const std::string &newId, long long now) {
    Json r=Json::object().set("type","notes").set("lid",m["lid"]).set("token",m["noteToken"]);
    const auto token=m["noteToken"].str(), id=m["nid"].str();
    if (notes.t!=Json::Arr || token.empty() || token.size()>256 || m["text"].t!=Json::Str ||
        m["text"].s.size()>262144) return r.set("err","guardar");
    Json *entry=nullptr;
    for (auto &n:notes.a) {
        if (n["creation"].str()==token || n["last"].str()==token) {
            if (n["last"].str()!=token || n["text"].str()!=m["text"].str() ||
                (!id.empty() && id!=n["id"].str())) return r.set("err","conflict");
            entry=&n;
            break;
        }
        if (!id.empty() && id==n["id"].str()) entry=&n;
    }
    if (!entry) {
        if (!id.empty()) return r.set("err","conflict");
        if (newId.empty() || notes.a.size()>=1000) return r.set("err","guardar");
        notes.push(Json::object().set("id",newId).set("creation",token));
        entry=&notes.a.back();
    } else if ((*entry)["last"].str()!=token && (*entry)["at"].num()!=m["noteBase"].num())
        return r.set("err","conflict");
    if ((*entry)["last"].str()!=token) {
        now=std::max(now,(long long)(*entry)["at"].num()+1);
        entry->set("text",m["text"]).set("at",now).set("last",token);
    }
    return r.set("saved",Json::object().set("id",(*entry)["id"]).set("at",(*entry)["at"])
        .set("lid",m["lid"]).set("token",token));
}
