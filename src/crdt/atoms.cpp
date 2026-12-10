/* atoms.cpp — see include/voidpalabra/crdt/atoms.hpp. */
#include "voidpalabra/crdt/atoms.hpp"

#include "voidpalabra/canonical.hpp"
#include "internal.hpp"
#include "cJSON.h"

namespace voidpalabra {

namespace {

void put_u32(std::string& out, std::uint32_t v) {
    for (int k = 0; k < 4; ++k) out.push_back(static_cast<char>((v >> (8 * k)) & 0xFF));
}

void put_text(std::string& out, const std::string& s) {
    put_u32(out, static_cast<std::uint32_t>(s.size()));
    out += s;
}

/* One OrSet, at `path`: its adds and its retirements. Read straight from the JSON,
 * so a value keeps the spelling the document gives it (lowercase hex, which
 * `validate` already insists on). */
void emit(const cJSON* set, const std::vector<std::string>& path, Atoms& out) {
    if (!set || !cJSON_IsObject(set)) return;
    const cJSON* a = crdt::get(set, "a");
    for (const cJSON* it = a ? a->child : nullptr; it; it = it->next) {
        if (!it->string || !cJSON_IsString(it) || !it->valuestring) continue;
        Atom at;
        at.add = true;
        at.path = path;
        at.tag = it->string;
        at.value = it->valuestring;
        reconcile::Id id = atom_id(at);
        out.emplace(std::move(id), std::move(at));
    }
    const cJSON* r = crdt::get(set, "r");
    for (const cJSON* it = r ? r->child : nullptr; it; it = it->next) {
        if (!cJSON_IsString(it) || !it->valuestring) continue;
        Atom at;
        at.add = false;
        at.path = path;
        at.tag = it->valuestring;
        reconcile::Id id = atom_id(at);
        out.emplace(std::move(id), std::move(at));
    }
}

/* Every member of a map of registers: `fields`. */
void emit_fields(const cJSON* fields, std::vector<std::string> path, Atoms& out) {
    if (!fields || !cJSON_IsObject(fields)) return;
    for (const cJSON* f = fields->child; f; f = f->next) {
        if (!f->string) continue;
        path.push_back(f->string);
        emit(f, path, out);
        path.pop_back();
    }
}

}  // namespace

std::string atom_bytes(const Atom& a) {
    std::string out;
    out.push_back(a.add ? 'a' : 'r');
    put_u32(out, static_cast<std::uint32_t>(a.path.size()));
    for (const std::string& k : a.path) put_text(out, k);
    put_text(out, a.tag);
    if (a.add) put_text(out, a.value);
    return out;
}

reconcile::Id atom_id(const Atom& a) {
    std::string buf = "voidpalabra/v" + std::to_string(kCanonVersion) + "/atom/";
    buf.push_back('\0');
    buf += atom_bytes(a);
    Digest d = sha256(buf);
    return reconcile::Id(reinterpret_cast<const char*>(d.data()), d.size());
}

/* The positions are SPEC §5.2's, spelled out rather than discovered: a walk that
 * guessed "this object looks like an OrSet" would take a rune whose id is "a" for
 * one. */
Atoms atoms_of(const Doc& doc) {
    Atoms out;
    const cJSON* root = doc.root;
    if (!root) return out;
    if (const cJSON* ms = crdt::get(root, "mantles"); ms && cJSON_IsObject(ms)) {
        for (const cJSON* m = ms->child; m; m = m->next) {
            if (!m->string) continue;
            std::vector<std::string> mp = {"mantles", m->string};
            auto at = [&](const char* k) { auto p = mp; p.push_back(k); return p; };
            emit(crdt::get(m, "present"), at("present"), out);
            emit_fields(crdt::get(m, "fields"), at("fields"), out);
            emit(crdt::get(m, "edges"), at("edges"), out);
            const cJSON* rs = crdt::get(m, "runes");
            for (const cJSON* r = rs && cJSON_IsObject(rs) ? rs->child : nullptr; r; r = r->next) {
                if (!r->string) continue;
                std::vector<std::string> rp = {"mantles", m->string, "runes", r->string};
                auto rat = [&](const char* k) { auto p = rp; p.push_back(k); return p; };
                emit(crdt::get(r, "present"), rat("present"), out);
                emit_fields(crdt::get(r, "fields"), rat("fields"), out);
                emit(crdt::get(r, "tags"), rat("tags"), out);
            }
        }
    }
    if (const cJSON* gs = crdt::get(root, "glyphs"); gs && cJSON_IsObject(gs)) {
        for (const cJSON* g = gs->child; g; g = g->next) {
            if (!g->string) continue;
            emit(crdt::get(g, "present"), {"glyphs", g->string, "present"}, out);
            emit_fields(crdt::get(g, "fields"), {"glyphs", g->string, "fields"}, out);
        }
    }
    return out;
}

reconcile::Set id_set(const Atoms& atoms) {
    std::vector<reconcile::Id> ids;
    ids.reserve(atoms.size());
    for (const auto& kv : atoms) ids.push_back(kv.first);
    return reconcile::Set(std::move(ids));
}

Doc compose(const std::vector<const Atom*>& atoms) {
    Doc doc;
    doc.root = cJSON_CreateObject();
    cJSON_AddNumberToObject(doc.root, "palabra", 1);
    for (const Atom* a : atoms) {
        if (!a || a->path.empty()) continue;
        cJSON* node = doc.root;
        for (const std::string& k : a->path) {
            cJSON* next = cJSON_GetObjectItemCaseSensitive(node, k.c_str());
            if (!next) {
                next = cJSON_CreateObject();
                cJSON_AddItemToObject(node, k.c_str(), next);
            }
            node = next;
        }
        cJSON* adds = cJSON_GetObjectItemCaseSensitive(node, "a");
        if (!adds) adds = cJSON_AddObjectToObject(node, "a");
        cJSON* rets = cJSON_GetObjectItemCaseSensitive(node, "r");
        if (!rets) rets = cJSON_AddArrayToObject(node, "r");
        if (a->add) {
            /* One tag, one value, in a document that validated; a second spelling
             * would be a duplicate member, which `validate` refuses. */
            if (!cJSON_GetObjectItemCaseSensitive(adds, a->tag.c_str()))
                cJSON_AddStringToObject(adds, a->tag.c_str(), a->value.c_str());
        } else {
            cJSON_AddItemToArray(rets, cJSON_CreateString(a->tag.c_str()));
        }
    }
    return doc;
}

}  // namespace voidpalabra
