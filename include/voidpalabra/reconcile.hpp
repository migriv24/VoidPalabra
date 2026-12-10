/* reconcile.hpp — range-based set reconciliation: what two peers need to send each
 * other, at a cost that scales with what differs rather than with what exists.
 *
 * ── What it is ──
 *
 * Two peers each hold a set of 32-byte ids. They exchange FINGERPRINTS of ranges of
 * the id space; a range whose fingerprints match is settled whole, in one message,
 * whatever it covers. A range that does not match is split and the halves recursed
 * on, until a range is small enough that one side simply lists its ids. The receiver
 * of a list knows both sides of that range exactly: what it lacks (`need`) and what
 * the other lacks (`have`). Meyer, "Range-Based Set Reconciliation" (2023); shipped in
 * Willow and Iroh, and as Negentropy in Nostr relays. See
 * okf/concepts/reconciliation.md.
 *
 * ── What it is over ──
 *
 * Opaque ids, and nothing else. This file does not know what an id names. Two users,
 * one algorithm:
 *
 *   - a sighted peer reconciles the ATOMS of its shareable state (atoms.hpp): every
 *     add and every retirement in every observed-remove set, which is exactly the
 *     state, decomposed into pieces that never change. The difference IS the delta.
 *   - a blind seeder reconciles the ADDRESSES of sealed units it cannot open. It
 *     needs no key to do so: an address is an id like any other.
 *
 * ── Why this shape (the properties the page promised) ──
 *
 *   - STATELESS. Every message is answered from the current set and the message
 *     alone. There is no round, no session state and no peer registry, so a lost
 *     message is repaired by starting again from the top, and an exchange can be
 *     interrupted anywhere. That is also what lets a host ask DIFFERENT peers for
 *     DIFFERENT ranges (`open_range`): striping across seeders is the same algorithm.
 *   - BOUNDED BY ITS INPUT. A message's ranges are ascending and disjoint, so
 *     answering one hashes each held id at most once. A hostile peer cannot make a
 *     small message cost more than one pass over the set, which is what computing a
 *     whole-state digest already cost.
 *   - COLLISION-RESISTANT. A fingerprint is SHA-256 over the range's ids in order,
 *     not a sum or an XOR. Additive fingerprints are cheaper to maintain
 *     incrementally and are open to crafted collisions (a peer that authors items can
 *     grind a set whose sum matches); this one costs a pass over the range and needs
 *     no argument. An incremental index can come later without changing a byte here.
 *
 * Pure: no clock, no I/O, no randomness. Same inputs, same outputs.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace voidpalabra {
namespace reconcile {

constexpr std::size_t kIdSize = 32;
/* A range's fingerprint on the wire: the first 16 bytes of its SHA-256. Two honest
 * sets collide with probability 2^-128; a peer that grinds a collision (2^64 work)
 * gains only what it already has, since it can always decline to send what it holds.
 * The name of a whole set (`Set::digest`) keeps all 32 bytes. */
constexpr std::size_t kFingerprintSize = 16;

/* Exactly kIdSize bytes, ordered bytewise (std::string compares as unsigned char). */
using Id = std::string;

/* A set of ids: sorted, without duplicates. Built once per state; asked many times. */
class Set {
public:
    Set() = default;
    /* Ids of the wrong size are dropped; duplicates collapse. */
    explicit Set(std::vector<Id> ids);

    std::size_t size() const { return ids_.size(); }
    const std::vector<Id>& ids() const { return ids_; }
    bool contains(const Id& id) const;

    /* Positions [first, last) of the ids in [lo, hi). `hi_end` means no upper bound;
     * an empty `lo` means no lower bound. */
    std::pair<std::size_t, std::size_t> span(const Id& lo, const Id& hi, bool hi_end) const;

    /* SHA-256 over a domain-separated header, the count, and the ids in [first, last)
     * in order. 32 bytes. */
    std::string fingerprint(std::size_t first, std::size_t last) const;

    /* The fingerprint of everything: the name of this set. Two peers with equal
     * digests hold equal sets. */
    std::string digest() const { return fingerprint(0, ids_.size()); }

private:
    std::vector<Id> ids_;
};

/* One range of a message. Ranges in a message are contiguous and ascending: each
 * starts where the previous ended (the first at the bottom of the id space) and ends
 * at `upper`, exclusive, or at the top of the space when `to_end`. Only the last may
 * be `to_end`, and the last must be. */
struct Part {
    enum class Mode : std::uint8_t {
        skip = 0,         // nothing to say about this range
        fingerprint = 1,  // `fingerprint` is my fingerprint of this range
        ids = 2,          // `ids` are all of my ids in this range
    };
    Mode mode = Mode::skip;
    bool to_end = true;
    /* When !to_end: 1 to 32 bytes, compared bytewise with ids (a prefix sorts first).
     * Not necessarily an id: a split sends the shortest prefix that separates two
     * neighbours, a few bytes rather than 32. */
    Id upper;
    std::string fingerprint;   // when fingerprint: kFingerprintSize bytes
    std::vector<Id> ids;       // when ids: sorted, unique, inside the range
};

struct Message {
    std::vector<Part> parts;
    /* Whether answering this would say anything: some part is not a skip. */
    bool says_anything() const;
};

struct Limits {
    std::size_t max_parts = 4096;   // ranges per message
    std::size_t max_ids = 65536;    // ids listed per message, all parts together
};

struct Config {
    /* A range is split into this many when fingerprints differ. 16 keeps a large
     * difference to few round trips; 2 would be fewest bytes per round. */
    std::size_t branch = 16;
    /* A side holding at most this many ids in a mismatched range lists them rather
     * than splitting. At least 1: a single id is always listed, never "split". */
    std::size_t list_below = 16;
    /* A reply never exceeds what the peer's `Limits` accept. Once splitting or
     * listing would pass these, a mismatched range is DEFERRED: answered as a skip,
     * and found again by the next opening (`Outcome::deferred`). Keep these at or
     * below the peer's Limits. */
    std::size_t max_parts = 4096;
    std::size_t max_ids = 65536;
};

/* The opening message: my fingerprint of the whole space. */
Message open(const Set& mine);

/* The opening message for one range only — [lo, hi), or [lo, end) when `hi_end`,
 * with an empty `lo` meaning the bottom — everything else skipped. A host striping a
 * bootstrap across seeders asks each for its own range with this. */
Message open_range(const Set& mine, const Id& lo, const Id& hi, bool hi_end);

/* Divide the id space into `k` contiguous ranges of equal width, returned as their
 * k-1 inner boundaries. Ids are hashes, so equal width is equal work. */
std::vector<Id> stripes(std::size_t k);

struct Outcome {
    Message reply;           // send it back if `reply.says_anything()`
    std::vector<Id> need;    // ids the peer listed that I lack: ask for them
    std::vector<Id> have;    // ids I hold that the peer listed itself without: send them
    /* Every part of the incoming message was a skip or a fingerprint equal to mine.
     * If the incoming message was `open`, this means the two sets are EQUAL. */
    bool agreed = true;
    /* A mismatched range was left out of the reply for want of budget. The exchange
     * will end without it; open again (as a session's resend does) to find it. */
    bool deferred = false;
};

/* Answer a message from the current set. Stateless; any message may be answered any
 * number of times, in any order. */
Outcome respond(const Set& mine, const Message& in, const Config& config = {});

/* Is this message exactly `open` of some set — one to-end fingerprint? A reply that
 * agrees with it means the sets are equal, which a session acknowledges. */
bool is_open(const Message& m);

/* Binary, so 32-byte ids are not doubled as hex:
 *
 *   u8 version (1) | u32 part count | parts
 *   part: u8 mode | u8 flags (bit 0: to_end) | [u8 n in 1..32, n bytes: upper, if !to_end] |
 *         fingerprint: 16 bytes | ids: u32 count, then count x 32 bytes
 *
 * Little-endian. Adjacent skips are merged on encoding. */
std::string encode(const Message& m);

/* Everything is checked before anything is believed: the version, every count
 * against `limits` AND against the bytes actually present, the modes, uppers
 * strictly ascending with only the last to_end, and every listed id sorted, unique
 * and inside its range. A message failing any check is refused whole. */
bool decode(const std::string& bytes, Message& out, const Limits& limits = {},
            std::string* why = nullptr);

}  // namespace reconcile
}  // namespace voidpalabra
