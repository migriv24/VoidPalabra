/* atoms.hpp — an enriched document, taken apart into the pieces that never change.
 *
 * Every node of an enriched document (SPEC §5.2) is either a map or an observed-
 * remove set, and `join` is union on both (§5.1, §5.3). So a document IS a set: the
 * set of its ATOMS, one per add (where, tag, value) and one per retired tag (where,
 * tag). Joining two documents is the union of their atom sets, and a delta — "what b
 * holds that a does not" — is exactly atoms(b) minus atoms(a), recomposed.
 *
 * This is the join decomposition of a δ-state CRDT (Enes, Almeida, Baquero and
 * Leitão, "Efficient Synchronization of State-based CRDTs", ICDE 2019): an atom is
 * join-irreducible, and the decomposition is unique. It is what lets
 * reconciliation (reconcile.hpp) send a peer only what it lacks, with no history,
 * no version vector and no memory of what the peer was sent before.
 *
 * An atom is named by SHA-256 over its bytes, under its own domain (SPEC §3), so a
 * set of atoms is a set of 32-byte ids that reconcile.hpp can range over.
 *
 * Two documents with equal atom sets hold the same STATE, even when their bytes
 * differ: a map with nothing in it — a mantle whose runes all arrived as deltas
 * before any of its own fields, an empty `glyphs` — carries no atom. Equality of
 * state is equality of atom sets; `canon_doc` equality is the stricter equality of
 * representations.
 */
#pragma once

#include <map>
#include <string>
#include <vector>

#include "voidpalabra/join.hpp"
#include "voidpalabra/reconcile.hpp"

namespace voidpalabra {

struct Atom {
    bool add = true;                  // an add, or the retirement of a tag
    std::vector<std::string> path;    // the keys from the root to the OrSet
    Tag tag;
    std::string value;                // adds only: as the document holds it (lowercase hex)
};

/* Injective: u8 'a' or 'r' | u32 path length | each key as u32 length + bytes |
 * the tag as u32 length + bytes | for an add, the value as u32 length + bytes.
 * Little-endian. */
std::string atom_bytes(const Atom& a);

/* SHA-256 of "voidpalabra/v<CANON_VERSION>/atom/\0" followed by atom_bytes. 32 raw
 * bytes. */
reconcile::Id atom_id(const Atom& a);

using Atoms = std::map<reconcile::Id, Atom>;

/* Every atom of a document, at every position §5.2 names an OrSet. Anything else in
 * the document — nothing, if it validates — carries no atom. */
Atoms atoms_of(const Doc& doc);

reconcile::Set id_set(const Atoms& atoms);

/* A document holding exactly these atoms: `{"palabra": 1, ...}` with only the maps
 * the atoms need. It validates whenever the atoms came from a document that did. */
Doc compose(const std::vector<const Atom*>& atoms);

}  // namespace voidpalabra
