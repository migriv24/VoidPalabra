---
type: Concept
title: Reconciliation
description: How two peers find out what the other lacks without a server, a session log or a peer registry — range-based set reconciliation over the atoms of a document (or the addresses of sealed units a blind seeder holds). Built 2026-12-04; a one-field edit to a 1.2 MB state now moves about 3 KB.
resource: src/sync/reconcile.cpp
tags: [status:current, audience:dev, audience:library, confidence:measured]
timestamp: 2026-07-24T00:00:00Z
---

**Reconciliation** is how two peers converge over a network: they exchange
**fingerprints over ranges** of a set of ids until they agree, and then move only
what one side lacks.

# The algorithm

**Range-based set reconciliation** (Meyer, 2023; shipped in Willow and Iroh, and as
Negentropy in Nostr relays):

1. Peer A fingerprints its whole set and sends it: the **opening**.
2. Peer B fingerprints its own ids in that range.
3. **Match: done.** The whole range is settled in one message, whatever it covers.
4. **No match: split.** B splits the range by its own ids into up to 16 runs and
   sends each run's fingerprint; A answers each the same way, splitting by *its* ids.
   A side holding 16 or fewer ids in a mismatched range **lists** them instead, and
   whoever receives a list knows both sides of that range exactly.

Cost scales with **what differs**, not with how much data exists. Two peers already
in sync find out in one small message.

# Why this one

The property that matters is not speed but **statelessness with respect to peers**:

- **No session state.** Every message is answered from the current set and the
  message alone. Any two peers can reconcile cold.
- **No peer registry.** A peer need not know who else exists or what they have seen.
  Nothing is O(peers).
- **No server.** Both sides run the same algorithm.
- **Interruptible.** A lost message costs only the time until the next opening; an
  exchange can stop anywhere and be started again from the top.
- **Divisible.** Because a message may ask about one range and skip the rest, a host
  can ask **different peers for different ranges** of the same set: striping a
  bootstrap across seeders is this algorithm, not a second one.

Compare vector clocks, which need the peer set, or a have/want exchange over full
inventories, which costs O(data) even when nothing changed.

# What is reconciled: atoms

**Settled 2026-12-04.** Range reconciliation works over *any* set of ids. The set a
sighted peer ranges over is the **atoms** of its shareable state
([`crdt/atoms.hpp`](../../include/voidpalabra/crdt/atoms.hpp), SPEC §11.10.1).

Every node of an enriched document is a map or an observed-remove set, and the
[join](/concepts/join.md) is union on both. So a document **is** a set: one atom per
add (where, tag, value) and one per retired tag (where, tag). Joining two documents is
the union of their atom sets, and "what B holds that A lacks" is exactly
`atoms(B) − atoms(A)`, recomposed into a document that validates and merges like any
other. This is the join decomposition of a δ-state CRDT (Enes, Almeida, Baquero and
Leitão, ICDE 2019): an atom is join-irreducible and the decomposition is unique.

Three consequences, each a test:

- **The delta needs no history.** Nothing remembers what a peer was sent. The
  difference is computed from the two sets as they are, so a peer that restarted, a
  peer that was away for a month and a peer met for the first time are the same case.
- **State has a name that ignores representation.** Two documents with equal atom
  sets hold the same state even when one carries an empty map the other lacks; a set
  digest is the name two reconciling peers compare.
- **It is the same for a blind seeder.** A seeder that cannot open what it holds
  ranges over the *addresses* of the sealed units instead. Ids are opaque to
  `reconcile.hpp`; see [peer and tier](/concepts/peer-and-tier.md) on the sealed unit.

# Two devices that share different things

A device may withhold what its peer shares ([sync session](/concepts/sync-session.md),
the export set). Whole-state exchange never minded: an `ack` there means "I merged
yours". Reconciliation compares **sets**, and a device that withholds rune X can never
hold a set equal to one that includes X's atoms, so the two would never agree.
Putting withheld atoms into the set would be worse: a fingerprint over them reveals
them.

The rule (SPEC §11.10.1): a session's set is the **shareable atoms plus atoms this
device holds that the peer itself listed or sent**. The peer already knows those; ranging
over them reveals what an `ack` revealed before, and nothing more. Found by a test that
did not settle, on the first run.

# Measured (2026-12-04)

| case | bytes | the alternative |
|---|---|---|
| one field edited in a 1,500-rune state (1.22 MB shareable) | **3.2 KB**, in about four round trips | 1.22 MB as a whole state |
| one rune added to 400 (11 atoms differ) | 0.8 KB delta + 7.4 KB of ranges | 286 KB whole document |
| 50,000 ids, 1 differs | 1.5 KB | 1.6 MB to list them |
| 50,000 ids, 1,000 differ | about 0.5 MB, over 4 openings | 1.6 MB |

From `tests/reconcile_test.cpp` and `tests/sync_test.cpp`, where every sync scenario
(the lossy four-peer mesh, privacy, files, presence, restarts, bursts) now runs twice,
once per mode, with the same guarantees. The lossy mesh converged in all thirty
schedules under reconciliation as under whole states.

**Where it stops paying.** When a large share of the set differs (a member back after
a long absence), the cost approaches listing everything, and a whole state or a
checkpoint is the better move. Not built: the session always reconciles once both offer
it.

# What is on the wire

Three new frame kinds, used only when both `hello`s offer `ranges` (SPEC §11.10), so a
peer on an older build is spoken to in whole states and notices nothing: `range` (a
range message), `need` (atom ids), `delta` (atoms as a document). Fingerprints are 16
bytes of SHA-256 over a range's ids **in order** (not a sum or an XOR, which a peer that
authors items could grind into a collision); bounds are the shortest prefix that
separates two ids. Pinned by conformance files 26–28.

# Storage that would make this cheaper

Reconciliation's **bytes** are now O(what differs). Its **CPU** is not yet: each side
recomputes its atom set from the shareable document when the replica changes, O(document),
as computing a whole-state digest already did. The fix is the structure this page has
named since founding: keep the atom ids in a sorted, content-addressed tree (a prolly
tree, Noms/Dolt; [academic foundations](/references/academic-foundations.md) §5) that
the replica updates as it observes and merges, so a fingerprint is O(log n) and a change
is O(change). That is the next rung, and it changes no byte on the wire.

# Transport is a holiday — and the protocol is a pure function

Palabra defines the *protocol*; it does not own the *pipe*. The reconciler is pure:
no clock, no I/O, no randomness ([transport shape](/design/transport-shape.md)).

**On the trust model.** Reconciliation was listed as blocked on it. It is not, for the
same reason the session was not (amendment of 2026-07-27): it opens nothing, and it moves
**strictly less** of the same content whole-state exchange already moves, to the same
peers, under the same export set. It runs wherever the session already runs: under the
author's 2026-09-19 grant to Void Hormiga (members of one organization, LAN) and over
Reticulum links. What trust adds later is *which atoms a peer may author*, and that is
decided at the door, not in the ranges ([open questions](/design/open-questions.md) §6.2).

# Not yet

- **The incremental atom index** above.
- **One replica, several peers at once** (asked by Void Hormiga, 2026-12-03): a ledger
  per device of what is needed and from whom, so a range one peer delivered is not asked
  of another, and a slow seeder's leftover range moves to a fast one. The pieces exist
  (`open_range`, `stripes`, tested); the coordinator does not.
- **A large-difference fallback** to a whole state or a checkpoint.
- **Reconciling the history graph** for Recent and Full peers ([peer and
  tier](/concepts/peer-and-tier.md)): utterances are content-addressed, so they are ids
  like any other.
