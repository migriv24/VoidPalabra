# Void Palabra — Specification (v0.0.1)

The normative, language-agnostic contract. What any implementation must do to
interoperate: the **canonical form** (§2–§4), the **enriched document** that
carries the merge law (§5), and the **utterance and history graph** that name
change rather than state (§8). All three are built; nothing else in the bundle
is.

Written in the shape of `VoidCore:SPEC.md`, and offered to Void Core in answer to
their 2026-07-27 note: *"If your spec lands and is as small and language-neutral as
you describe, we would rather adopt it than grow a second one."* It is deliberately
independent of Void Palabra — an implementation of §2 needs a hash function, a
sorter, and nothing else.

Keywords MUST / MUST NOT / SHOULD / MAY are used in the RFC 2119 sense.

---

## 1. What this specifies, and why it exists

A **canonical form** is a function from a value to bytes such that two peers holding
the same value produce the same bytes, whatever route the value arrived by.

The requirement it exists to satisfy:

> Two peers holding the same Void Core slice, reached by any route, MUST compute
> the same bytes — and therefore the same name.

"Any route" is load-bearing. One peer authored runes in one order; another received
them reversed over a lossy transport; a third rebuilt the slice from storage. All
three MUST agree.

### 1.1 Why not canonical JSON

Canonical JSON (sorted keys, no whitespace) is the obvious candidate and is not
sufficient. Three hazards, each of which surfaces as *two peers disagree*:

1. **The int/float ambiguity.** `1` and `1.0` are the same JSON value and different
   JSON text. Void Core hit exactly this: its `provenance` hash is canonical JSON,
   and `{"n": 1}` and `{"n": 1.0}` hash differently because Python writes `1.0`
   where JavaScript writes `1` (`VoidCore:conformance/scry/07-provenance.json`).
2. **Float formatting.** Shortest-round-trip repr is not universal across languages
   or standard libraries.
3. **String escaping.** `/`, non-ASCII, and the surrogate range admit multiple
   legal encodings of one string.

A tagged, length-prefixed binary form decides all three by construction rather than
by inheriting whatever the nearest JSON writer does.

### 1.2 The one design rule

A serializer MUST be told, for every sequence, whether its order is **real** or
**arbitrary**. This is the whole content of the specification and the reason there
are two sequence encodings.

> **When in doubt, preserve order.** Discarding an order that turns out to be real
> is a silent wrong answer. Preserving an order that turns out to be arbitrary
> costs a false conflict. The failure modes are not symmetric, so the default MUST
> NOT be symmetric either.

---

## 2. The encoding **[normative]**

A value is encoded as a one-byte **tag** followed by a tag-specific body. All
lengths and counts are unsigned LEB128 **varints** (7 bits per byte, low group
first, high bit set on all but the last).

| tag | type | body |
|---|---|---|
| `0x00` | null | — |
| `0x01` | false | — |
| `0x02` | true | — |
| `0x03` | integer | varint of the zigzag encoding of the value |
| `0x04` | float | 8 bytes, IEEE-754 binary64, **big-endian** |
| `0x05` | string | varint byte-length, then UTF-8 bytes |
| `0x06` | bytes | varint length, then the bytes |
| `0x07` | sequence | varint count, then each encoded item **in order** |
| `0x08` | map | varint count, then each `(key, value)` encoded pair |
| `0x09` | set | varint count, then each encoded item |

Zigzag of a signed integer `n` is `(n << 1) ^ (n >> 63)` with `>>` arithmetic.

### 2.1 Numbers

- A value that is mathematically integral and exactly representable as a signed
  64-bit integer MUST be encoded with tag `0x03`. This makes `1`, `1.0` and `-0.0`
  encode as `1`, `1` and `0` respectively.
- Any other finite number MUST be encoded with tag `0x04`.
- `NaN`, `+Infinity` and `-Infinity` MUST be **rejected**. They have no canonical
  form and MUST NOT be encoded as anything.

> The integral fold is not an optimization. cJSON — and every JSON parser that
> stores numbers as doubles — cannot distinguish `1` from `1.0`, so without the
> fold the bytes would depend on how a host happened to write a literal.

### 2.2 Strings

- Input MUST be valid UTF-8. Invalid UTF-8 MUST be rejected, including overlong
  forms, surrogates (`U+D800`–`U+DFFF`), and values above `U+10FFFF`.
- Strings are **not escaped**; the length prefix delimits them. Consequently
  `["ab","c"]` and `["a","bc"]` MUST encode differently.
- **Unicode normalization is NOT applied.** Callers MUST supply NFC — §6.1, normative.

### 2.3 Maps

- Keys MUST be strings.
- Pairs MUST be sorted by the **encoded key bytes**, ascending, compared as
  unsigned octets. Sorting by the raw string is *not* equivalent and MUST NOT be
  substituted.
- Duplicate keys MUST be rejected.

### 2.4 Sets

- Items MUST be sorted by their **encoded bytes**, ascending, as unsigned octets.
- Duplicate items MUST be **removed**, and the count is the count after removal.

> Deduplication is normative, not cosmetic. A set encoding that preserved
> multiplicity would break **idempotence** (`a ⊔ a = a`), so a peer that received a
> duplicate over a lossy transport would diverge from one that did not. Sorting is
> presentation; deduplication is the algebra.

### 2.5 Sequences

Items are encoded in the order given. A sequence MUST be used wherever an order is
or may be meaningful — including any value the implementation does not interpret.

---

## 3. Domain separation and naming **[normative]**

A **digest** is `SHA-256(header ‖ payload)` where the payload is the §2 encoding and
the header is the ASCII string

```
voidpalabra/v<CANON_VERSION>/<kind>/<policy>\0
```

- `CANON_VERSION` is the integer version of this encoding. It MUST be incremented
  whenever a change moves any byte.
- `kind` is `rune`, `mantle` or `slice` (§4), or `utterance` or `cut` (§8), and
  prevents two structurally identical payloads of different types from colliding.
  Two names built from the same bytes under different kinds are unrelated, which
  is what lets §8 add kinds without touching §4's vectors.
- `policy` is the §4.4 policy string, or **empty** for a kind that carries no
  policy (`utterance`, `cut`). The slot stays present so the header format is one
  format rather than one per kind.
- The header terminates with a NUL byte, which cannot occur in the ASCII fields.

A **version name** is `"v:"` followed by the lowercase hex of the 32-byte slice
digest. §8 adds two more names on the same rule: `"u:"` for an utterance and
`"c:"` for a cut. The prefixes are distinct because the objects are, and a
comparison across two of them is always a mistake.

**SHA-256** is mandated rather than a faster hash because it is universal and is
hardware-accelerated on the ESP32, which Palabra requires to be a full peer.

---

## 4. Void Core bindings **[normative]**

This section maps `VoidCore:SPEC.md` §2–§3 shapes onto §2. It is the only part that
depends on Void Core; §2 and §3 stand alone.

### 4.1 Rune

Encoded as a map with exactly these keys: `spirit` (a map of `id`, `name`),
`glyph`, `facets` (a map of exactly `who`, `what`, `when`, `where`, `why`, `how`),
`tags`, `content`, `relations`, and `placement` if the policy includes it.

- **Defaults MUST be applied before encoding** (`VoidCore:SPEC.md §3.2`), so a
  partial rune and its fully-hydrated twin produce identical bytes.
- A rune with no `spirit.id` MUST be rejected.
- `tags` MUST be a **set** — Core treats tags as membership (`§5`) and their join is
  an OR-Set.
- `content` MUST be encoded generically per §2, **preserving all sequence order**.
  Core does not interpret content (`§3.2`), so an implementation of this spec MUST
  NOT either.
- `relations` is reserved by Core; it MUST be a **sequence** (see §1.2).

### 4.2 Mantle

A map with keys `id`, `name`, `domain`, `runes`, `tags`, `edges`, `rules`.

- A mantle with no `name` MUST be rejected.
- `runes` MUST be a **set**. This is required by `VoidCore:SPEC.md §4`: rune order
  is preserved but not semantic, and *"an order-sensitive consumer (a canonical
  form, a content hash, a sync join) MUST be order-insensitive at the Core level."*
  There MUST NOT be an option to make rune order significant.
- `edges` (from `layout.edges`) MUST be a **set**, per §4.3.
- `rules` is reserved by Core; it MUST be a **sequence**.

### 4.3 Link

A map with keys `from`, `to`, `relation`, `weight`, `directed`, defaults applied per
`VoidCore:SPEC.md §3.7` (`""`, `1.0`, `true`).

- If `directed` is false, `from` and `to` MUST be sorted ascending before encoding.
  An undirected wire is the same wire read from either end, and the canonical form
  MUST be invariant under exactly the deformations that do not change meaning — and
  under nothing else. If `directed` is true they MUST NOT be reordered.

### 4.4 Slice, and what is excluded

The **versioned slice** of a Void Core state document is a **map** with exactly
two members:

| member | encoding |
|---|---|
| `mantles` | a **set** of §4.2 mantles. Names MUST be unique; duplicates MUST be rejected |
| `glyphs` | a **map** from glyph name to §4.5 declaration |

An **absent** `glyphs` key and an **empty** one MUST encode identically — the same
hydration rule §4.1 applies to a partial rune. A document written before the key
existed and one that declares nothing are the same state, and an implementation
that distinguished them would report a change where none happened.

> **`glyphs` joined the slice at `CANON_VERSION` 3** (2026-09-03), when Void Core
> 0.2.14 added `state.glyphs` — the declarations that say what a rune's content
> means. The slice was `mantles` alone and was encoded as a bare set; it is now a
> two-member map, so **every name moved**, including for documents that declare
> nothing. That is what the version counter is for.
>
> The line this settles is not "is the key data?" — `domains` is data too. It is:
>
> | key describes | example | versioned |
> |---|---|---|
> | the world this machine sits in | `domains`, `config` | no |
> | the thing the user made | `mantles`, `glyphs` | **yes** |
>
> A declaration is inert: Core stores `presentations` without reading it and
> executes none of it, so the forcing argument against `domains` — that syncing
> one runs device A's deploy command on device B — does not reach it. And
> excluding it has a measured cost rather than a theoretical one: sync a mantle
> without its declarations and the receiving peer holds the content in its
> document and cannot reach it through the projection, with **no error anywhere**.
> `mantles` and `glyphs` are a value and its type.

> **Naming and storing are different jobs, and this section is about naming.**
> The exclusions below say what may not contribute to a *version name*, because a
> name that moved when a deploy command changed would make two peers disagree
> about a cut they in fact share. They do **not** say a file format should discard
> those keys. An archive stores the whole document and names it by the slice — see
> §7. Conflating the two cost Void Hormiga a silent data-loss bug, reported
> 2026-08-21.

The following MUST NOT contribute to the digest:

| excluded | why |
|---|---|
| `domains` | holds real `build`/`deploy` commands; syncing one runs one device's deploy on another |
| `bindings` | resolved against local domains |
| `config` | setup, not content |
| `active` | a cursor |
| `scripts` | host-local |
| `_baseline` | dirty-tracking |
| `glyphs[…].source` | see §4.5 — how *this peer* resolved a declaration |

**Policy.** One flag, `include_view`, controls whether a rune's `placement` (Core's
view slice) is encoded. Both settings are correct — for different questions —
so the policy string MUST appear in the §3 header:

```
include_view=1   |   include_view=0
```

### 4.5 Glyph declaration

A **declaration** is the schema that says what a rune's content means
(`VoidCore:SPEC.md §2`). Palabra does not interpret one: `kind`, `fields`,
`presentations`, `kinds` and anything else an author writes are an application's
vocabulary, and Core itself stores `presentations` without reading it. A
declaration is therefore encoded as an ordinary §2.3 map of its members.

**One key MUST be excluded: `source`.**

Core stamps each descriptor `"source": "document"` or `"source": "host"` to record
whether a declaration traveled with the data or was registered by the host at
boot. That is an answer about **how this peer resolved the declaration**, not
about what the type is — the same schema is `document` on the peer that received
it and may be `host` on a peer whose application also registered it. Including it
would make two peers holding one schema compute different names for it, which is
the divergence §1 exists to prevent.

It is the same judgment as `domains`: real state, peer-local resolution, not
versioned content. The difference is that `source` sits *inside* a versioned key,
so it is excluded here rather than by omitting the key.

**An implementation MUST apply this exclusion in every place a declaration is
compared, not only when computing a name.** The reference implementation briefly
excluded `source` from the canonical form and not from the CRDT register that
carries a declaration across a merge, so two peers differing only in `source`
computed the same version name *and* reported a redeclaration conflict — the state
said "identical" and the merge said "you disagree". Neither answer was wrong on
its own, which is what made it worth stating normatively.

A `glyphs` value that is not a map, and a declaration that is not an object, MUST
be refused (§2 has no honest encoding for either).

---

## 5. The enriched document **[normative]**

A **join** over a bare Void Core state document is impossible, and this is the
reason the rest of this section exists.

> Two peers holding `{a}` and `{}` cannot distinguish *"I never had `a`"* from
> *"I removed `a`"*. Any join of bare state is therefore union, and **removes never
> propagate**.

Distinguishing them requires per-element metadata. An implementation MUST therefore
merge an **enriched document**, not a state document, and MUST provide the two
conversions in §5.4.

### 5.1 The primitive: an observed-remove set

One structure underlies everything here.

```jsonc
{ "a": { "<tag>": <value> },   // adds: a unique tag -> a value
  "r": [ "<tag>", … ] }        // removes: tags retired by an observed remove
```

- A **tag** MUST be unique across all peers and all time. Any collision-resistant
  unique identifier is acceptable; Void Core's `spirit.id` minting is the intended
  source.
- A value is **present** iff at least one tag maps to it and is not in `r`.
- **Add** MUST mint a fresh tag. **Remove** MUST retire exactly the tags *visible to
  the removing peer* and MUST NOT retire anything else.
- **`join` is union on both members**, and nothing else. The three laws follow by
  construction, because set union is commutative, associative and idempotent.

Two consequences are normative rather than incidental:

- **Add-wins.** A concurrent add carries a tag the remover never observed, so it
  survives. This is forced by the definition of remove, not chosen.
- **Version vectors MUST NOT be used** for this purpose. They are O(peers) and a
  mesh has unbounded peers. Tags are O(adds), which is a growth problem (§5.5), not
  a scaling wall.

The same primitive is used three ways, and an implementation MUST NOT introduce a
second: as a **set** (a rune's tags), as a **multi-value register** (a field, where
a write retires what it observed and adds one value), and as a **keyed map**
(presence of runes and mantles).

### 5.2 Shape

```jsonc
{ "palabra": 1,
  "mantles": { "<mantle name>": {
      "present": <OrSet>,
      "fields":  { "id": <Reg>, "domain": <Reg>,
                   "tags.<tag>": <Reg>, "rules": <Reg> },
      "runes":   { "<spirit.id>": {
          "present": <OrSet>,
          "fields":  { "spirit.name": <Reg>, "glyph": <Reg>,
                       "facets.<facet>": <Reg>, "content.<key>": <Reg>,
                       "placement": <Reg>, "relations": <Reg> },
          "tags":    <OrSet> } },
      "edges":   <OrSet> } },
  "glyphs":  { "<glyph name>": {
      "present": <OrSet>,
      "fields":  { "descriptor": <Reg> } } } }
```

- Runes MUST be keyed by **`spirit.id`**, which is immutable — so two peers renaming
  one rune are editing one object rather than creating two.
- Mantles are keyed by **name**, which Core makes unique (`SPEC §3.4`); a mantle's
  `id` is carried as an ordinary field.
- **Each content key MUST be its own register.** Two peers editing different fields
  of one rune therefore do not conflict, which is most of what makes concurrent
  editing tolerable.
- **Every member of the §4 canonical form MUST be carried.** A mantle's own `tags`
  (one register per tag, like `content`) and `rules` (one register), and a rune's
  `relations` (one register), were omitted until 2026-09-16. All three are hashed
  by §4, so `flatten(enrich(x)) == x` was false for any mantle that used them, and
  every merge that spliced mantles wrote them back empty. `rules` and `relations`
  are written only when they are not their default (absent or an empty array), so a
  document that never used them has the same enriched bytes it always had.
- **A register with no live value MUST NOT be emitted by `flatten` as `null`** where
  the key is optional (`content.*`, `tags.*`). No live value is what a removal
  leaves, and `null` is a value the user did not write.
- **A declaration MUST be ONE register holding the whole descriptor** — the opposite
  granularity, and deliberately so. Splitting content per key means two peers
  editing different fields of one rune do not conflict. Splitting a *schema* per
  key would let a merge assemble peer A's `fields` with peer B's `kind` and hand
  the result back as a type **neither peer declared**. A schema nobody wrote is
  worse than a disagreement somebody has to answer, so concurrent redeclaration
  surfaces as a conflict (§5.3) instead of being merged away.
- The register's value MUST be the declaration **with `source` excluded**, per
  §4.5 — the same rule that computes its name.

### 5.3 Merging and conflicts

`join` on two documents is defined recursively: union the maps, join the OrSets. An
implementation MUST satisfy, over arbitrary documents:

| law | statement |
|---|---|
| commutative | `a ⊔ b = b ⊔ a` |
| associative | `(a ⊔ b) ⊔ c = a ⊔ (b ⊔ c)` |
| idempotent | `a ⊔ a = a` |

Equality here means **byte-equality of the canonical form**, which requires:

> **Canonicalizing a document MUST normalize every OrSet before encoding** — sorting
> and deduplicating `a` and `r`. Without this, two representations of the same value
> receive different names, and `a ⊔ a = a` holds as a value while failing as a name.

A register with **more than one present value is a conflict**, and a conflict is a
value rather than an error. `sides` MUST be ordered canonically (by the encoded
value bytes) so that two peers naming the same divergence produce the same object.
No side is privileged; there is no "ours".

**A conflict is located by exactly one of two addresses:**

| where | locator | `field` |
|---|---|---|
| in a mantle | `mantle`, and `rune` for a rune-level register | e.g. `content.body`, `domain` |
| in a declaration | `glyph` | `descriptor` |

A declaration belongs to the document rather than to any mantle, so a glyph
conflict MUST NOT be reported with an empty mantle name standing in for one — a
renderer given `""` prints a blank where a name should be. Implementations MUST
enumerate conflicts in a deterministic order so that two peers list them
identically.

**A conflict is one of two kinds.** `"kind": "conflict"` is the value conflict above
— its rendering, and therefore its name, is unchanged. `"kind":
"deleted_while_edited"` reports a thing that one peer removed while another changed
something beneath it (§5.7): `field` is `"present"`, and `sides` are the canonical
strings `"deleted"` and `"kept"`, in canonical order.

- It MUST be reported at the **outermost** removed thing only: a mantle, else a
  rune, else a glyph declaration.
- A thing whose `present` set has **no retired tags** has never been present on this
  peer and MUST NOT be reported — deltas arrive in any order, and an edit can land
  before the creation it edits.
- Value conflicts inside a removed thing MUST NOT be reported. Nothing shows them,
  and the question a user can answer is whether the removal stands.

### 5.4 The round-trip law

```
flatten(enrich(x)) == x
```

for any state `x` that contains no conflicts, compared through §4's canonical form.
This is the law `VoidCore:scry/roundtrip.py` holds a Lens to, for the same reason: a
mapping written separately for each direction drifts into silent data loss.

**"Compared through §4's canonical form" is load-bearing, and an implementation
MUST NOT present this law without it.** §4 names the *versioned slice*, so what
round-trips is `mantles` and `glyphs`. `flatten` returns the slice, not the
document: `config`, `domains`, `bindings` and `active` are not in it and never
were. A caller who writes the result back as their whole state document loses
every one of them.

The correct use is to **splice**: take the slice out of the flattened result and
put it into the document you already have, which keeps this device's peer-local
resolution its own. A host whose document is also governed by Void Core's
memento-based undo MUST clear or rebase that undo stack when it splices; otherwise
an undo reverts the merged changes, and the next observation (§5.7) records the
revert as this peer's own act. Void Core 0.2.14 §2(c) makes the same point from the other
side — *"if you RECONSTRUCT the state document rather than round-tripping it, you
will drop `glyphs`"* — and the document will grow keys again.

### 5.5 Growth

Tags and retired tags accumulate and this specification does **not** say how to
prune them. Safe pruning requires knowing what every peer has seen, which an open
mesh does not know — the same property that makes reconciliation cheap. This is a
genuinely unsolved problem and is stated here so no implementer assumes otherwise.

### 5.6 Documents from peers **[normative]**

A document or delta received from another peer is **hostile input**, and an
implementation MUST check it before any part of it is joined, flattened or
compared. The check is all-or-nothing: a document with one bad member is refused
whole.

| rule | the failure it prevents |
|---|---|
| the root is `{"palabra": 1, "mantles"?, "glyphs"?}` and nothing else | merging structure this implementation cannot check; a newer shape is refused, stopping sync visibly |
| every node is a kind (§5.2) its position allows | a node of the wrong kind made `join` non-commutative, and two peers never converged again |
| every OrSet is exactly `{"a": {tag: lowercase hex}, "r": [tag]}` | an `a` that was an array crashed the reader; `"AB"` and `"ab"` decoded to different bytes |
| no object names a member twice | parsers disagree about which duplicate wins, so two peers read one document differently |
| every register, tag-set and edge value is canonical (`encode(decode(v)) == v`) | one value spelled two ways was read as two values — a conflict that flattens identically on both sides |
| names and tags are non-empty; a declaration value is a map | members Core cannot hold |

A delta is a document with parts missing, so every member is optional.

**Decoding (§2) MUST be bounded by its input**, because a per-message size ceiling
stops none of the following — each payload is a few bytes:

- a count or length larger than the bytes that remain MUST be refused before
  anything is allocated for it (nine bytes once demanded 2⁶³ elements);
- running out of input inside a value MUST be a failure (a truncated sequence once
  decoded to `[true, null, null]`);
- nesting deeper than the JSON parser's own limit MUST be refused (it overflowed the
  stack);
- a varint longer than ten bytes, an unknown tag, and a map key that is not a
  string MUST be refused.

**The join MUST converge on input that fails all of the above**, as a second line of
defence. Where two documents disagree about the kind of node at a path, the result
MUST be a function of the two nodes and not of argument order: a map outranks an
OrSet, which outranks anything else, and between two other values the smaller
printed form is kept. That is a join on its own, so the three laws hold for any
input. It makes a bad document convergent, not correct; correctness is this
section's check.

**An OrSet is recognised by its `r` being an array.** Mantles and glyph declarations
are keyed by user-chosen names, and a `mantles` map holding mantles named `a` and `r`
was read as an OrSet by an implementation that tested for member names — every mantle
was lost on the next merge. A map's children are always objects; an OrSet's `r` is
always an array.

### 5.7 Replicas and removal **[normative]**

A **replica** is a peer's enriched document, together with the identity and counter
that minted its tags, **kept between exchanges**. An implementation offering
removal MUST provide one: a document rebuilt from bare state before an exchange has
forgotten every removal, and merging it returns what was removed.

**Tags.** A replica's tags are `<id>_<n>`, with `n` a decimal counter starting at 1
that never decreases and is never reused. `id` is 16–128 characters of
`[A-Za-z0-9-]`; it contains no `_`, so one replica's tags cannot be parsed as
another's. An id MUST be unique per replica instance.

**The counter is a Lamport clock.** After a successful merge, the counter MUST be at
least the largest `n` of any tag in the merged document, under any id, ignoring any
`n` above 2^40. The next tag minted therefore outranks every write the replica has
seen, which is what §5.10's `latest` reads. The counter still never decreases and is
still unique per id, so nothing above changes. The ceiling keeps a corrupt or hostile
peer from running the counter out of room; an honest replica never reaches it.

**Observing** a state records the difference between the state and what the replica
shows (`flatten` under its policy):

1. A register whose shown value equals the state's value MUST NOT be written, **even
   if the register holds more than one value**. Otherwise observing resolves every
   conflict to whatever was displayed.
2. Observing `flatten` of the replica itself MUST record no change and mint no tag.
3. Something shown and absent from the state MUST be removed: its `present` tags are
   retired, and **every live tag beneath it** (fields, tags, and for a mantle its runes
   and edges) MUST be added to the same `present` set's retired tags. This record of
   what the removal saw is what makes §5.3's `deleted_while_edited` detectable.
4. Something not shown and absent from the state MUST NOT be touched — in
   particular, observing an absence MUST NOT settle a pending `deleted_while_edited`
   conflict.
5. A state that cannot be encoded MUST change nothing.

A `deleted_while_edited` conflict exists exactly when a thing's `present` set has no
live tags, has at least one retired tag, and something beneath it holds a live tag
that is not among those retired tags.

**Merging** MUST validate (§5.6) and MUST then refuse, merging nothing, a document
holding a tag minted under the receiving replica's own id that is either unknown to
the receiver, or recorded by the receiver as an add to a different set or of a
different value. Both mean two histories are minting under one id: a restored
backup, a crash between sending and saving, or a copied replica.

**Forking** gives a replica's document a new id, and a counter equal to the largest
`n` in the document (the Lamport rule, as if the fork had merged what it holds).
Restoring, cloning and provisioning a device from an existing replica MUST fork.

**Persisting** a replica MUST keep the document, id and counter together, and loading
MUST refuse a document holding a tag under the replica's id beyond its counter.

### 5.8 Anomalies: rules a merge breaks **[normative]**

A join preserves the join and nothing else. A rule relating two objects can hold on
every peer and fail on their merge, because each peer's change was valid against the
state it could see. Such a rule is not enforced; it is **checked after the merge**,
and a violation is reported as an **anomaly**: a value with a content address, like a
conflict (§5.3), so every peer holding the same document names the same problem the
same way.

An anomaly asks for an **edit**, not a choice — there are no sides. An implementation
MUST NOT resolve one itself: in particular it MUST NOT rename a rune, because a
rename changes what every command and edge naming it means.

Each kind below states a rule Void Core owns (Palabra does not restate it
differently), and each is limited to what only a merge can explain, so that this
section never becomes a second copy of Core's `validate`:

| kind | reported when | Core's rule |
|---|---|---|
| `duplicate_name` | two or more live runes in one live mantle show the same non-empty `spirit.name` | a name is unique within its mantle (`VoidCore:SPEC §2`) |
| `link_broken` | a live edge's endpoint names no live rune, **and** a removed rune in the target mantle showed that name (`cause: "removed"`), or a live rune's name register holds that name as a retired value (`cause: "renamed"`) | an endpoint resolves (`§3.7`); a link to something never written is allowed and MUST NOT be reported |
| `type_removed` | a live rune's `glyph` names a declaration this document holds as removed (not present, with retired tags) | `glyph undeclare` is refused while runes carry the glyph (`§2`) — a per-peer guard a merge can defeat |

Names are read as `flatten` shows them, under the same policy. Removed things are not
checked. An endpoint is a name in the edge's own mantle, or `{"mantle", "rune"}`
naming another; a `link_broken` anomaly is reported on the mantle holding the edge,
with `subject` the endpoint (`name`, or `mantle/name` when it points elsewhere).

An anomaly renders as `{kind, mantle, subject, cause?, runes}` with `runes` the
sorted `spirit.id`s involved, and is named by a §3 digest with kind `anomaly`.
Anomalies MUST be listed in the order (kind, mantle, subject, cause).

### 5.9 References: what a document names and does not hold **[normative]**

The versioned slice holds runes, not the bytes runes point at. A document may name a
file, a font, a sprite in a declaration's `presentations`, or any other content by
address; syncing the document syncs the address and never the thing.

Three jobs follow, and this section assigns them:

1. **What is referred to** is a fact about the shared document. Which fields hold
   addresses is DECLARED by the application, per field, in a reference policy keyed
   like a join policy (exact name, or a `prefix*` rule, longest match winning). The
   keys `descriptor` (every glyph declaration), `mantle.tags` and `mantle.rules`
   reach outside a rune's fields. An implementation MUST NOT read an undeclared field
   as a reference: a digest-shaped string in someone's content is their data.
2. **What a device lacks** is a fact about that device. It MUST NOT be merged, MUST
   NOT be reported as a conflict or anomaly, and MUST NOT be read as a reason to
   delete anything.
3. **Fetching** is I/O and is not specified here. Whoever fetches MUST check received
   bytes against their address before storing them.

**The default finder** treats every run of exactly 64 lowercase hex characters inside
any string in a declared value, at any depth, as a SHA-256 address. Longer runs and
uppercase hex are not addresses.

References are listed sorted by (address, mantle, rune, glyph, field). The set of
content a device must keep is the union of references over **every version it
keeps**, not only the current one.

Bytes MUST NOT be embedded in the document to avoid this. That makes every version
carry every file, which is the failure §7's archive exists to remove.

### 5.10 Read-time joins **[normative where two peers must agree]**

A field holding more than one live value is a conflict (§5.3) unless the application
declares otherwise, per field, in a join policy keyed like a reference policy (exact
key, or `prefix*`, longest match winning). A policy is applied when a document is
READ — by `flatten`, by `conflicts`, by what an anomaly reads — and never by `join`:
two peers with different policies still hold byte-identical documents.

Where two peers running the SAME policy must show the same value, the choice is
normative:

| join | shows | when it is right |
|---|---|---|
| `conflict` (default) | every value; a conflict is reported | anything a person would be upset to lose |
| `pick` | the least value by canonical bytes | a value with no meaning to rank by: a random id, a cached thumbnail |
| `max` | the numeric maximum; a conflict if any value is not a number | a high-water mark |
| `latest` | the value under the greatest **stamp** | view state: placement, size, collapsed |

A **stamp** is read from a live tag `<writer>_<n>`: `writer` is everything before the
last `_`, and `n` the decimal after it (0 if absent or not decimal). Stamps are ordered
by `n`, then `writer`, then the whole tag, each as bytes; a value's stamp is the
greatest among its live tags, and two values with equal stamps are ordered by their
canonical bytes. Because the counter is a Lamport clock (§5.7), a write made after
seeing another outranks it. `latest` is a presentation rule, not a security property:
a peer minting enormous counters wins every `latest` field it writes.

**Provenance.** The `writer` of a live tag is the replica that wrote that value. An
implementation MAY expose it per place (a field, a `present` set, a rune's tags, a
mantle's edges). It is a claim, not proof, until frames are authenticated (§11.8).

### 5.11 Link rules **[normative]**

An application MAY declare rules about its links (§4.3), per relation label, as an
exact label or a `prefix*` pattern (`*` matches every label). They are checked over a
Void Core state document, and each is a pure function of it:

- **Equivalence.** Links under these labels mean "the same thing". Runes are grouped
  into the classes of the smallest equivalence relation containing those links. A
  class's **representative** is its least member by (mantle, `spirit.id`). The join of
  two equivalence relations is the closure of their union, so concurrent fusing never
  conflicts.
- **Capacity** `{name, relation, slot, max, through_equivalence}`. At most `max` link
  ends may occupy one slot. A slot is the rune at the `to` end, at the `from` end, or
  at either end (`ends`); or a (rune, port) pair, with ports read from a relation
  `"i:j"` of two decimal integers — `i` at `from`, `j` at `to` — at either end
  (`ports`), the `from` end only (`from_port`) or the `to` end only (`to_port`). A link
  whose relation is not `"i:j"` occupies no port. With `through_equivalence`, a rune
  is replaced by its class representative first. A link under an equivalence label
  never occupies a slot.
- **Acyclic.** Links under these labels, directed `from` → `to`, MUST NOT form a
  cycle. Every strongly connected component of two or more runes, or one rune linked
  to itself, is one violation.

An endpoint is resolved as in §5.8: a name in the link's own mantle, or `{mantle,
rune}`. A link with an endpoint naming no rune, or a name two runes share, is not
counted — those are §5.8's anomalies, reported once, there.

A **violation** renders as `{kind, rule, mantle, slot?, runes, links}`: `kind` is
`over_capacity` or `cycle`; `rule` the capacity's name or the acyclic pattern; `slot`
the slot's rune id, with `:<port>` for a port; `runes` the sorted, distinct
`spirit.id`s of every link involved; `links` those links' canonical values, sorted and
distinct. It is named by a §3 digest with kind `violation`. Violations are listed by
(kind, rule, mantle, slot, runes). As with an anomaly, an implementation MUST NOT
repair one itself: the fix is an ordinary edit, and the violation disappears when the
state no longer breaks the rule.

---

## 6. Known gaps

### 6.1 Unicode normalization — a PRECONDITION, not a gap **[normative]**

An implementation **MUST NOT** normalize Unicode, and callers **MUST** supply
**NFC**.

Decided 2026-08-21 on Void Hormiga's proposal, after they identified themselves as
the case that hits it: a bilingual Spanish/English community database, on mixed
platforms, whose real content carries `á é í ó ú ñ ü`.

**Why the precondition sits with the caller.** Normalizing properly needs the
Unicode decomposition and composition-exclusion tables, which is disproportionate
for this specification and heavy for an ESP32 — which §3 requires to be a full
peer. The application has the keyboard; this specification has a hash function.
Normalizing where text is *entered* is both cheaper and more correct, because that
is the only place that knows text is being entered.

**The risk this creates, stated rather than hidden.** A caller that violates the
precondition gets **silent divergence**: `café` composed and decomposed are
different byte sequences, so two peers compute different names for what a person
calls the same rune, and it presents as *"the merge did nothing"* rather than as an
error.

**So the precondition is checkable.** An implementation SHOULD provide an advisory
that reports whether a string contains combining marks — a **diagnostic, not a
validator**, since some sequences are legitimately decomposed and have no composed
form. It exists so a host can assert over its own corpus in its own tests, where a
false positive costs a glance rather than a refusal. The reference implementation
exposes `has_combining_marks`.



Stated in the spec rather than a tracker, because an implementer needs them.

1. ~~Unicode normalization is not applied.~~ **Decided 2026-08-21 — see §6.1
   below, which is now normative rather than a gap.**
2. **`layout.edges` endpoints are mutable names**, not `spirit.id`
   (`VoidCore:SPEC.md §3.7`). This is faithfully encoded and is correct for a
   canonical form, but a join over edges must resolve names to ids before comparing
   (`VoidCore:SPEC.md §12` records the same point).
3. **The container format is not specified here.** `VPAL` is a local file format
   rather than an interchange one, and nothing yet reads another implementation's
   container. It belongs in this document before it belongs in the vectors.

---

## 7. Naming versus storing **[normative]**

A **version name** (§3) covers the versioned slice. A **file format** covers the
document. These are different jobs and an implementation MUST NOT collapse them.

- A version name MUST be derived from `mantles` alone, per §4.4.
- An archive or container that persists a state document MUST store **every
  top-level key**, not only the versioned slice.
- An implementation that deduplicates saves MUST compare the **stored content**,
  not the version name. Comparing the name means a change confined to `config`,
  `scripts`, `domains`, `bindings` or `active` produces no save and no error.

> This is written normatively because the reference implementation got it wrong.
> Void Hormiga measured it on 2026-08-21: `save` stored `mantles` alone, so a
> user changing `config.site.base_url` — their website's address — pressed Save,
> received no error, and lost the change. Two saves MAY therefore share a version
> name while differing in content; that is honest, because they *are* the same cut
> of the versioned slice.

---

## 8. Utterances and the history graph **[normative]**

Normative since 2026-08-27, and only possible since then: it depends on
`VoidCore:SPEC.md §6.2`, which reified commands and closed the pure/effectful
question. Everything above this section names **state**; this section names
**change**.

### 8.1 The consumer obligation

Void Core §6.2 states the rule and this section inherits it verbatim:

> A command is **effectful** iff its verb can reach the host through the effect
> handler. The complete list is `save`, `deploy`, `build`, `preview`, `effect`.
> Every other verb is **pure**.

An implementation building a replayable or transmissible history **MUST** record
only entries whose `pure` is true. An effectful command is not replayable, not
invertible, and not addressable by its result, so recording one produces a history
that lies.

Two further exclusions are **Palabra's**, not Core's, and follow from §4.4's
versioned slice:

- An entry whose `slice` is `view` MUST NOT become an utterance. `placement` is
  real state with a declared join, and it is not versioned content.
- An entry whose `slice` is `host` MUST NOT become an utterance. It changed
  nothing in the state document.

Core's `slice` field **reports** where a change landed and deliberately declines to
legislate what is synced; the decision above is made here.

An implementation **MUST** report what it excluded, rather than silently producing
a shorter history. A consumer that cannot distinguish *"nothing was excluded"* from
*"something was excluded and not reported"* cannot tell a complete replay from an
incomplete one — which is Core's own argument for recording effectful entries,
applied one layer up.

An implementation **MUST** refuse a journal entry that is missing `command`,
`verb`, `who`, `pure`, `slice` or `minted`, or whose `slice` is not one of the
three named values. It MUST NOT default a missing field. `who` is nullable and
MUST be present as an explicit null when there is no actor.

**Known residue.** Core's `undo` slice is `mantles` + `active` + `glyphs`, and
§4.4 versions `mantles` + `glyphs`. The overlap grew on 2026-09-03 and the residue
did not: `active` is still the one member of the undo slice that is not versioned
content, and a journal entry cannot distinguish it, so a cursor-only command
(`use x`) becomes an utterance whose replay leaves the versioned slice unchanged.

This is a redundant utterance, never a missing one, and the choice follows §1.2:
recording something that turns out to be meaningless costs a false conflict, and
dropping something that turns out to be real is a silent wrong answer. A future
Core `slice` value distinguishing `mantles` from `active` would remove it.

`glyph declare` needs no special handling and gets none. Core journals it `pure:
true`, `slice: "undo"`, so it arrives as an ordinary entry and becomes an ordinary
utterance — and because §4.4 now versions what it changed, replaying that utterance
moves the version name, which is what makes it a real entry rather than a
redundant one.

### 8.2 The utterance

An **utterance** is a content-addressed change naming its causal parents by hash.
Its digest is a §3 digest with `kind` = `utterance` and an **empty** policy string,
over the §2 encoding of a map with exactly these six members:

| member | encoding |
|---|---|
| `command` | STR — Core's **canonical** line (`rm x` records as `rune rm x`) |
| `verb` | STR |
| `who` | STR, or NULL when there is no actor |
| `group` | STR, or NULL when there is none |
| `parents` | SET of STR |
| `minted` | SET of STR |

An **utterance name** is `"u:"` followed by the lowercase hex of that digest.

Three properties are normative because each is a way an implementation could
diverge:

1. **`parents` and `minted` are SETS.** A causal predecessor set has no order, and
   `minted` reaches an implementation from a merge-diff over sorted id images, so
   its arrival order is an artifact of that walk. An implementation that encoded
   either as a SEQ would compute a different name for the same change.
2. **No other field participates.** In particular a journal `seq` MUST NOT be
   hashed: it is a fact about one manager instance's dispatch counter, and two
   peers' counters are unrelated. An implementation MAY carry it as local
   provenance.
3. **Wall-clock time MUST NOT appear at all** — not in the digest and not in the
   causal structure. It MAY be recorded beside an utterance for display.

Two utterances with equal content and equal parents are **the same utterance**.
This deduplication is required, not merely permitted: it is what makes receiving
the same utterance twice free.

### 8.3 The history graph

The **history graph** is a set of utterances ordered by the parent relation. An
implementation:

- **MUST NOT** admit an utterance whose recomputed digest differs from the name it
  arrived under.
- **MUST NOT** admit an utterance any of whose parents it does not hold. A node
  whose ancestry is absent has no position in the partial order, and holding one
  while reporting a complete history is the failure a Merkle clock exists to
  prevent. An implementation MUST make the unplaceable node available to its
  caller rather than discarding it.
- **MUST** treat re-admitting a held utterance as a no-op.

**Heads** are the utterances with no children. Several heads is a normal resting
state and MUST NOT be treated as an error condition.

A **cut name** is `"c:"` followed by the lowercase hex of a §3 digest with `kind` =
`cut` and an empty policy string, over the §2 SET encoding of the head names. A cut
is downward-closed, so its maximal elements determine it.

A cut name and a version name (§3) MUST NOT be compared. They are digests of
different objects — one of a history, one of a state — and are never equal. The
distinct prefixes exist so that the mistake is visible.

### 8.4 The linear extension

A **timeline** is derived, never stored. An implementation that renders one MUST
produce a topological order of the parent relation, and MUST break ties among
simultaneously-ready utterances by **ascending name**.

The tiebreak is normative because without one the rendered order is a fact about
insertion order rather than about the graph, and two peers holding identical
histories would show different timelines. With it, the extension is a function of
the graph.

### 8.5 What this section does not specify

- **Replay.** Applying an utterance to a Void Core state is the application's, and
  an utterance carries `command` plus `minted` precisely so that it can be.
- **Inverses.** Core's undo is memento-based and commands have no inverses; the
  system-level inverse-of-undo (append an inverting utterance) is unbuilt.
- **Batch granularity.** `VoidCore:SPEC.md §6.2` records a `batch` as **one**
  entry, so this specifies one utterance per batch. `okf/concepts/utterance.md`
  argues for *n* utterances plus a shared `group` — that requires data Core does
  not currently emit, and the gap is recorded rather than papered over.
- **Transport, signatures and capabilities.** Blocked on the trust model.

---

## 9. Conformance

`conformance/` holds **276 language-neutral vectors** covering every section above,
in the shape `VoidCore:conformance/reduce/` proved. An implementation is conforming
iff it reproduces every `out` exactly.

Case names carry assertions the runner enforces between adjacent cases — `must
equal` / `must DIFFER` — so the SPEC's invariants (tags as a set, hydration,
undirected symmetry, order sensitivity, peer-local exclusion) are checked as
**relations** and survive regeneration. A suite that only recorded what one
implementation printed would be self-consistent and worthless; this is the guard
against that.

See `conformance/README.md`.

---

## 10. Reference implementation

`include/voidpalabra/canonical.hpp` + `src/canonical/` — C++20, zero
dependencies. `tests/canonical_test.cpp` is 27 property tests / 880 checks, in two
halves: *permute everything meaningless and assert the bytes do not move*, then
*change anything meaningful and assert they do*. The second half is what makes the
first mean anything.

§8 is `include/voidpalabra/utterance.hpp` + `src/utterance/`, and
`tests/utterance_test.cpp` is built in the same two halves for the same reason.

The SHA-256 implementation is verified against the FIPS 180-4 vectors, and against
`VoidCore:conformance/scry/07-provenance.json`'s pinned
`provenance({}) == 44136fa355b3678a`, which is `sha256("{}")` truncated — the one
point of byte-level agreement Palabra and Core already share.

---

## 11. Sync **[normative]**

What two peers exchange to converge, and nothing about how the bytes move. An
implementation is a pure state machine handed frames and the time; it opens nothing,
reads no clock, and never blocks. Whatever owns the network moves the frames.

### 11.1 Frame

```
"VPS1" | header length, u32 little-endian | header: JSON object | payload: raw bytes
```

The header has `kind`, `from` (the sender's replica id, §5.7), `session` (the sender's
nonce for this session), `seq` (a non-negative integer), and as the kind requires
`digest`, `reason`, `addresses` (an array), `address`, `features` (on a `hello`; see
§11.10) and `auth` (lowercase hex; see §11.8). Members are written in that order and an
empty optional member is omitted, so encoding is deterministic. Only `doc`, `content`,
`presence`, `range`, `delta` and `need` may carry a payload. A receiver MUST ignore a
header member it does not know; that is how a `hello` offers something an older peer
cannot do without the older peer noticing.

A receiver MUST check, before acting on anything: the magic; the header length against
the frame; the frame against its size limit; that the header is a JSON object; that
`kind` is known; every member's type; the count of `addresses` against its limit; that a
kind without a payload has none; and a `presence` payload against its own, smaller,
limit; and that a `need` payload is a whole, non-zero number of 32-byte ids, no more
than its limit. A frame failing any check is refused whole.

### 11.2 Kinds

| kind | meaning |
|---|---|
| `hello` | who I am. `seq` is 1 if the sender has heard the receiver, else 0 |
| `doc` | my shareable state, whole: `digest`, and the document's JSON as payload |
| `ack` | I merged the state with this `digest` |
| `refuse` | I will not merge the state with this `digest`; `reason` |
| `want` | send me the files at these `addresses` |
| `content` | the file at `address`, as payload |
| `absent` | I do not have, or will not serve, these `addresses` |
| `presence` | an opaque payload about who is here; `seq` orders it |
| `bye` | I am leaving; `reason` |
| `range` | a range message (§11.10.2) as payload |
| `delta` | the atoms the receiver lacks, as a document (§11.10.3) as payload; `digest` names the sender's set |
| `need` | send me these atoms; their 32-byte ids, concatenated, as payload |

**Handshake.** A peer sends `hello` until it hears one. A `hello` with `seq` 0 MUST be
answered with a `hello`, every time, and a `hello` with `seq` 1 MUST NOT be. (Answering
only the first time deadlocks the handshake whenever that one answer is lost.) A `hello`
repeated periodically is the keepalive. A `hello` from the receiver's own replica id MUST
end the session: two devices hold one identity (§5.7). A `hello` with a different
`session` from a known peer means the peer restarted, and everything the receiver
believed it had acknowledged is forgotten.

Nothing but `hello` is acted on from a peer that has not sent one.

### 11.3 State

The state a peer shares is its **exportable** document (§11.5), and its `digest` is the
lowercase hex SHA-256 of that document's canonical bytes (§5.3). A peer sends `doc`
whenever that digest differs from the last one acknowledged, immediately when it has
changed, and again after a resend interval until an `ack` arrives. A receiver MUST
recompute the digest of what it received, refuse a mismatch, validate (§5.6), merge
(§5.7), and then `ack` or `refuse`. A refused digest is not resent until it changes.

A peer MAY hold a changed state back until a minimum interval has passed since its
last `doc` (coalescing), and MAY treat a state whose digest equals the last one it
merged from that peer as acknowledged: the peer sent it, so it holds it.

A lost, duplicated or reordered `doc` is harmless: the merge is idempotent,
commutative and associative, and the resend repairs a loss. That is why whole-state
exchange is the baseline; a delta or range reconciliation is an optimization of the
bytes, measured against this, and changes nothing that converges.

### 11.4 Files

A receiver asks (`want`) only for addresses the merged document names (§5.9) and it
does not hold, and — under a cautious fetch policy — only those the host released. It
MUST accept `content` only for an address it asked for and has not received, and only
if the bytes match the address; otherwise the bytes are discarded. A sender serves
only addresses named by its **exportable** document: a file only a withheld rune names
is answered `absent`, because serving it would reveal that this device holds it.

### 11.5 What may leave

The host decides, per mantle and per rune, what may be shared. The exportable document
is the replica document with:

- every refused mantle or rune absent, **unless it has been removed**, in which case its
  `present` set alone is kept — a removal is never private, or a thing shared before it
  was withheld would live forever on the peers that received it;
- every edge absent whose endpoint names a withheld mantle, or a name any withheld rune
  holds — including a name a shared rune also holds, since the edge cannot say which.

Withholding is not retraction: what was already shared stays where it went.

### 11.6 Presence

A separate kind, with an opaque payload that MUST NOT be merged, enriched, persisted or
otherwise made part of any document. A receiver keeps only the newest by the sender's
`seq`, dropping duplicates and older ones, and expires it on its own clock after a
time-to-live without a newer one.

### 11.7 Time

Every state that waits MUST leave on elapsed time: an unanswered handshake, a silent
peer, an unacknowledged state (resent), a requested file (re-asked, then reported
unavailable), and presence (expired).

### 11.8 Authentication

Every frame has an `auth` slot. When a host supplies a signing hook, the slot holds its
output over the frame encoded with the slot empty; when it supplies a verifying hook,
a frame that fails it MUST be discarded before any other processing. A receiver MUST
accept a slot of up to 8,192 bytes (16,384 hex characters): a post-quantum signature
does not fit Ed25519's 64 bytes, and ML-DSA-44's alone is 2,420 (FIPS 204). Raised
from 2,048 on 2026-12-04, before any host had filled the slot.

**Known defect, recorded rather than fixed:** the bytes signed are a *re-encoding* of
the decoded header, which drops any member the receiver does not know. A signed frame
therefore cannot carry a header member an older peer lacks (such as `features`)
without failing that peer's check. No host signs frames yet; the trust model
(`okf/design/open-questions.md` §6) decides what is signed, and fixes this with it. This section
defines the slot and the order of checks, not a scheme: which signature scheme, and
whose keys are trusted, is `okf/design/open-questions.md` §6, and the transport that
carries these frames stays blocked on it.

### 11.9 On a byte stream

A frame does not carry its own length (its payload runs to its end). A transport that
delivers messages whole needs nothing more. A transport that delivers a **byte stream**
MUST precede every frame with its length as a u32, little-endian:

```
frame length, u32 little-endian | frame (§11.1)
```

A reader MUST treat as broken, for the rest of the stream, a length greater than its
frame limit, a length shorter than a frame's fixed 8-byte prefix, or bytes following
the length that do not begin with the magic — checking the magic as soon as its bytes
arrive, not after the claimed length. A stream cannot resynchronize after a bad
length; the connection is closed, and a new one starts a new session (§11.2).

### 11.10 Reconciliation **[normative when both peers offer it]**

Whole-state exchange (§11.3) costs the whole shareable state per change. Reconciliation
sends a peer only what it lacks, found by comparing fingerprints of ranges, at a cost
that scales with what differs. It changes nothing that converges: what moves is still
state, merged by the join.

**Offer.** A `hello` MAY carry `features`, a comma-separated list of tokens. The token
`ranges` offers reconciliation. A session reconciles if and only if both sides offer it
on the `hello`s of the current peer session (a restarted peer may be another build).
Otherwise it uses §11.3, which every implementation MUST speak.

#### 11.10.1 Atoms, and the set a session ranges over

Every node of an enriched document is a map or an observed-remove set, and the join is
union on both (§5.1, §5.3). A document is therefore exactly the set of its **atoms**:

- an **add**: the path of keys from the root to an OrSet, a tag, and the value as the
  document holds it (lowercase hex);
- a **retirement**: the path, and a tag in the OrSet's `r`.

The OrSets are those §5.2 names, and no others: a mantle's `present`, each of its
`fields`, its `edges`; a rune's `present`, each of its `fields`, its `tags`; a glyph's
`present` and each of its `fields`. A map with nothing beneath it carries no atom, so
**two documents with equal atom sets hold the same state**, even when their bytes differ.

An atom's bytes are, little-endian:

```
u8 'a' or 'r' | u32 path length | each key: u32 length, bytes | tag: u32 length, bytes |
(add only) value: u32 length, bytes
```

and its id is `SHA-256("voidpalabra/v<CANON_VERSION>/atom/" ‖ 0x00 ‖ atom bytes)`, 32
bytes.

The set a session ranges over is the atoms of the **exportable** document (§11.5),
together with atoms the device holds that the peer has itself listed in a range message
(it knows them already). It MUST NOT include any other atom: a fingerprint over an atom
the export set withholds would reveal it. The second part is what lets two devices that
share different things agree: without it, a device that withholds what its peer shares
could never hold an equal set.

The set's **digest** is the lowercase hex of its whole-space fingerprint (§11.10.2,
before truncation). In a reconciling session, `ack` and `refuse` carry it: `ack` with a
digest equal to the receiver's own means the two sets are equal.

#### 11.10.2 The range message

Ids are ordered bytewise. A message is a sequence of **parts** that partition the id
space: the first starts at the bottom, each ends at its `upper` bound (exclusive) where
the next begins, and the last runs to the top. Bytes, little-endian:

```
u8 version (1) | u32 part count (at least 1) | parts
part: u8 mode | u8 flags (bit 0: runs to the end) |
      [u8 n in 1..32, then n bytes: the upper bound, if not to the end] |
      mode 1: the fingerprint, 16 bytes | mode 2: u32 count, then count ids of 32 bytes
```

Mode 0 is a **skip** (nothing to say), mode 1 a **fingerprint**, mode 2 an **id list**:
every id the sender holds in the range. A range's fingerprint is the first 16 bytes of

```
SHA-256("voidpalabra/range/1" ‖ 0x00 ‖ u32 count ‖ the ids in the range, in order)
```

A receiver MUST refuse a message whole if: the version is not 1; the part count is 0,
over its limit, or more than the remaining bytes could hold; a mode or flag is unknown;
any part but the last runs to the end, or the last does not; a bound is 0 or over 32
bytes, or not strictly greater than the bound before it; any count exceeds the bytes
present or the receiver's id limit; listed ids are not strictly ascending or fall outside
their range; or bytes follow the last part.

**Answering**, part by part, from the receiver's current set:

| incoming | answer |
|---|---|
| skip | skip |
| fingerprint equal to mine | skip |
| fingerprint differing, and I hold at most 16 ids in the range | my id list for the range |
| fingerprint differing, more ids | split my ids in the range into min(16, count) runs of equal count, and send each run's fingerprint; an inner bound is the shortest prefix of a run's first id that sorts above the previous id |
| id list | skip; and now I know both sides of the range: what I lack (ask with `need`) and what the peer lacks (send as `delta`) |

Adjacent skips are merged. A receiver whose reply would exceed the peer's limits MUST
answer the ranges it cannot split or list as skips (**deferred**) rather than echo them:
two sides out of budget would otherwise return the same ranges forever. A deferred range
is found again by the next opening.

An **opening** is a message of one fingerprint over the whole space. A peer sends one
when its digest differs from the last one acknowledged (immediately, or after coalescing
as in §11.3) and again after the resend interval until acknowledged. A receiver whose set
has that fingerprint MUST answer with `ack` and its digest, and both sides then hold equal
sets. Every message is answered from the current set alone, with no memory of the
exchange, so a lost message costs only the time until the next opening.

#### 11.10.3 Moving atoms

A `need` asks for atoms by id. The receiver answers with `delta` frames carrying those
atoms it holds **in its exportable document**, and nothing for the rest. A `delta` is a
document (`{"palabra": 1, …}`) composed of atoms, with the sender's set digest in
`digest`. The receiver validates (§5.6) and merges (§5.7) it exactly as it would a `doc`,
and on failure answers `refuse` with that digest and a reason. A sender does not open
again while its digest is the one refused. A peer MAY ask for an atom again after the
resend interval.

What a delta reveals is what whole-state exchange revealed, and less: only atoms of the
exportable document travel, and only to a peer that lacks them.
